// SPDX-License-Identifier: MIT
#pragma once
#include "../fog.hpp"

namespace raysynapse::gpu::passes::fog {

// Whether the view shows air. Measurement::illuminance and Finish::layers show surfaces only.
template <class Effects>
[[nodiscard]] bool lit(const Effects& effects) {
    return effects.measurement != decltype(effects.measurement)::illuminance &&
           effects.finish.debug != decltype(effects.finish)::layers;
}
// Whether the fog volume of the view is computed. Weather can add mist without fog settings.
[[nodiscard]] inline bool active(const Fog& medium, bool lit, bool misty = false) {
    return lit && (medium.enabled() || misty);
}

// The history belongs to a view. Scratch and allocation lifetimes remain with
// the recorder. On a cut an existing pair can store a fresh sample, but its
// old contents must not be reprojected.
struct History {
    const detail::FogMemory& memory;
    glm::uvec3 grid;
    std::uint64_t frames;
    unsigned write;
    bool paired, stored;
};

struct Inputs {
    glm::uvec2 size;
    unsigned tile, slices;
    float gain;
    bool cut;
    glm::vec3 ambient;
    std::uint32_t parts;
};

// Requirements of a view for its fog.
struct Wanted {
    const Fog& medium;
    const render::Perspective& camera;
    glm::uvec2 size;
    float gain;
    bool cut;
    glm::vec3 ambient;
    std::uint32_t parts;             // Parts stored after the froxels, AirTable::bits.
    detail::WeatherAirFrame weather; // Added to the fog if its last value is above zero.
};

struct Plan {
    glm::uvec3 grid;
    detail::FogBasis basis;
    std::uint64_t bytes, frames;
    unsigned cut, write, previous;
    bool release, reserve, keeping, history;
    detail::FogFrame constants;
};

inline Plan prepare(const Fog& fog, const render::Perspective& camera, History prior, Inputs in) {
    detail::validateFogGrid(in.tile, in.slices);
    if (!in.tile || !in.size.x || !in.size.y)
        throw std::invalid_argument("Empty fog view");
    if (prior.write > 1)
        throw std::invalid_argument("Invalid fog history index");
    Plan out;
    out.write = prior.write;
    out.previous = 1 - prior.write;
    out.grid = detail::fogGrid(in.size.x, in.size.y, in.tile, in.slices);
    if (out.grid.x > 65535 * 8 || out.grid.y > 65535 * 8)
        throw std::invalid_argument("Fog view exceeds dispatch limits");
    out.bytes = detail::fogVolumeBytes(out.grid);
    out.basis = detail::fogBasis(camera);
    out.cut = detail::fogCut(prior.memory, in.cut, in.size, out.basis, fog, in.gain);
    out.frames = out.cut ? 0 : prior.frames;
    const bool match = prior.paired && prior.grid == out.grid;
    out.release = prior.paired && !match;
    out.reserve = !match && !out.cut;
    out.keeping = match || out.reserve;
    out.history = match && !out.cut && prior.stored;
    out.constants = detail::fogFrame(fog, out.grid, in.tile, in.size, camera, out.history ? &prior.memory.basis : nullptr,
                                     in.ambient, out.history ? in.gain / prior.memory.gain : 1.f, out.frames, in.parts);
    return out;
}

struct State {
    detail::FogMemory memory;
    std::uint64_t frames = 0;
    unsigned parity = 0, cut = 0;
    bool stored = false;
};

// A reserved history pair may survive an abandoned frame. It has no new
// contents until the list reaches the queue, even on a view with no picture.
class Pending {
  public:
    Pending() = default;
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;

    void encoded(State& state, const Plan& plan, glm::uvec2 size, const Fog& medium, float gain) {
        target = &state;
        next.memory = {true, size, plan.basis, medium, gain};
        next.frames = plan.frames + 1;
        next.cut = plan.cut;
        next.stored = plan.keeping;
        next.parity = plan.keeping ? plan.previous : plan.write;
    }
    void disable(State& state) {
        target = &state;
        next = state;
        next.memory.valid = false;
    }
    void submitted() noexcept {
        if (target)
            *target = next;
        target = nullptr;
    }

  private:
    State* target = nullptr;
    State next;
};

// Injection and history touch every cell. Integration walks one column per
// invocation after all the neighbourhood reads have finished.
template <class Inject, class Temporal, class Integrate>
void encode(glm::uvec3 grid, bool keeping, Inject inject, Temporal temporal, Integrate integrate) {
    const glm::uvec3 groups{(grid.x + 7) / 8, (grid.y + 7) / 8, grid.z};
    inject(groups);
    if (keeping)
        temporal(groups);
    integrate(glm::uvec3(groups.x, groups.y, 1));
}
} // namespace raysynapse::gpu::passes::fog
