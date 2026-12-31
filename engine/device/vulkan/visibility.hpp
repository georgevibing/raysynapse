// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "../passes/depth-pyramid.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
struct DrawSources;
// One for each view, which clusters and hidden objects share.
struct DepthPyramid : passes::visibility::DepthPyramid<EffectContext> {};
// Bounded multi-flight visibility pass. Share the GPU-only scratch buffers
// across flights via queue barriers; keep host-mapped buffers,
// descriptor sets and per-view statistics isolated per flight slot.
class Visibility {
    struct State;
    std::unique_ptr<State> state;

  public:
    Visibility(Context&, const Config&);
    ~Visibility();
    // Without memory for the lists the plan is empty, so that every object draws.
    [[nodiscard]] bool prepare(hidden::Plan&, unsigned view, const glm::mat4& vp, VkExtent2D, bool reverse,
                               const pyramid::Seen&, const Buffer& pyramid, unsigned flight = 0);
    // The same when there is none for the depth pyramid.
    void refuse(hidden::Plan&) noexcept;
    [[nodiscard]] const char* waits() noexcept;
    void edited() noexcept;
    // The commands of the plan, the numbers that the graphics card writes for them, and Plan::list.
    void lend(DrawSources&) const;
    void encode(VkCommandBuffer); // With the pyramid of what the first round drew.
    void close(const hidden::Plan&);
    void submitted(uint64_t serial);
    [[nodiscard]] std::span<const unsigned> counts(unsigned view);
    [[nodiscard]] uint64_t bytes() const noexcept;
    [[nodiscard]] uint64_t extraBytes() const noexcept;
};
} // namespace engine::gpu::vk
