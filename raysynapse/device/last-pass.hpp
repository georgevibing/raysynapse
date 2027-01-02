#pragma once

#include <cstdint>

#if defined(RAYSYNAPSE_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
#include <vulkan/vulkan_core.h>
#elif defined(_WIN32)
struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12GraphicsCommandList;
#else
struct WGPUDeviceImpl;
struct WGPUQueueImpl;
struct WGPURenderPassEncoderImpl;
#endif

namespace raysynapse::gpu {
// Host callback that draws over the finished image, such as a Dear ImGui panel. Assign it to
// Effects::lastPass. See docs/own-panels.md.
class LastPass {
  public:
    // Borrowed until draw returns. The picture is the only target, already set, and has no depth.
    struct Frame {
        unsigned width = 0, height = 0; // Of the picture, in pixels.
        std::uint32_t format = 0;       // VkFormat, DXGI_FORMAT or WGPUTextureFormat.
        // Multiply colours by white on an HDR display. Use linear light for
        // native scRGB and sRGB for the browser canvas.
        bool hdr = false;
        float white = 1;
#if defined(RAYSYNAPSE_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
        // Record inline in subpass zero. Leave the pass and command buffer
        // open. The renderer submits them after draw returns.
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        std::uint32_t family = 0;
        VkQueue queue = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkRenderPass pass = VK_NULL_HANDLE;
#elif defined(_WIN32)
        ID3D12Device* device = nullptr;
        ID3D12CommandQueue* queue = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;
#else
        WGPUDeviceImpl* device = nullptr; // The type behind WGPUDevice. The next two follow the same pattern.
        WGPUQueueImpl* queue = nullptr;
        WGPURenderPassEncoderImpl* pass = nullptr;
#endif
    };
    static constexpr unsigned framesInFlight = 3; // Frames that the GPU can still be reading.

    virtual ~LastPass() = default;
    // An exception propagates out of Pipeline::draw and the frame is not submitted. The window then keeps its last
    // image. In a browser the canvas is empty until the next frame, because an acquired canvas texture cannot be
    // returned.
    virtual void draw(const Frame& frame) = 0;
};
} // namespace raysynapse::gpu
