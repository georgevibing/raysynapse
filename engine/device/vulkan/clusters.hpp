// SPDX-License-Identifier: MIT
#pragma once

#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "../passes/depth-pyramid.hpp"
#include "../passes/clusters.hpp"
#include "../passes/scene-draws.hpp"
#include "../pipeline.hpp"

namespace engine::gpu::vk {
// Quality::virtualGeometry on Vulkan. What picks the clusters of a frame: ../passes/clusters.hpp.
class ClusterPass : public passes::selection::ClusterPass<EffectContext> {
    const Context& context;
    EffectContext& effects;
    passes::visibility::MemoryWait programs; // They take memory of the card as well.
    SetLayout layout;
    Pool descriptors;
    struct Corners {
        VkDescriptorSet set{};
        std::array<EffectContext::Source, 3> reads{};
    };
    std::array<Corners, EffectContext::flights> corners;

  public:
    static const char* obstacle(const Context&, const Quality&, const render::Scene&,
                                const std::filesystem::path&);
    ClusterPass(const Context&, EffectContext&, const Quality&);
    clusters::Store store;
    // Makes the programs for the first view that needs them. False without memory for that. The views rest as in reserve().
    [[nodiscard]] bool create();
    void edited(passes::visibility::DepthPyramid<EffectContext>&);
    // The commands for the collected triangles, and the buffers that the draws read.
    void lend(DrawSources&);
};

} // namespace engine::gpu::vk
