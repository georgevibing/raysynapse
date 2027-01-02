// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu::vk {
// A mapped buffer that is only a transfer destination is used for readback. Cached memory makes CPU reads much faster. It
// is slower for the GPU, so other buffers do not request it.
inline VkMemoryPropertyFlags mappedPreference(VkBufferUsageFlags usage) noexcept {
    return VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
           (usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
}

// An editable vertex buffer can also accept transfer writes. It is still
// primarily consumed by the GPU. So is storage that only the processor writes.
// Keep staging and readback on their own path.
inline uint32_t mappedGeometryType(const VkPhysicalDeviceMemoryProperties& memory,
                                   const VkMemoryRequirements& requirements, VkBufferUsageFlags usage,
                                   uint32_t fallback) noexcept {
    constexpr VkBufferUsageFlags stored = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (!(usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) &&
        (usage & (stored | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) != stored)
        return fallback;
    constexpr VkMemoryPropertyFlags required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        const auto& type = memory.memoryTypes[i];
        if ((requirements.memoryTypeBits & (1u << i)) && (type.propertyFlags & required) == required &&
            !(type.propertyFlags &
              (VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT)) &&
            requirements.size <= memory.memoryHeaps[type.heapIndex].size)
            return i;
    }
    return fallback;
}
} // namespace raysynapse::gpu::vk
