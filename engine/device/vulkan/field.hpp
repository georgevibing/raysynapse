// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/host-resolve.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
// The program that a host put in the place of the stock resolve, and the field that it shows.
struct HostProgram {
    using Field = passes::field::Simulation<EffectContext>;
    HostProgram(const VkPhysicalDeviceLimits& limits, EffectContext& effects, const Quality& quality)
        : field(simulation(limits, effects, quality.field)),
          resolve(effects, quality.resolve, quality.sceneSamples,
                  {(std::min)(limits.maxPerStageDescriptorSampledImages, limits.maxDescriptorSetSampledImages),
                   (std::min)(limits.maxPerStageDescriptorSamplers, limits.maxDescriptorSetSamplers)}) {}

    std::unique_ptr<Field> field;
    passes::resolve::HostResolve<EffectContext> resolve;

  private:
    // Its steps have up to three buffers and any number of records.
    [[nodiscard]] static std::unique_ptr<Field> simulation(const VkPhysicalDeviceLimits& limits, EffectContext& effects, FieldProgram program) {
        if (!program.enabled())
            return {};
        if ((std::max)(program.inputs, program.states) > limits.maxStorageBufferRange / sizeof(glm::vec4) ||
            limits.maxPerStageDescriptorStorageBuffers < (program.graph ? 2u : 3u) ||
            limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupSize[0] < 64 ||
            (FieldProgram::maxRecords + 63) / 64 > limits.maxComputeWorkGroupCount[0])
            throw std::invalid_argument("Field exceeds Vulkan compute or buffer limits");
        return std::make_unique<Field>(effects, program);
    }
};
} // namespace engine::gpu::vk
