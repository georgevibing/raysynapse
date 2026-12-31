// SPDX-License-Identifier: MIT
#pragma once

#include "../particle-interactions.hpp"
#include "resources.hpp"

#include <filesystem>
#include <memory>
#include <optional>

namespace engine::gpu::vk {
namespace particle = engine::device::particles;

// A cell-centred float4 velocity field, X varying fastest. The batch holds
// the buffer until its submission finishes. Keep its contents unchanged on
// that queue until then. As with other Vulkan resources, Context outlives it.
struct ParticleFlow {
    std::shared_ptr<const Buffer> buffer;
    std::array<unsigned, 3> grid{};
    std::array<float, 3> origin{};
    float spacing = 0;
};

struct ParticleInput {
    unsigned steps = 1;
    std::optional<unsigned> active;
    unsigned seed = 0;
    float rate = 0;
    particle::PointSource source;
    particle::Motion motion;
    bool floorContact = false;
    std::optional<ParticleFlow> flow;
    std::array<float, 3> eye{}, forward{0, 0, 1};
    float nearDepth = 0, farDepth = 0;
    unsigned vertices = 6;
};

// Blocking diagnostics only. Order contains one (key, slot) pair per particle,
// including the inactive suffix. When present, one uint4 of counters per slot
// is followed in moving mode by a second band of bit-cast float4 hit reports.
struct ParticleSnapshot {
    std::vector<particle::Particle> pool;
    std::vector<std::array<std::uint32_t, 2>> order;
    VkDrawIndirectCommand arguments{};
    std::vector<std::array<std::uint32_t, 4>> events;
};

// Standalone GPU simulation on one vk::Context. Call outside an active command
// recording. Submit all consumers through that same context before the next
// batch operation. The context must outlive the batch and all its resources.
//
// Every call copies what it gets, so the caller's memory is free when it
// returns. New rules and poses reach the graphics card with the next run.
class ParticleBatch {
  public:
    // Stage the six stock kernels with engine_stage_particles(target).
    // Pass INTERACTIONS to that helper and true here for particleInteract.
    ParticleBatch(Context&, const std::filesystem::path& shaderDirectory, unsigned capacity,
                  float dt = 1.f / 60.f, bool interactions = false,
                  unsigned maxTriangles = particle::InteractionPlan::smallTriangles, bool moving = false);
    ~ParticleBatch();
    ParticleBatch(const ParticleBatch&) = delete;
    ParticleBatch& operator=(const ParticleBatch&) = delete;

    [[nodiscard]] unsigned tick() const noexcept;
    [[nodiscard]] unsigned roots() const noexcept;
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] VkBuffer pool() const noexcept;
    [[nodiscard]] VkBuffer order() const noexcept;
    [[nodiscard]] VkBuffer arguments() const noexcept;
    [[nodiscard]] VkBuffer eventCounters() const noexcept;

    void setInteractions(std::span<const particle::Triangle> mesh = {},
                         std::span<const particle::Child> chain = {}, float friction = 0);
    // The pair is consumed by the first non-paused step. Its final pose persists.
    void setMovingCollider(std::span<const particle::Triangle> before,
                           std::span<const particle::Triangle> after);
    void reset() noexcept;
    // Replace tick 1. Roots omitted from the span and all children become inactive.
    void load(std::span<const particle::Particle> records);
    // Submit up to eight fixed steps and sort once. Zero steps just changes the
    // camera. False means no work for an empty batch or a pause before tick 1.
    bool run(const ParticleInput& input = {});
    // Write two vertex-stage storage descriptors in the caller's idle set.
    // Bind that set and a material before draw() inside the host render pass.
    void bind(VkDescriptorSet, unsigned poolBinding, unsigned orderBinding) const;
    void draw(VkCommandBuffer) const;
    [[nodiscard]] ParticleSnapshot readback() const;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
