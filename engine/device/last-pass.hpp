#pragma once

#include <cstdint>

#if defined(ENGINE_VULKAN) || defined(ENGINE_EXPERIMENTAL_VULKAN)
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

namespace engine::gpu {
// Code of the game that draws over the finished picture by itself, such as a panel of Dear ImGui. Give it to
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
#if defined(ENGINE_VULKAN) || defined(ENGINE_EXPERIMENTAL_VULKAN)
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
        WGPUDeviceImpl* device = nullptr; // The same as WGPUDevice and its like.
        WGPUQueueImpl* queue = nullptr;
        WGPURenderPassEncoderImpl* pass = nullptr;
#endif
    };
    static constexpr unsigned framesInFlight = 3; // How many frames the graphics card can still read from.

    virtual ~LastPass() = default;
    // What it throws comes out of Pipeline::draw, and that frame is not sent. The window then keeps its last picture. In a
    // browser it is empty until the next frame, because a page cannot give back a canvas picture that it took.
    virtual void draw(const Frame& frame) = 0;
};
} // namespace engine::gpu
