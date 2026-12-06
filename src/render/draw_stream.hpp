#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <vk_mem_alloc_raii.hpp>

#include "core/context.hpp"
#include "core/frame.hpp"

#include <array>
#include <cstdint>

namespace rh {
class DrawStream {
public:
    DrawStream(const Context& context, uint32_t capacity) : _capacity(capacity) {
        for (Slot& s : _slots) {
            s.draws = makeBuffer(context, capacity * sizeof(vk::DrawIndexedIndirectCommand), 
                vk::BufferUsageFlagBits::eIndirectBuffer | 
                vk::BufferUsageFlagBits::eShaderDeviceAddress);
            
            s.count = makeBuffer(context, sizeof(uint32_t),
                vk::BufferUsageFlagBits::eIndirectBuffer |
                vk::BufferUsageFlagBits::eShaderDeviceAddress |
                vk::BufferUsageFlagBits::eTransferDst |
                vk::BufferUsageFlagBits::eTransferSrc);

            s.drawsAddress = context.device().getBufferAddress({ .buffer = *s.draws });
            s.countAddress = context.device().getBufferAddress({ .buffer = *s.count });

            vma::AllocationInfo info{};
            s.readback = vma::raii::Buffer(context.allocator(),
                vk::BufferCreateInfo{ .size = sizeof(uint32_t), .usage = vk::BufferUsageFlagBits::eTransferDst },
                vma::AllocationCreateInfo{
                    .flags = vma::AllocationCreateFlagBits::eHostAccessRandom |
                             vma::AllocationCreateFlagBits::eMapped,
                    .usage = vma::MemoryUsage::eAuto
                },
                vk::Optional<vma::AllocationInfo>(&info));
            s.readbackMapped = static_cast<uint32_t*>(info.pMappedData);
            *s.readbackMapped = 0;
            s.readback.getAllocation().flush(0, sizeof(uint32_t));
        }
    }

    DrawStream(const DrawStream&) = delete;
    DrawStream& operator =(const DrawStream&) = delete;
    
    uint32_t capacity() const { return _capacity; }

    vk::Buffer drawBuffer(uint32_t slot) const { return *_slots[slot].draws; }
    vk::Buffer countBuffer(uint32_t slot) const { return *_slots[slot].count; }
    vk::DeviceAddress drawAddress(uint32_t slot) const { return _slots[slot].drawsAddress; }
    vk::DeviceAddress countAddress(uint32_t slot) const { return _slots[slot].countAddress; }
    vk::Buffer readbackBuffer(uint32_t slot) const { return *_slots[slot].readback; }

    uint32_t readVisibleCount(uint32_t slot) const {
        _slots[slot].readback.getAllocation().invalidate(0, sizeof(uint32_t));
        return *_slots[slot].readbackMapped;
    }

private:
    struct Slot {
        vma::raii::Buffer draws = nullptr;
        vma::raii::Buffer count = nullptr;
        vk::DeviceAddress drawsAddress = 0;
        vk::DeviceAddress countAddress = 0;
        vma::raii::Buffer readback = nullptr;
        uint32_t* readbackMapped = nullptr;
    };

    static vma::raii::Buffer makeBuffer(const Context& context, vk::DeviceSize size, vk::BufferUsageFlags usage) {
        return vma::raii::Buffer(context.allocator(),
            vk::BufferCreateInfo{ .size = size, .usage = usage },
            vma::AllocationCreateInfo{ .usage = vma::MemoryUsage::eAuto });
    }

    std::array<Slot, MAX_FRAMES_IN_FLIGHT> _slots;
    uint32_t _capacity = 0;
};
}