#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "core/context.hpp"
#include "gfx/shader.hpp"
#include "render/draw_stream.hpp"

#include <cstddef>
#include <cstdint>

namespace rh {
struct CullPushConstants {
    vk::DeviceAddress instances;
    vk::DeviceAddress meshes;
    vk::DeviceAddress camera;
    vk::DeviceAddress draws;
    vk::DeviceAddress drawCount;
    uint32_t instanceCount;
};
static_assert(offsetof(CullPushConstants, instanceCount) == 40, "must match cull.comp");

class Culling {
public:
    static constexpr uint32_t GROUP_SIZE = 64;

    explicit Culling(const Context& context) {
        const vk::raii::Device& device = context.device();

        const vk::PushConstantRange pushConstantRange {
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
            .offset = 0,
            .size = sizeof(CullPushConstants)
        };

        _layout = vk::raii::PipelineLayout(device, vk::PipelineLayoutCreateInfo{
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &pushConstantRange
        });

        const Shader comp("cull.comp");
        const vk::ShaderModuleCreateInfo compCode = comp.moduleInfo();

        _pipeline = vk::raii::Pipeline(device, nullptr, vk::ComputePipelineCreateInfo {
            .stage = vk::PipelineShaderStageCreateInfo{
                .pNext = &compCode,
                .stage = vk::ShaderStageFlagBits::eCompute,
                .module = nullptr,
                .pName = "main"
            },
            .layout = *_layout
        });
    }

    void record(vk::CommandBuffer cmd, const DrawStream& stream, uint32_t slot, const CullPushConstants& pc) const {
        cmd.fillBuffer(stream.countBuffer(slot), 0, sizeof(uint32_t), 0);

        const vk::MemoryBarrier2 resetToCull{
            .srcStageMask  = vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask  = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead |
                            vk::AccessFlagBits2::eShaderStorageWrite
        };
        cmd.pipelineBarrier2(vk::DependencyInfo{ .memoryBarrierCount = 1, .pMemoryBarriers = &resetToCull });

        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *_pipeline);
        cmd.pushConstants<CullPushConstants>(*_layout, vk::ShaderStageFlagBits::eCompute, 0, pc);
        cmd.dispatch((pc.instanceCount + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);

        const vk::MemoryBarrier2 cullToDraw{
            .srcStageMask  = vk::PipelineStageFlagBits2::eComputeShader,
            .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
            .dstStageMask  = vk::PipelineStageFlagBits2::eDrawIndirect |
                             vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eIndirectCommandRead |
                             vk::AccessFlagBits2::eTransferRead
        };
        cmd.pipelineBarrier2(vk::DependencyInfo{ .memoryBarrierCount = 1, .pMemoryBarriers = &cullToDraw });

        cmd.copyBuffer(stream.countBuffer(slot), stream.readbackBuffer(slot),
            vk::BufferCopy{ .size = sizeof(uint32_t) });

        const vk::MemoryBarrier2 copyToHost{
            .srcStageMask  = vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask  = vk::PipelineStageFlagBits2::eHost,
            .dstAccessMask = vk::AccessFlagBits2::eHostRead
        };
        cmd.pipelineBarrier2(vk::DependencyInfo{ .memoryBarrierCount = 1, .pMemoryBarriers = &copyToHost });
    }

    Culling(const Culling&) = delete;
    Culling& operator=(const Culling&) = delete;

private:
    vk::raii::PipelineLayout _layout = nullptr;
    vk::raii::Pipeline _pipeline = nullptr;
};

}