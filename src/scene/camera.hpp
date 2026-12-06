#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <vk_mem_alloc_raii.hpp>

#include "core/context.hpp"
#include "core/frame.hpp"
#include "core/window.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstring>
#include <iterator>

namespace rh {

struct transformMatrices {
    glm::mat4 view;
    glm::mat4 projection;
    glm::mat4 viewProjection; //Model gets folded into here
    glm::vec4 frustum[5];
};

static_assert(sizeof(transformMatrices) == 272, "must match the GLSL CameraBuffer (scalar layout)");

class Camera {
public:
    Camera(const Context& context, Window& window, vk::Extent2D extent)
        : _window(window)
    {
        vma::AllocationInfo allocInfo{};
        _buffer = vma::raii::Buffer(context.allocator(),
            vk::BufferCreateInfo{
                .size = sizeof(transformMatrices) * MAX_FRAMES_IN_FLIGHT,
                .usage = vk::BufferUsageFlagBits::eStorageBuffer |
                            vk::BufferUsageFlagBits::eShaderDeviceAddress
            },
            vma::AllocationCreateInfo{
                .flags = vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                            vma::AllocationCreateFlagBits::eMapped,
                .usage = vma::MemoryUsage::eAuto
            },
            vk::Optional<vma::AllocationInfo>(&allocInfo)
        );
        _mapped = allocInfo.pMappedData;
        _bufferAddress = context.device().getBufferAddress(
            vk::BufferDeviceAddressInfo{ .buffer = *_buffer });
        onResize(extent);

        glfwSetInputMode(_window.windowHandle(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        glfwGetCursorPos(_window.windowHandle(), &_lastMouseX, &_lastMouseY);
    }

    void onResize(vk::Extent2D extent) {
        _aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);
    }

    void update(uint32_t slot, float deltaTime) {
        processInput(deltaTime);

        const glm::vec3 forward = directionVector();
        const glm::mat4 view = glm::lookAt(_position, _position + forward, glm::vec3(0.0f, 1.0f, 0.0f));

        const float f = 1.0f / glm::tan(glm::radians(_fov) * 0.5f);
        glm::mat4 proj{ 0.0f };
        proj[0][0] = f / _aspect;
        proj[1][1] = -f;
        proj[2][3] = -1.0f;
        proj[3][2] = NEAR_PLANE;

        //Extract frustum planes from view-projection matrix (Grib-Hartmann)
        const glm::mat4 vp = proj * view;
        transformMatrices data = { .view = view, .projection = proj, .viewProjection = vp };

        const glm::mat4 t = glm::transpose(vp);

        data.frustum[0] = t[3] + t[0]; // left
        data.frustum[1] = t[3] - t[0]; // right
        data.frustum[2] = t[3] + t[1]; // bottom
        data.frustum[3] = t[3] - t[1]; // top
        data.frustum[4] = t[3] - t[2]; // near

        for (auto& p : data.frustum) {
            p /= glm::length(glm::vec3(p));
        }

        const bool freezeKeyDown = glfwGetKey(_window.windowHandle(), GLFW_KEY_F) == GLFW_PRESS;
        if (freezeKeyDown && !_freezeKeyDown) {
            _freeze = !_freeze;
            if (_freeze) {
                std::copy(std::begin(data.frustum), std::end(data.frustum), _frozenPlanes);
            }
        }
        _freezeKeyDown = freezeKeyDown;

        if (_freeze) {
            std::copy(std::begin(_frozenPlanes), std::end(_frozenPlanes), data.frustum);
        }

        auto* dst = static_cast<transformMatrices*>(_mapped) + slot;
        memcpy(dst, &data, sizeof(data));
    }

    // Address of the current slot's transformMatrices record; the shader
    // dereferences this directly via buffer_reference, the same way it
    // dereferences the vertex buffer.
    vk::DeviceAddress bufferAddress(uint32_t slot) const {
        return _bufferAddress + static_cast<vk::DeviceAddress>(slot) * sizeof(transformMatrices);
    }

    bool frozen() const { return _freeze; }

private:
    Window& _window;

    vma::raii::Buffer _buffer = nullptr;
    void* _mapped = nullptr;
    vk::DeviceAddress _bufferAddress = 0;
    float _aspect = 1.0f;
    float _fov = 60.0f;

    glm::vec3 _position{ 3.0f, 2.5f, 3.0f };
    float _yaw = -135.0f;
    float _pitch = -30.5f;

    double _lastMouseX = 0.0;
    double _lastMouseY = 0.0;

    bool _freeze = false;
    bool _freezeKeyDown = false;
    glm::vec4 _frozenPlanes[5]{};

    static constexpr float NEAR_PLANE = 0.1f;
    static constexpr float MOUSE_SENSITIVITY = 0.1f;
    static constexpr float MOVE_SPEED = 3.0f;
    static constexpr float ZOOM_SENSITIVITY = 2.0f; // degrees of FOV per scroll step
    static constexpr float MIN_FOV = 10.0f;
    static constexpr float MAX_FOV = 90.0f;

    glm::vec3 directionVector() const {
        const float yawRad = glm::radians(_yaw);
        const float pitchRad = glm::radians(_pitch);
        return glm::normalize(
            glm::vec3(
                glm::cos(pitchRad) * glm::cos(yawRad),
                glm::sin(pitchRad),
                glm::cos(pitchRad) * glm::sin(yawRad)
        ));
    }

    void processInput(float deltaTime) {
        GLFWwindow* handle = _window.windowHandle();

        double mouseX = 0.0;
        double mouseY = 0.0;

        glfwGetCursorPos(handle, &mouseX, &mouseY);

        const float dx = static_cast<float>(mouseX - _lastMouseX);
        const float dy = static_cast<float>(mouseY - _lastMouseY);
        _yaw += dx * MOUSE_SENSITIVITY;
        _pitch = glm::clamp(_pitch - dy * MOUSE_SENSITIVITY, -89.0f, 89.0f);

        _lastMouseX = mouseX;
        _lastMouseY = mouseY;

        _fov = glm::clamp(_fov - _window.scrollDelta() * ZOOM_SENSITIVITY, MIN_FOV, MAX_FOV);
        _window.clearScrollDelta();

        const glm::vec3 fwd = directionVector();
        const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
        const glm::vec3 up{ 0.0f, 1.0f, 0.0f };

        const float speed = MOVE_SPEED * deltaTime;

        if (glfwGetKey(handle, GLFW_KEY_W) == GLFW_PRESS) _position += fwd * speed;
        if (glfwGetKey(handle, GLFW_KEY_S) == GLFW_PRESS) _position -= fwd * speed;
        if (glfwGetKey(handle, GLFW_KEY_D) == GLFW_PRESS) _position += right * speed;
        if (glfwGetKey(handle, GLFW_KEY_A) == GLFW_PRESS) _position -= right * speed;
        if (glfwGetKey(handle, GLFW_KEY_SPACE) == GLFW_PRESS) _position += up * speed;
        if (glfwGetKey(handle, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) _position -= up * speed;
    }

};

}