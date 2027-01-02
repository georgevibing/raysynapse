// SPDX-License-Identifier: MIT
#pragma once

#include <initializer_list>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu::vk {
inline constexpr VkImageUsageFlags sampledDepthUsage =
    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

struct DepthSupport {
    VkFormatFeatureFlags optimal{};
    VkSampleCountFlags samples{}; // For this exact optimal-tiled 2D usage.
};

struct DepthProfile {
    VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool requireD32 = false;

    bool accepts(DepthSupport support) const {
        VkFormatFeatureFlags needed = 0;
        if (usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            needed |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (usage & VK_IMAGE_USAGE_SAMPLED_BIT)
            needed |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            needed |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        if (usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            needed |= VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        return (support.optimal & needed) == needed && (support.samples & samples);
    }
};

// Pure depth formats only. No path reads their packed representation back on the CPU.
inline VkFormat chooseDepth(DepthProfile request, auto probe) {
    for (auto format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM}) {
        if (request.accepts(probe(format, request.usage)))
            return format;
        if (request.requireD32)
            break;
    }
    return VK_FORMAT_UNDEFINED;
}
} // namespace raysynapse::gpu::vk
