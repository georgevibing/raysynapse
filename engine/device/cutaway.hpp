#pragma once
// Soft holes in what hides a place from the camera, for gpu::Pipeline: the setting a host gives and its
// checks. Header-only and GPU-free. See docs/cutaways.md.
#include <array>
#include <cmath>
#include <cstddef>
#include <glm/glm.hpp>
#include <span>
#include <stdexcept>

namespace engine::gpu {

// A round hole in every draw with render::DrawStyle::cutaway that stands between the camera and `position`.
// It depends on places alone and on no time, so it slides over a roof as somebody walks below it.
struct Cutaway {
    glm::vec3 position{0}; // What has to stay in sight, in the world. The middle of a body suits.
    float radius = 0;      // Metres around it that stay in sight, up to 1000. Zero opens nothing.
    float softness = .5f;  // The share of the radius over which the edge fades, 0.01 to 1.
    float margin = .5f;    // Metres in front of `position` that stay whole, 0 to 1000.
    float strength = 1;    // How much of the surface goes in the middle, 0 to 1.
    bool operator==(const Cutaway&) const = default;
    [[nodiscard]] bool opens() const noexcept { return radius > 0 && strength > 0; }
};
constexpr std::size_t maxCutaways = 4;

namespace detail {

inline void validateCutaways(std::span<const Cutaway> cutaways) {
    for (const auto& c : cutaways)
        if (!std::isfinite(c.position.x) || !std::isfinite(c.position.y) || !std::isfinite(c.position.z) ||
            !(c.radius >= 0 && c.radius <= 1000) || !(c.softness >= .01f && c.softness <= 1) ||
            !(c.margin >= 0 && c.margin <= 1000) || !(c.strength >= 0 && c.strength <= 1))
            throw std::invalid_argument("Effects::cutaways needs a finite position, a radius and a margin from 0 to 1000 "
                                        "metres, a softness from 0.01 to 1 and a strength from 0 to 1");
}

// What the shaders read of one hole.
struct CutawayData {
    glm::vec4 place{0}; // Position and radius.
    glm::vec4 shape{0}; // Softness, margin, strength and the turn of the grain.
    bool operator==(const CutawayData&) const = default;
};
static_assert(sizeof(CutawayData) == 32);

// The holes that open, one after the other, so that the first without a radius ends the list. `turn` moves
// the grain of their edge, 0 to 1.
[[nodiscard]] inline std::array<CutawayData, maxCutaways> cutawayData(std::span<const Cutaway> cutaways, float turn = 0) {
    std::array<CutawayData, maxCutaways> data{};
    std::size_t count = 0;
    for (const auto& c : cutaways)
        if (c.opens() && count < data.size())
            data[count++] = {glm::vec4(c.position, c.radius), {c.softness, c.margin, c.strength, turn}};
    return data;
}

} // namespace detail
} // namespace engine::gpu
