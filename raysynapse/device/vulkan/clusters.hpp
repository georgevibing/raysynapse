// SPDX-License-Identifier: MIT
#pragma once

#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "../passes/depth-pyramid.hpp"
#include "../passes/clusters.hpp"
#include "../passes/scene-draws.hpp"
#include "../pipeline.hpp"

namespace raysynapse::gpu::vk {
// Quality::virtualGeometry on Vulkan: the descriptor sets and buffers for drawing collected clusters.
// ../passes/clusters.hpp selects the clusters of a frame.
class ClusterPass : public passes::selection::ClusterPass<EffectContext> {
    const Context& context;
    EffectContext& effects;
    passes::visibility::MemoryWait programs; // Pipelines also need device memory.
    SetLayout layout;
    Pool descriptors;
    struct Corners {
        VkDescriptorSet set{};
        std::array<EffectContext::Source, 3> reads{};
    };
    std::array<Corners, EffectContext::flights> corners;

  public:
    ClusterPass(const Context&, EffectContext&, const Quality&);
    clusters::Store store;
    // Creates the programs for the first view that needs them. Returns false if memory is exhausted. The views then retry
    // after the same delay as in reserve().
    [[nodiscard]] bool create();
    void edited(passes::visibility::DepthPyramid<EffectContext>&);
    // Sets the draw commands and the buffers that the draws read.
    void lend(DrawSources&);
};

} // namespace raysynapse::gpu::vk
