// SPDX-License-Identifier: MIT
#pragma once

#include <vulkan/vulkan.h>
#include <vector>

#if defined(VK_VERSION_1_2) && defined(VK_KHR_acceleration_structure) && defined(VK_KHR_ray_query)
#define RAYSYNAPSE_VULKAN_RAY_QUERY 1
#else
#define RAYSYNAPSE_VULKAN_RAY_QUERY 0
#endif

namespace raysynapse::gpu::vk {
// Keep the base Vulkan 1.1 path free of optional loader symbols. Select 1.2
// only for requested queries and load the acceleration entry points from
// the enabled device, so different contexts can use different adapters.
struct RayDevice {
    bool requested{}, indexed{};
    [[nodiscard]] uint32_t version() const;
    [[nodiscard]] bool connect(VkDevice);
    [[nodiscard]] static VkBufferUsageFlags input(bool enabled) noexcept {
#if RAYSYNAPSE_VULKAN_RAY_QUERY
        if (enabled)
            return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
#else
        (void)enabled;
#endif
        return 0;
    }
#if RAYSYNAPSE_VULKAN_RAY_QUERY
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{};
    PFN_vkGetBufferDeviceAddress address{};
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes{};
    PFN_vkCreateAccelerationStructureKHR create{};
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    PFN_vkGetAccelerationStructureDeviceAddressKHR treeAddress{};
    PFN_vkCmdBuildAccelerationStructuresKHR build{};
#endif
};

// Local storage for the feature chain, alive through vkCreateDevice.
struct RayRequest {
    bool enable(RayDevice&, VkPhysicalDevice, VkDeviceCreateInfo&);
#if RAYSYNAPSE_VULKAN_RAY_QUERY
    VkPhysicalDeviceBufferDeviceAddressFeatures addresses{};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR structures{};
    VkPhysicalDeviceRayQueryFeaturesKHR queries{};
    VkPhysicalDeviceDescriptorIndexingFeatures descriptors{};
    std::vector<const char*> names;
#endif
};
} // namespace raysynapse::gpu::vk
