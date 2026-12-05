#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "core/context.hpp"
#include "core/swapchain.hpp"
#include "core/window.hpp"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace rh {
class Overlay {
public:
    Overlay(const Context& context, const Window& window, const Swapchain& swapchain) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::StyleColorsDark();

        ImGui_ImplGlfw_InitForVulkan(window.windowHandle(), true);

        const VkFormat colorFormat = static_cast<VkFormat>(swapchain.format());

        ImGui_ImplVulkan_InitInfo info {
            .ApiVersion = VK_API_VERSION_1_4,
            .Instance = *context.instance(),
            .PhysicalDevice = *context.physical(),
            .Device = *context.device(),
            .QueueFamily = context.graphicsFamily(),
            .Queue = context.graphicsQueue(),
            .DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE,
            .MinImageCount = 2,
            .ImageCount = swapchain.imageCount(),
            .PipelineInfoMain = {
                .PipelineRenderingCreateInfo = {
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                    .colorAttachmentCount = 1,
                    .pColorAttachmentFormats = &colorFormat
                }
            },
            .UseDynamicRendering = true,
            .CheckVkResultFn = checkResult
        };

        if (!ImGui_ImplVulkan_Init(&info)) {
            throw std::runtime_error("ImGui Vulkan failed to initialise");
        }
    }

    ~Overlay() {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }

    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    void newFrame() {
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
    }

    void record(vk::CommandBuffer cmd, vk::ImageView target, vk::Extent2D extent) {
        ImGui::Render();

        const vk::RenderingAttachmentInfo color{
            .imageView = target,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore
        };

        const vk::RenderingInfo renderInfo{
            .renderArea = { .offset = { .x = 0, .y = 0 }, .extent = extent },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color
        };

        cmd.beginRendering(renderInfo);
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
        cmd.endRendering();
    }

private:
    static void checkResult(VkResult result) {
        if (result < 0) {
            std::fprintf(stderr, "ImGui Vulkan error: %d\n", static_cast<int>(result));
            std::abort();
        }
    }
};
}