// SPDX-License-Identifier: MIT
#pragma once

#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "lobes.hpp"
#include "material.hpp"
#include "../passes/depth-pyramid.hpp"
#include "../passes/clusters.hpp"
#include "../passes/scene-draws.hpp"
#include "../pipeline.hpp"

namespace engine::gpu::vk {
// Quality::virtualGeometry on Vulkan. What picks the clusters of a frame: ../passes/clusters.hpp.
class ClusterPass : public passes::selection::ClusterPass<EffectContext> {
    friend class ClusterDraw;
    const Context& context;
    EffectContext& effects;
    std::filesystem::path directory;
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
    ClusterPass(const Context&, EffectContext&, const Config&, const Quality&);
    clusters::Store store;
    // Makes the programs for the first view that needs them. False without memory for that. The views rest as in reserve().
    [[nodiscard]] bool create();
    void edited(passes::visibility::DepthPyramid<EffectContext>&);
    // The commands for the collected triangles, and the buffers that the draws read.
    void lend(DrawSources&);
};

// The ordinary material still supplies set 1. Set 3 reads the collected
// clusters. Create a vertex pipeline only when the material actually draws.
class ClusterDraw {
    struct State;
    std::unique_ptr<State> state;

  public:
    ClusterDraw();
    ~ClusterDraw();
    void configure(Graphics, VkDescriptorSetLayout frame, const Quality&, std::string stock, std::string host,
                   bool page = false);
    struct Selection {
        const MaterialPass& programs;
        bool lobes, layer = false;
        const CopySets* copy = nullptr;
        std::span<const uint8_t> seeing{};
        bool upscale = false;
    };
    // For the draws that stand for others.
    void surface(rhi::Surface<SceneRecorder<>>&, ClusterPass&, const Geometry&, std::span<const VkDescriptorSet> materials,
                 unsigned material, const Selection&);
};
} // namespace engine::gpu::vk
