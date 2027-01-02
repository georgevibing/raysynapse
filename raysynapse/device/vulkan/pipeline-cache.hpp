// SPDX-License-Identifier: MIT
#pragma once

#include "../pipeline-storage.hpp"
#include <atomic>
#include <memory>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu::vk {

// Each logical device owns its cache. Ordinary pipeline creation uses the
// driver's internal synchronization. Read back only after all users finish.
class PipelineCache {
  public:
    struct Driver {
        PFN_vkCreatePipelineCache create;
        PFN_vkGetPipelineCacheData read;
        PFN_vkDestroyPipelineCache destroy;
    };
    static std::unique_ptr<PipelineCache> open(VkDevice device, const VkPhysicalDeviceProperties& properties,
                                               Driver driver = {vkCreatePipelineCache, vkGetPipelineCacheData,
                                                                vkDestroyPipelineCache});
    ~PipelineCache();
    PipelineCache(const PipelineCache&) = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;
    [[nodiscard]] VkPipelineCache use() noexcept;
    void save(const VkPhysicalDeviceProperties& properties) noexcept;

  private:
    PipelineCache(VkDevice device, Driver driver, std::filesystem::path directory,
                  const VkPhysicalDeviceProperties& properties);
    VkDevice device;
    Driver driver;
    VkPipelineCache handle{};
    std::filesystem::path directory;
    pipeline_storage::Digest key;
    std::optional<pipeline_storage::Digest> previous;
    std::atomic<bool> used{false};
};

} // namespace raysynapse::gpu::vk
