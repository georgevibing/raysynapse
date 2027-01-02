// SPDX-License-Identifier: MIT
#pragma once

#include <span>
#include <stdexcept>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu {
// The native window no longer backs this surface. Release the device and
// create a new one on the render thread after a live window is available.
// Ordinary resizes and an out-of-date swapchain do not throw this exception.
class VulkanSurfaceLost final : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

// Optional Config::vulkanSurface. The host owns the window and its event loop. The
// descriptor, extension names and user pointer are borrowed during construction.
// Keep the window alive until the device is destroyed. VK_KHR_surface is implicit.
struct VulkanSurface {
    std::span<const char* const> extensions{}; // Instance extensions needed by the host window library.
    void* user = nullptr;
    // Create a new surface on the given instance with a null allocator. Ownership
    // passes to the renderer. Throw or return VK_NULL_HANDLE if creation fails.
    VkSurfaceKHR (*create)(VkInstance, void*) = nullptr;
    // Optional window-library teardown in place of vkDestroySurfaceKHR. The
    // function must stay callable until device destruction. No user pointer is retained.
    void (*destroy)(VkInstance, VkSurfaceKHR) noexcept = nullptr;
};
} // namespace raysynapse::gpu
