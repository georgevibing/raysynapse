// SPDX-License-Identifier: MIT
#pragma once
#include "../passes/effect-plan.hpp"
#include "../passes/effect-set.hpp"
#include <algorithm>
#include "clusters.hpp"
#include "geometry.hpp"

namespace raysynapse::gpu::vk {
struct SceneEffects : passes::SceneEffects<EffectContext, std::unique_ptr<ClusterPass>> {};

// The scene vertices as the target of a pose: all of them, or those from the first skinned vertex. `direct`: written by
// compute shaders, otherwise by copies. Frames in flight can still draw the previous pose, copy it or build acceleration
// structures from it. The barrier includes those stages, because a frame that builds acceleration structures need not
// have posed the vertices itself.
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

// Device limits for shaders.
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

// Owns the device context. As the first base it is constructed before the effects and destroyed after them.
struct Card {
    Context context;
    EffectContext effects; // For the effects that all graphics APIs share.
    Card(const Config& config, bool rays) : context(config, rays), effects(context, config.shaderDirectory) {}
};
} // namespace raysynapse::gpu::vk
