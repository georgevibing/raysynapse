// SPDX-License-Identifier: MIT
#pragma once
#include "../passes/effect-set.hpp"
#include "clusters.hpp"

namespace engine::gpu::vk {
struct SceneEffects : passes::SceneEffects<EffectContext, std::unique_ptr<ClusterPass>> {};

// The vertices of the scene from the tail on, for its skins. Barriers of the frame come before and after the whole pose.
[[nodiscard]] inline EffectContext::Lent tail(const EffectContext& effects, const Buffer& vertices, VkDeviceSize offset, std::size_t count) {
    auto source = effects.source(vertices);
    source.offset = offset, source.bytes = count * sizeof(render::Vertex);
    return {source};
}

// The effects live in the memory of the device. As the first base it comes before them and goes after them.
struct Card {
    Context context;
    EffectContext effects; // For what is written once for every graphics API.
    Card(const Config& config, bool rays) : context(config, rays), effects(context, config.shaderDirectory) {}
};
} // namespace engine::gpu::vk
