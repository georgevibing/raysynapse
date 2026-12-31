#pragma once

#include "../particle-interactions.hpp"
#include "context.hpp"
#include <memory>
#include <optional>

namespace engine::gpu::d3d12 {

namespace particle = engine::device::particles;

struct ParticleFlow {
    Resource buffer;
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

// Owns a sorted particle pool on one Context queue. Use on one thread. The
// Context must outlive the batch. Submit all consumers before the next run,
// load or teardown. Link engine::device, which has the functions.
//
// Every call copies what it gets, so the caller's memory is free when it
// returns. New rules and poses reach the graphics card with the next run.
class ParticleBatch {
  public:
    static constexpr auto entries = particle::entries;
    using Shaders = std::array<std::span<const std::byte>, entries.size()>;

    ParticleBatch(Context& device, const Shaders& shaders, unsigned capacity, float dt = 1.f / 60.f,
                  std::span<const std::byte> interactionShader = {},
                  unsigned maxTriangles = particle::InteractionPlan::smallTriangles, bool moving = false);
    ParticleBatch(const ParticleBatch&) = delete;
    ParticleBatch& operator=(const ParticleBatch&) = delete;
    ~ParticleBatch();

    [[nodiscard]] unsigned tick() const;
    [[nodiscard]] bool ready() const;
    [[nodiscard]] ID3D12Resource& pool() const;
    [[nodiscard]] ID3D12Resource& order() const;
    [[nodiscard]] ID3D12Resource& arguments() const;
    [[nodiscard]] unsigned roots() const;
    [[nodiscard]] ID3D12Resource* eventCounters() const;

    void setInteractions(std::span<const particle::Triangle> mesh = {},
                         std::span<const particle::Child> chain = {}, float friction = 0);
    // The pair is consumed on the next non-paused step. The final pose
    // remains installed until the next pair or setInteractions().
    void setMovingCollider(std::span<const particle::Triangle> before,
                           std::span<const particle::Triangle> after);
    void reset();
    // Replace tick 1 with validated records. Wait for this upload to complete.
    // A short span marks all remaining slots inactive.
    void load(std::span<const particle::Particle> records);
    // One queue submission. Buffers promote on first access and decay to COMMON
    // between ExecuteCommandLists calls. Keep all accesses on this direct queue.
    UINT64 run(const ParticleInput& input = {});

    // Caller sets the graphics pipeline and two vertex-stage root SRVs.
    void bind(List& list, UINT poolRoot, UINT orderRoot) const;
    void draw(List& list) const;

  private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace engine::gpu::d3d12
