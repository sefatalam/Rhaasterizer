#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <vk_mem_alloc_raii.hpp>

#include "core/buffer.hpp"
#include "core/context.hpp"
#include "scene/mesh.hpp"

#include <stdexcept>
#include <vector>

namespace rh {
class Scene {
public:
    Scene(const Context& context, const SceneData& data) {
        if (data.instances.empty()) {
            throw std::runtime_error("Scene: no instances to draw");
        }

        _vertexBuffer = uploadBuffer(context, data.vertices.size() * sizeof(Vertex), 
            vk::BufferUsageFlagBits::eShaderDeviceAddress, data.vertices.data());
        
        _indexBuffer = uploadBuffer(context, data.indices.size() * sizeof(uint32_t), 
            vk::BufferUsageFlagBits::eIndexBuffer, data.indices.data());
        
        _meshBuffer = uploadBuffer(context, data.meshes.size() * sizeof(MeshInfo), 
            vk::BufferUsageFlagBits::eShaderDeviceAddress, data.meshes.data());

        _instanceBuffer = uploadBuffer(context, data.instances.size() * sizeof(Instance), 
            vk::BufferUsageFlagBits::eShaderDeviceAddress, data.instances.data());

        std::vector<vk::DrawIndexedIndirectCommand> draws;
        draws.reserve(data.instances.size());
        for (uint32_t i = 0; i < data.instances.size(); ++i) {
            const MeshInfo& mesh = data.meshes[data.instances[i].meshIndex];
            draws.push_back(vk::DrawIndexedIndirectCommand {
                .indexCount = mesh.indexCount,
                .instanceCount = 1,
                .firstIndex = mesh.firstIndex,
                .vertexOffset = mesh.vertexOffset,
                .firstInstance = i
            });
        }

        _drawBuffer = uploadBuffer(context, draws.size() * sizeof(vk::DrawIndexedIndirectCommand),
            vk::BufferUsageFlagBits::eIndirectBuffer, draws.data());
        _drawCount = static_cast<uint32_t>(draws.size());

        const auto address = [&](const vma::raii::Buffer& b) {
            return context.device().getBufferAddress(
                vk::BufferDeviceAddressInfo { .buffer = *b }
            );
        };

        _vertexAddress = address(_vertexBuffer);
        _meshAddress = address(_meshBuffer);
        _instanceAddress = address(_instanceBuffer);
    }

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    vk::Buffer indexBuffer() const { return *_indexBuffer; }
    vk::DeviceAddress vertexAddress() const { return _vertexAddress; }
    vk::DeviceAddress meshAddress() const { return _meshAddress; }
    vk::DeviceAddress instanceAddress() const { return _instanceAddress; }

    vk::Buffer drawBuffer() const { return *_drawBuffer; }
    uint32_t drawCount() const { return _drawCount; }

private:
    vma::raii::Buffer _vertexBuffer = nullptr;
    vma::raii::Buffer _indexBuffer = nullptr;
    vma::raii::Buffer _meshBuffer = nullptr;
    vma::raii::Buffer _instanceBuffer = nullptr;

    vma::raii::Buffer _drawBuffer = nullptr;
    uint32_t _drawCount = 0;

    vk::DeviceAddress _vertexAddress = 0;
    vk::DeviceAddress _meshAddress = 0;
    vk::DeviceAddress _instanceAddress = 0;

    std::vector<MeshInfo> _meshes;
    std::vector<Instance> _instances;

};

}