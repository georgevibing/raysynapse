// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu {
struct LostDevice;

namespace vk {
// Only allocated with validation or explicit labels. Keep callback data alive
// from vkCreateInstance until vkDestroyInstance, including failed setup.
class Diagnostics final {
  public:
    static constexpr const char* validation = "VK_LAYER_KHRONOS_validation";
    void configure(bool validate, bool shaders, std::span<const VkExtensionProperties> available,
                   std::vector<const char*>& names, VkInstanceCreateInfo&);
    void open(VkInstance, PFN_vkGetInstanceProcAddr lookup = vkGetInstanceProcAddr);
    void close(VkInstance) noexcept;

    // Vulkan callbacks can arrive on another thread. Never let a C++ exception
    // escape into the loader. Report at a safe boundary on the submitting thread.
    [[nodiscard]] bool faulted() const noexcept { return failed.load(); }
    void inspect() const;
    void begin() { recording.clear(); }
    void pass(VkCommandBuffer, const char* name);
    void submitted() noexcept;
    void describe(LostDevice&) const;

  private:
    VkDebugUtilsMessengerCreateInfoEXT registration{};
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroy{};
    PFN_vkCmdInsertDebugUtilsLabelEXT label{};
    bool utils{};
#ifdef VK_EXT_validation_features
    VkValidationFeaturesEXT features{};
#endif
    std::vector<std::string> recording, last;
    mutable std::atomic<bool> failed{};
    mutable std::mutex guard;
    std::array<char, 4096> first{};

    static VKAPI_ATTR VkBool32 VKAPI_CALL receive(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                  VkDebugUtilsMessageTypeFlagsEXT,
                                                  const VkDebugUtilsMessengerCallbackDataEXT*,
                                                  void*) noexcept;
};
} // namespace vk
} // namespace raysynapse::gpu
