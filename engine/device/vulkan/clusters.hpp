// SPDX-License-Identifier: MIT
#pragma once

#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "lobes.hpp"
#include "material.hpp"
#include "../passes/scene-draws.hpp"
#include "../passes/visibility.hpp"
#include "../pipeline.hpp"

namespace engine::gpu::vk {
// One set of lists serves all the turns in a submission. Each view retains
// its own pose and counters between submissions.
class ClusterPass {
    struct State;
    std::unique_ptr<State> state;
    Context& context;
    EffectContext& effects;
    std::filesystem::path directory;
    passes::visibility::MemoryWait memory; // For what a view cannot do without.
    friend class ClusterDraw;

  public:
    static const char* obstacle(const Context&, const Quality&, const render::Scene&,
                                const std::filesystem::path&);
    ClusterPass(Context&, EffectContext&, const Config&, const Quality&);
    ~ClusterPass();
    clusters::Store store;
    const char* reserve(glm::uvec2 pixels, uint64_t triangles, size_t objects, bool& widened);
    // There is no memory for the depth pyramid. The reason, for the view.
    const char* refuse() noexcept;
    void edited() noexcept;
    unsigned holds(size_t objects, unsigned share);
    [[nodiscard]] const clusters::Room& room() const;
    [[nodiscard]] uint64_t bytes() const;
    [[nodiscard]] const clusters::Counts& counts(unsigned slot);
    [[nodiscard]] std::span<const clusters::Counts> finished() const;

    // Choose the pages of a frame that draws nothing from clusters. Then record() brings them in, as it does after prepare().
    void feed();
    void record(VkCommandBuffer);
    // Without memory the pages that come stay with the store.
    [[nodiscard]] bool rests() const noexcept { return memory.rests(); }
    void prepare(unsigned view, const clusters::Lists&, const Geometry&, const glm::mat4& vp, uint64_t plain,
                 unsigned samples, bool reversed, const pyramid::Seen&, const Buffer& pyramid);
    void shadow(VkCommandBuffer, size_t change);
    void camera(VkCommandBuffer);
    // The commands for the collected triangles, and the buffers that the draws read.
    [[nodiscard]] uint64_t argumentBytes() const;
    void lend(DrawSources&) const;
    [[nodiscard]] bool again() const;
    void recover(VkCommandBuffer); // With the pyramid of what the first round drew.
    void submitted();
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
    [[nodiscard]] rhi::Surface<SceneRecorder<>> surface(ClusterPass&, const Geometry&, std::span<const VkDescriptorSet> materials,
                                                        unsigned material, const Selection&);
};
} // namespace engine::gpu::vk
