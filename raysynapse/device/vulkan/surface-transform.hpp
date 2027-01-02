// SPDX-License-Identifier: MIT
#pragma once

#include <vulkan/vulkan.h>

namespace raysynapse::gpu::vk {
// Android can report SUBOPTIMAL on every present while the compositor rotates
// an identity swapchain. Only the Android surface path records this exception.
class SurfaceTransform {
  public:
    void created(VkSurfaceTransformFlagBitsKHR current, VkSurfaceTransformFlagBitsKHR applied) noexcept {
        constexpr auto rotated = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR |
                                 VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR |
                                 VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
        rotation = applied == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR && (current & rotated)
                       ? current
                       : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        pending = false;
    }

    // Acquisition has already signaled a semaphore. Defer any fallible queries
    // until the submission has consumed it and before acquiring the next image.
    bool rebuild(VkResult status) noexcept {
        if (status != VK_SUBOPTIMAL_KHR && status != VK_ERROR_OUT_OF_DATE_KHR)
            return false;
        pending = status == VK_SUBOPTIMAL_KHR && rotation != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        return !pending;
    }
    bool recheck() const noexcept { return pending; }
    bool changed(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D drawable) noexcept {
        pending = false;
        return caps.currentTransform != rotation ||
               !(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ||
               !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
               caps.currentExtent.width != drawable.width || caps.currentExtent.height != drawable.height;
    }

  private:
    VkSurfaceTransformFlagBitsKHR rotation = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    bool pending = false;
};
} // namespace raysynapse::gpu::vk
