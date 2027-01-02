// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/view-images.hpp"
#include "effects.hpp"
#include <array>

namespace raysynapse::gpu::vk {

// An image that the scene draws into. The depth format depends on the device.
[[nodiscard]] inline Image drawnImage(Context& context, const rhi::ImageDesc& wanted, VkFormat depthType = VK_FORMAT_UNDEFINED,
                                      VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                      VkImageCreateFlags flags = 0) {
    const bool deep = rhi::deep(wanted.format);
    const auto colour = wanted.format == rhi::Format::display ? output : hdr;
    return Image(context, {wanted.size.width, wanted.size.height}, deep ? depthType : colour, usage,
                 deep ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, wanted.levels, wanted.depth,
                 VkSampleCountFlagBits(wanted.samples), flags);
}

// Attachments of a scene pass: light, motion and depth.
struct LightSurfaces {
    Image a, b, depth;
    Framebuffer frame;
    LightSurfaces(Context& context, const std::array<rhi::ImageDesc, 3>& wanted, VkRenderPass pass, VkFormat depthType,
                  VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
        : a(drawnImage(context, wanted[0])), b(drawnImage(context, wanted[1])), depth(drawnImage(context, wanted[2], depthType, depthUsage)),
          frame(framebuffer(context.device, pass, a.extent, std::array{a.view, b.view, depth.view})) {}
};

} // namespace raysynapse::gpu::vk
