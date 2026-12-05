#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "core/context.hpp"
#include "core/frame.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace rh {

class GPUTimer {
public:
    static constexpr uint32_t MAX_STAMPS = 16; //Stamps per frame in flight

    explicit GPUTimer(const Context& context) {
        const auto families = context.physical().getQueueFamilyProperties();
        const uint32_t validBits = families[context.graphicsFamily()].timestampValidBits;

        if (validBits == 0) {
            throw std::runtime_error("Graphics queue does not support timestamps");
        }

        _mask = validBits == 64 ? ~0ull : (1ull << validBits) - 1; //ensure 64 bits to account for wraparound
        _period = context.physical().getProperties().limits.timestampPeriod; //ns per tick

        _pool = vk::raii::QueryPool(context.device(), vk::QueryPoolCreateInfo {
            .queryType = vk::QueryType::eTimestamp,
            .queryCount = MAX_STAMPS * MAX_FRAMES_IN_FLIGHT
        });

        _pool.reset(0, MAX_STAMPS * MAX_FRAMES_IN_FLIGHT);
    }

    GPUTimer(const GPUTimer&) = delete;
    GPUTimer& operator=(const GPUTimer&) = delete;
    
    //Read slot's last frames write, then reset so current frame can write
    void beginFrame(uint32_t slot) {
        _slot = slot;
        const uint32_t first = slot * MAX_STAMPS;
        const uint32_t count = _written[slot];

        if (count > 0) {
            auto [result, ticks] = _pool.getResults<uint64_t>(first, count,
                count * sizeof(uint64_t), sizeof(uint64_t), vk::QueryResultFlagBits::e64);
            
            if (result == vk::Result::eSuccess) {
                _ticks = std::move(ticks);
            }
        }

        _pool.reset(first, MAX_STAMPS);
        _written[slot] = 0;
    }

    //Record timestamp, nth call is nth timestamp for a frame
    void stamp(vk::CommandBuffer cmd) {
        uint32_t& n = _written[_slot];
        if (n == MAX_STAMPS) {
            throw std::runtime_error("GPUTimer: out of stamps");
        }
        
        cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, *_pool, _slot * MAX_STAMPS + n);
        ++n;
    }

    double ms(uint32_t a, uint32_t b) const {
        if (a >= _ticks.size() || b >= _ticks.size()) {
            return 0.0;
        }
        return static_cast<double>((_ticks[b] - _ticks[a]) & _mask) * _period * 1e-6;
    }

private:
    vk::raii::QueryPool _pool = nullptr;
    float _period = 0.0f;
    uint64_t _mask = 0;
    uint32_t _slot = 0;
    std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> _written{};
    std::vector<uint64_t> _ticks;
};
}
