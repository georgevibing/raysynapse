#pragma once

#include "scene.hpp"
#include <algorithm>
#include <cmath>

namespace coal::sound {

inline constexpr vec3 bowl{0, .39f, 0}; // Where the flame and the embers sound from.

// Linear gains for the four mastered recordings, then listener-relative
// balance and the low-pass corner of the two sources attached to the bowl.
// The players place the bowl in the world themselves. The balance is for the film.
struct Gains {
    float fire, embers, wind, score, pan, cutoff;
};
static_assert(sizeof(Gains) == 6 * sizeof(float));

inline Gains mix(const Frame& frame) {
    const auto offset = bowl - vec3(frame.eye);
    const float distance = glm::length(offset);
    const float pan = std::clamp(glm::dot(offset, vec3(frame.right)) / std::max(.28f, distance), -.94f, .94f);
    const float front = glm::dot(offset, vec3(frame.forward)) / std::max(.28f, distance);
    const float proximity = 1.f / std::sqrt(1.f + distance * distance * .84f);
    const float air = glm::smoothstep(.04f, 1.94f, std::abs(frame.sim.control[2]));
    const float heat = std::clamp(frame.settings.z, 0.f, 1.f);
    const float ignition = glm::smoothstep(.03f, .68f, frame.sim.control[0]);
    const bool lit = frame.settings.y != 1.f && frame.settings.y != 4.f;
    // The flames recede before all heat is gone. Coals remain audible as they cool.
    const float flame = lit ? ignition * glm::smoothstep(.405f, .96f, heat) : 0.f;
    const float crackle = lit ? glm::smoothstep(0.f, .73f, heat) : 0.f;
    const float direct = proximity * (1.f - .26f * std::max(-front, 0.f));
    return {direct * (.83f + .18f * air) * flame,
            direct * proximity * (.52f + .2f * (1.f - flame)) * crackle,
            .095f + .36f * air,
            .42f + .12f * (1.f - proximity) - .07f * air,
            pan,
            2000.f + 16500.f * proximity * (.48f + .52f * std::max(0.f, front))};
}
} // namespace coal::sound
