// SPDX-License-Identifier: MIT
#pragma once
#include "../passes/effect-plan.hpp"
#include "../passes/effect-set.hpp"
#include <algorithm>
#include "clusters.hpp"
#include "geometry.hpp"

namespace engine::gpu::vk {
struct SceneEffects : passes::SceneEffects<EffectContext, std::unique_ptr<ClusterPass>> {};

// The vertices of the scene for a pose, all or those from the first skinned one on. `direct`: programs write them, and otherwise a
// copy does. Frames that are on their way can still draw the last pose, copy it or build trees from it. A frame that builds trees
// need not have posed itself, so no wait for the last pose covers it.
[[nodiscard]] inline EffectContext::Lent lentVertices(const Context& context, const Geometry& geometry, bool direct = false) {
    constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, copies = VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr auto rays = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    const auto& all = geometry.vertices;
    return {.source = {.buffer = all.buffer, .bytes = all.size, .serial = all.serial},
            .readers = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | compute | copies | (context.rayQueries ? rays : 0u),
            .writer = VkPipelineStageFlags(direct ? compute : copies)};
}
[[nodiscard]] inline EffectContext::Lent lentTail(const Context& context, const Geometry& geometry, bool direct) {
    auto lent = lentVertices(context, geometry, direct);
    lent.source.offset = geometry.skin.offset(), lent.source.bytes = geometry.skin.bindPose().size() * sizeof(render::Vertex);
    return lent;
}

// What a device of Vulkan lets a program use.
[[nodiscard]] inline passes::effects::Limits largest(const Context& context) {
    const auto& most = context.properties.limits;
    return {.buffers = std::min(most.maxPerStageDescriptorStorageBuffers, most.maxDescriptorSetStorageBuffers),
            .tables = most.maxBoundDescriptorSets,
            .constants = most.maxUniformBufferRange,
            .binding = most.maxStorageBufferRange,
            .groups = most.maxComputeWorkGroupCount[0],
            .invocations = std::min(most.maxComputeWorkGroupInvocations, most.maxComputeWorkGroupSize[0]),
            .streams = most.maxVertexInputBindings,
            .attributes = most.maxVertexInputAttributes};
}

// The effects live in the memory of the device. As the first base it comes before them and goes after them.
struct Card {
    Context context;
    EffectContext effects; // For what is written once for every graphics API.
    Card(const Config& config, bool rays) : context(config, rays), effects(context, config.shaderDirectory) {}
};
} // namespace engine::gpu::vk
