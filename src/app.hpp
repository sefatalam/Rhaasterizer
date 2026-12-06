#pragma once

#include "core/context.hpp"
#include "core/window.hpp"
#include "core/swapchain.hpp"
#include "core/frame.hpp"
#include "core/image.hpp"
#include "gfx/pipeline.hpp"
#include "scene/camera.hpp"
#include "scene/loader.hpp"
#include "scene/mesh.hpp"
#include "scene/scene.hpp"
#include "render/gpu_timer.hpp"
#include "render/overlay.hpp"
#include "render/culling.hpp"
#include "render/draw_stream.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <chrono>
#include <optional>
#include <vector>

namespace rh {

class App {
public:
    static constexpr const char* MODEL_PATH = ASSET_DIR "FlightHelmet.gltf";

    App() {
        SceneData data;
        loadGltf(data, MODEL_PATH);
        replicate(data, GRID_SIZE, GRID_SPACING);
        buildFloor(data);   // after replicate, or the floor gets copied too
        _scene.emplace(_context, data);
        _drawStream.emplace(_context, _scene->instanceCount());
        buildDepthImages();
    }

    void run() {
        auto prevTime = std::chrono::steady_clock::now();
        while (!_window.shouldClose()) {
            _window.pollEvents();
            const auto now = std::chrono::steady_clock::now();
            const float deltaTime = std::chrono::duration<float>(now - prevTime).count();
            prevTime = now;
            drawFrame(deltaTime);
        }
        _context.device().waitIdle();
    }

private:
    static constexpr vk::Format DEPTH_FORMAT = vk::Format::eD32Sfloat;
    static constexpr float FLOOR_HALF_EXTENT = 10.0f;
    static constexpr int   GRID_SIZE = 8;   // n x n copies of the loaded model
    static constexpr float GRID_SPACING = 2.5f;

