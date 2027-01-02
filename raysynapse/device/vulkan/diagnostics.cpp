// SPDX-License-Identifier: MIT
#include "diagnostics.hpp"
#include "../lost-device.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace raysynapse::gpu::vk {
void Diagnostics::configure(bool validate, bool shaders, std::span<const VkExtensionProperties> available,
                            std::vector<const char*>& names, VkInstanceCreateInfo& info) {
    const auto request = [&](const char* name) {
        const std::string_view wanted(name);
        if (!std::ranges::any_of(available, [&](const auto& entry) { return entry.extensionName == wanted; }))
            return false;
        if (std::ranges::find(names, wanted) == names.end())
            names.push_back(name);
        return true;
    };
    utils = request(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (!validate && !shaders) {
        if (!utils)
            render::writeLog(render::LogLevel::warning, "Vulkan",
                             "No VK_EXT_debug_utils. Only CPU pass names are available for device loss");
        return;
    }
    if (!utils)
        throw std::runtime_error(
            "Vulkan validation requires VK_EXT_debug_utils. Install a current Vulkan loader");
    info.enabledLayerCount = 1;
    info.ppEnabledLayerNames = &validation;
    registration.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    registration.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    registration.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    registration.pfnUserCallback = receive;
    registration.pUserData = this;
    info.pNext = &registration;
    if (shaders) {
#ifdef VK_EXT_validation_features
        if (!request(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME))
            throw std::runtime_error(
                "Config::debugShaders needs VK_EXT_validation_features. Update the Khronos validation layer");
        static constexpr VkValidationFeatureEnableEXT modes[]{
            VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT,
            VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_RESERVE_BINDING_SLOT_EXT};
        features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
        features.pNext = info.pNext;
        features.enabledValidationFeatureCount = 2;
        features.pEnabledValidationFeatures = modes;
        info.pNext = &features;
#else
        throw std::runtime_error("Config::debugShaders needs Vulkan headers with VK_EXT_validation_features");
#endif
    }
}

void Diagnostics::open(VkInstance instance, PFN_vkGetInstanceProcAddr lookup) {
    if (!utils)
        return;
    label =
        std::bit_cast<PFN_vkCmdInsertDebugUtilsLabelEXT>(lookup(instance, "vkCmdInsertDebugUtilsLabelEXT"));
    if (!registration.pfnUserCallback)
        return;
    auto create =
        std::bit_cast<PFN_vkCreateDebugUtilsMessengerEXT>(lookup(instance, "vkCreateDebugUtilsMessengerEXT"));
    destroy = std::bit_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        lookup(instance, "vkDestroyDebugUtilsMessengerEXT"));
    VkDebugUtilsMessengerEXT next{};
    if (!create || !destroy || create(instance, &registration, nullptr, &next) != VK_SUCCESS)
        throw std::runtime_error("Could not register the Vulkan validation messenger");
    messenger = next;
    inspect();
}

void Diagnostics::close(VkInstance instance) noexcept {
    if (messenger)
        destroy(instance, messenger, nullptr);
    messenger = VK_NULL_HANDLE;
}

VKAPI_ATTR VkBool32 VKAPI_CALL Diagnostics::receive(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                    VkDebugUtilsMessageTypeFlagsEXT types,
                                                    const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                    void* user) noexcept {
    auto& self = *static_cast<Diagnostics*>(user);
    // The loader reports a registered layer with a missing library as a general error. Such messages do not concern the
    // calls of this application.
    const bool ours = (types & ~VkDebugUtilsMessageTypeFlagsEXT(VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT)) != 0;
    const bool bad = ours && (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
    const auto* text = data && data->pMessage ? data->pMessage : "Unspecified Vulkan validation message";
    try {
        if (bad) {
            const std::lock_guard lock(self.guard);
            if (!self.failed.load()) {
                std::snprintf(self.first.data(), self.first.size(), "%s", text);
                self.failed.store(true);
            }
        }
        render::writeLog(bad ? render::LogLevel::error : render::LogLevel::warning, "Vulkan", text);
    } catch (...) {
        std::fprintf(stderr, "Vulkan: %s\n", text);
    }
    return VK_FALSE;
}

void Diagnostics::inspect() const {
    if (failed.load()) {
        const std::lock_guard lock(guard);
        if (failed.exchange(false))
            throw std::runtime_error(std::string("Vulkan validation failed. ") + first.data());
    }
}

void Diagnostics::pass(VkCommandBuffer cmd, const char* name) {
    if (recording.size() < 256)
        recording.emplace_back(name);
    if (label) {
        VkDebugUtilsLabelEXT mark{};
        mark.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        mark.pLabelName = name;
        label(cmd, &mark);
    }
}

void Diagnostics::submitted() noexcept {
    // An auxiliary upload or readback does not replace the camera's pass list.
    if (!recording.empty())
        last.swap(recording);
}

void Diagnostics::describe(LostDevice& loss) const {
    // A label identifies the pass for debuggers. It does not prove execution.
    loss.waiting = last;
}
} // namespace raysynapse::gpu::vk
