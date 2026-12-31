// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/field-simulation.hpp"
#include "../passes/host-resolve.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
// What Vulkan can bind for the field and the resolve of a game. The steps of a field have up to three buffers and any number of records.
[[nodiscard]] inline std::unique_ptr<passes::field::Simulation<EffectContext>> simulation(const VkPhysicalDeviceLimits& limits, EffectContext& effects,
                                                                                          const FieldProgram& program) {
    if (!program.enabled())
        return {};
    if ((std::max)(program.inputs, program.states) > limits.maxStorageBufferRange / sizeof(glm::vec4) ||
        limits.maxPerStageDescriptorStorageBuffers < (program.graph ? 2u : 3u) ||
        limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupSize[0] < 64 ||
        (FieldProgram::maxRecords + 63) / 64 > limits.maxComputeWorkGroupCount[0])
        throw std::invalid_argument("Field exceeds Vulkan compute or buffer limits");
    return std::make_unique<passes::field::Simulation<EffectContext>>(effects, program);
}
[[nodiscard]] inline std::unique_ptr<passes::resolve::HostResolve<EffectContext>> hostResolve(const VkPhysicalDeviceLimits& limits, EffectContext& effects,
                                                                                              const Quality& quality) {
    return std::make_unique<passes::resolve::HostResolve<EffectContext>>(
        effects, quality.resolve, quality.sceneSamples,
        passes::resolve::Room{(std::min)(limits.maxPerStageDescriptorSampledImages, limits.maxDescriptorSetSampledImages),
                              (std::min)(limits.maxPerStageDescriptorSamplers, limits.maxDescriptorSetSamplers)});
}
} // namespace engine::gpu::vk
