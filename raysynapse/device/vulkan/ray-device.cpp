// SPDX-License-Identifier: MIT
#include "ray-device.hpp"
#include "context.hpp"
#include <algorithm>
#include <array>
#include <cstring>

namespace raysynapse::gpu::vk {
uint32_t RayDevice::version() const {
#if RAYSYNAPSE_VULKAN_RAY_QUERY
    if (requested) {
        const auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
            vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
        uint32_t supported{};
        if (enumerate && enumerate(&supported) == VK_SUCCESS && supported >= VK_API_VERSION_1_2)
            return VK_API_VERSION_1_2;
    }
#endif
    return VK_API_VERSION_1_1;
}

#if RAYSYNAPSE_VULKAN_RAY_QUERY
bool RayRequest::enable(RayDevice& rays, VkPhysicalDevice physical, VkDeviceCreateInfo& info) {
    if (rays.version() < VK_API_VERSION_1_2)
        return false;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical, &props);
    if (props.apiVersion < VK_API_VERSION_1_2)
        return false;
    constexpr std::array required{VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                  VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                  VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
    uint32_t count{};
    check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr),
          "Enumerate Vulkan ray query extensions");
    std::vector<VkExtensionProperties> available(count);
    const auto status = vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, available.data());
    if (status == VK_INCOMPLETE)
        return false;
    check(status, "Read Vulkan ray query extensions");
    for (const auto* name : required)
        if (std::none_of(available.begin(), available.end(),
                         [&](const auto& extension) { return !std::strcmp(extension.extensionName, name); }))
            return false;

    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R32G32B32_SFLOAT, &format);
    if (!(format.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR))
        return false;
    queries.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    structures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    addresses.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
    addresses.pNext = &structures;
    structures.pNext = &queries;
    descriptors.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
    queries.pNext = &descriptors;
    VkPhysicalDeviceFeatures2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &addresses};
    vkGetPhysicalDeviceFeatures2(physical, &all);
    if (!queries.rayQuery || !structures.accelerationStructure || !addresses.bufferDeviceAddress)
        return false;

    rays.limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 details{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rays.limits};
    vkGetPhysicalDeviceProperties2(physical, &details);
    if (!rays.limits.maxGeometryCount || !rays.limits.maxPrimitiveCount || !rays.limits.maxInstanceCount ||
        !rays.limits.minAccelerationStructureScratchOffsetAlignment ||
        !rays.limits.maxDescriptorSetAccelerationStructures ||
        !rays.limits.maxPerStageDescriptorAccelerationStructures)
        return false;

    // Full transport shades individual hits from a table of material maps.
    // The independent shadow-only path also works without this feature.
    rays.indexed =
        descriptors.runtimeDescriptorArray && descriptors.shaderSampledImageArrayNonUniformIndexing;
    queries = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, nullptr, VK_TRUE};
    if (rays.indexed) {
        descriptors = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
        descriptors.runtimeDescriptorArray = VK_TRUE;
        descriptors.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        queries.pNext = &descriptors;
    }
    structures = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &queries, VK_TRUE};
    addresses = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, &structures, VK_TRUE};
    for (uint32_t i = 0; i < info.enabledExtensionCount; ++i)
        names.push_back(info.ppEnabledExtensionNames[i]);
    names.insert(names.end(), required.begin(), required.end());
    info.enabledExtensionCount = uint32_t(names.size());
    info.ppEnabledExtensionNames = names.data();
    info.pNext = &addresses;
    return true;
}

bool RayDevice::connect(VkDevice device) {
    const auto load = [device]<class T>(T& entry, const char* name) {
        entry = reinterpret_cast<T>(vkGetDeviceProcAddr(device, name));
        return entry != nullptr;
    };
    return load(address, "vkGetBufferDeviceAddress") &&
           load(sizes, "vkGetAccelerationStructureBuildSizesKHR") &&
           load(create, "vkCreateAccelerationStructureKHR") &&
           load(destroy, "vkDestroyAccelerationStructureKHR") &&
           load(treeAddress, "vkGetAccelerationStructureDeviceAddressKHR") &&
           load(build, "vkCmdBuildAccelerationStructuresKHR");
}
#else
bool RayRequest::enable(RayDevice&, VkPhysicalDevice, VkDeviceCreateInfo&) {
    return false;
}
bool RayDevice::connect(VkDevice) {
    return false;
}
#endif
} // namespace raysynapse::gpu::vk
