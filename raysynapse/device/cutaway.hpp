#pragma once
// Cutaways for gpu::Pipeline: soft holes in surfaces that hide a position from the camera. The caller's
// setting and its validation. Header-only and GPU-free. See docs/cutaways.md.
#include <array>
#include <cmath>
#include <cstddef>
#include <glm/glm.hpp>
#include <span>
#include <stdexcept>

namespace raysynapse::gpu {

// A round hole in every draw with render::DrawStyle::cutaway that lies between the camera and `position`.
// It depends only on the camera and `position`, not on time.
struct Cutaway {
    glm::vec3 position{0}; // World-space position that stays visible, typically the centre of a character.
    float radius = 0;      // Visible radius in metres, 0 to 1000. Zero disables the cutaway.
    float softness = .5f;  // Edge fade width as a fraction of the radius, 0.01 to 1.
    float margin = .5f;    // Distance in front of `position` that is not cut, in metres, 0 to 1000.
    float strength = 1;    // Fraction of the surface removed at the centre, 0 to 1.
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

// Shader data of one cutaway.
struct CutawayData {
    glm::vec4 place{0}; // Position and radius.
    glm::vec4 shape{0}; // Softness, margin, strength and dither phase.
    bool operator==(const CutawayData&) const = default;
};
static_assert(sizeof(CutawayData) == 32);

// Packs the enabled cutaways without gaps. The shader stops at the first entry with a zero radius. `turn`
// is the dither phase of the edges, 0 to 1.
[[nodiscard]] inline std::array<CutawayData, maxCutaways> cutawayData(std::span<const Cutaway> cutaways, float turn = 0) {
    std::array<CutawayData, maxCutaways> data{};
    std::size_t count = 0;
    for (const auto& c : cutaways)
        if (c.opens() && count < data.size())
            data[count++] = {glm::vec4(c.position, c.radius), {c.softness, c.margin, c.strength, turn}};
    return data;
}

} // namespace detail
} // namespace raysynapse::gpu