    // Hand-authored, appended into the same SceneData the loader filled.
    // Winding matches the old hardcoded cube's verified top face
    // (CCW as seen from +Y, cullMode eBack).
    void buildFloor(SceneData& data) {
        const std::vector<Vertex> vertices{
            { { -FLOOR_HALF_EXTENT, 0.0f, -FLOOR_HALF_EXTENT }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f } },
            { { -FLOOR_HALF_EXTENT, 0.0f,  FLOOR_HALF_EXTENT }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f } },
            { {  FLOOR_HALF_EXTENT, 0.0f,  FLOOR_HALF_EXTENT }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f } },
            { {  FLOOR_HALF_EXTENT, 0.0f, -FLOOR_HALF_EXTENT }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f } },
        };
        const std::vector<uint32_t> indices{ 0, 1, 2, 0, 2, 3 };
        data.addInstance(data.appendMesh(vertices, indices), glm::mat4{ 1.0f });
    }

    // Culling proves nothing against a single object at the origin, so fan the
    // loaded instances out over a centred grid. Only Instance records are
    // duplicated, never geometry -- the point of the merged buffers.
    static void replicate(SceneData& data, int gridSize, float spacing) {
        const std::vector<Instance> original = data.instances;
        data.instances.clear();
        const float offset = (gridSize - 1) * spacing * 0.5f;
        for (int z = 0; z < gridSize; ++z) {
            for (int x = 0; x < gridSize; ++x) {
                const glm::vec3 t{ x * spacing - offset, 0.0f, z * spacing - offset };
                for (const Instance& inst : original) {
                    data.addInstance(inst.meshIndex,
                        glm::translate(glm::mat4{ 1.0f }, t) * inst.transform);
                }
            }
        }
    }

    void drawFrame(float deltaTime) {
        _frames.waitForSlot();
        _gpuTimer.beginFrame(_frames.slotIndex());
        _visibleCount = _drawStream->readVisibleCount(_frames.slotIndex());

        const auto imageIndex = _frames.acquire(_swapchain);
        if (!imageIndex) {
            recreate();
            return;
        }

        _overlay.newFrame();
        buildUi();

        const vk::Image image = _swapchain.images()[*imageIndex];
        GPUImage& depth = _depthImages[_frames.slotIndex()];

        const vk::ImageSubresourceRange colorSubresource{
            .aspectMask = vk::ImageAspectFlagBits::eColor,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1
        };

        const vk::ImageSubresourceRange depthSubresource{
            .aspectMask = vk::ImageAspectFlagBits::eDepth,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1
        };

        vk::CommandBuffer cmdBuffer = _frames.beginRecording();

        //eUndefined -> eColorAttachmentOptimal
        const vk::ImageMemoryBarrier2 undefToColorAttachment {
            .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits2::eNone,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
            .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
            .image = image,
            .subresourceRange = colorSubresource
        };

        //eUndefined -> eDepthStencilAttachmentOptimal
        const vk::ImageMemoryBarrier2 undefToDepthAttachment {
            .srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests,
            .srcAccessMask = vk::AccessFlagBits2::eNone,
            .dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                             vk::PipelineStageFlagBits2::eLateFragmentTests,
            .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
            .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
            .image = *depth.image,
            .subresourceRange = depthSubresource
        };

        const std::array preRenderBarriers{ undefToColorAttachment, undefToDepthAttachment };

        const vk::DependencyInfo preRenderDependency{
            .imageMemoryBarrierCount = static_cast<uint32_t>(preRenderBarriers.size()),
            .pImageMemoryBarriers = preRenderBarriers.data()
        };

        cmdBuffer.pipelineBarrier2(preRenderDependency);

        const vk::RenderingAttachmentInfo colorAttachmentRenderInfo{
            .imageView = *_swapchain.imageViews()[*imageIndex],
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{
                vk::ClearColorValue{ std::array<float, 4>{ 0.5f, 0.5f, 0.5f, 1.0f }}
            }
        };

        const vk::RenderingAttachmentInfo depthAttachmentRenderInfo{
            .imageView = *depth.view,
            .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eDontCare,
            .clearValue = vk::ClearValue{ vk::ClearDepthStencilValue{ 1.0f, 0 } }
        };

        const vk::RenderingInfo renderInfo {
            .renderArea = {
                .offset = { .x = 0, .y = 0},
                .extent = _swapchain.extent()
            },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachmentRenderInfo,
            .pDepthAttachment = &depthAttachmentRenderInfo
        };

        const vk::Viewport viewport{
            .x        = 0.0f,
            .y        = 0.0f,
            .width    = static_cast<float>(_swapchain.extent().width),
            .height   = static_cast<float>(_swapchain.extent().height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f
        };

        const vk::Rect2D scissor{
            .offset = { .x = 0, .y = 0 },
            .extent = _swapchain.extent()
        };

        _camera.update(_frames.slotIndex(), deltaTime);
        const vk::DeviceAddress cameraAddress = _camera.bufferAddress(_frames.slotIndex());
        const uint32_t slot = _frames.slotIndex();

        _gpuTimer.stamp(cmdBuffer);
        _culling.record(cmdBuffer, *_drawStream, slot, CullPushConstants {
            .instances = _scene->instanceAddress(),
            .meshes = _scene->meshAddress(),
            .camera = cameraAddress,
            .draws = _drawStream->drawAddress(slot),
            .drawCount = _drawStream->countAddress(slot),
            .instanceCount = _scene->instanceCount()
        });

        _gpuTimer.stamp(cmdBuffer);
        cmdBuffer.beginRendering(renderInfo);
        cmdBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *_pipeline.pipelineHandle());
        cmdBuffer.setViewport(0, viewport);
        cmdBuffer.setScissor(0, scissor);

        const PushConstants pushConstants{
            .vertexBuffer = _scene->vertexAddress(),
            .camera = cameraAddress,
            .instances = _scene->instanceAddress()
        };
        cmdBuffer.pushConstants<PushConstants>(*_pipeline.pipelineLayout(),
            vk::ShaderStageFlagBits::eVertex, 0, pushConstants);
        cmdBuffer.bindIndexBuffer(_scene->indexBuffer(), 0, vk::IndexType::eUint32);

        cmdBuffer.drawIndexedIndirectCount(
            _drawStream->drawBuffer(slot), 0,
            _drawStream->countBuffer(slot), 0,
            _drawStream->capacity(),
            sizeof(vk::DrawIndexedIndirectCommand));

        cmdBuffer.endRendering();
        _gpuTimer.stamp(cmdBuffer);

        const vk::MemoryBarrier2 sceneToUi{
            .srcStageMask  = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .dstStageMask  = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                             vk::AccessFlagBits2::eColorAttachmentWrite
        };
        cmdBuffer.pipelineBarrier2(vk::DependencyInfo{
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &sceneToUi
        });

        _overlay.record(cmdBuffer, *_swapchain.imageViews()[*imageIndex], _swapchain.extent());
        _gpuTimer.stamp(cmdBuffer);

        //eColorAttachmentOptimal -> ePresentSrcKHR
        const vk::ImageMemoryBarrier2 colorAttachmentToPresent{
            .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eBottomOfPipe,
            .dstAccessMask = vk::AccessFlagBits2::eNone,
            .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .newLayout = vk::ImageLayout::ePresentSrcKHR,
            .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
            .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
            .image = image,
            .subresourceRange = colorSubresource
        };

        const vk::DependencyInfo presentDependency{
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &colorAttachmentToPresent
        };

        cmdBuffer.pipelineBarrier2(presentDependency);

        if (!_frames.submitAndPresent(_swapchain, *imageIndex) || _window.resized()) {
            _window.clearResized();
            recreate();
        }
    }

    void buildUi() {
        _cullMs += (_gpuTimer.ms(0, 1) - _cullMs) * 0.05;
        _drawMs += (_gpuTimer.ms(1, 2) - _drawMs) * 0.05;
        _uiMs   += (_gpuTimer.ms(2, 3) - _uiMs)   * 0.05;

        const ImGuiIO& io = ImGui::GetIO();
        const vk::Extent2D extent = _swapchain.extent();

        constexpr ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs;

        ImGui::SetNextWindowPos({ 10.0f, 10.0f });
        ImGui::SetNextWindowBgAlpha(0.6f);
        ImGui::Begin("Stats", nullptr, flags);
        ImGui::TextUnformatted(_context.deviceName().c_str());
        ImGui::Text("%u x %u", extent.width, extent.height);
        ImGui::Separator();
        ImGui::Text("gpu cull  %7.3f ms", _cullMs);
        ImGui::Separator();
        ImGui::Text("frame     %7.3f ms  (%.0f fps)", 1000.0f / io.Framerate, io.Framerate);
        ImGui::Text("gpu scene %7.3f ms", _drawMs);
        ImGui::Text("gpu ui    %7.3f ms", _uiMs);
        ImGui::Separator();
        ImGui::Text("grid      %d x %d", GRID_SIZE, GRID_SIZE);
        ImGui::Text("visible   %u / %u", _visibleCount, _scene->instanceCount());
        if (_camera.frozen()) {
            ImGui::TextColored({ 1.0f, 0.4f, 0.4f, 1.0f }, "FROZEN    culling frustum (F)");
        }
        ImGui::End();
    }

    void recreate() {
        _swapchain.recreate();
        _frames.onSwapchainRecreate(_swapchain);
        _camera.onResize(_swapchain.extent());
        buildDepthImages();
    }

    void buildDepthImages() {
        _depthImages.clear();
        _depthImages.reserve(MAX_FRAMES_IN_FLIGHT);
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
            _depthImages.push_back(createImage(_context, _swapchain.extent(), DEPTH_FORMAT,
                vk::ImageUsageFlagBits::eDepthStencilAttachment,
                vk::ImageAspectFlagBits::eDepth));
        }
    }

    Window    _window{1600, 900, "Rhaast"};
    Context   _context{_window};
    Swapchain _swapchain{_context, _window};
    FrameRing _frames{_context, _swapchain};
    GPUTimer  _gpuTimer{_context};
    Pipeline  _pipeline{_context, _swapchain.format(), DEPTH_FORMAT};
    Culling   _culling{_context};
    Camera    _camera{_context, _window, _swapchain.extent()};
    Overlay   _overlay{_context, _window, _swapchain};

    std::optional<Scene>      _scene;
    std::optional<DrawStream> _drawStream;
    std::vector<GPUImage>     _depthImages;

    uint32_t _visibleCount = 0;
    double _cullMs = 0.0;
    double _drawMs = 0.0;
    double _uiMs   = 0.0;
};
}
