#pragma once

#include "debug-draw.hpp"
#include "lights.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace engine::render {
// Each lamp in its own colour: where it is, how far it reaches and the cone of a spot. Every other value of the
// style is used as it is.
inline void drawLights(DebugDraw& draws, std::span<const lights::Light> all, DebugStyle style = {}) {
    for (const auto& light : all) {
        const float strongest = std::max({light.intensity.r, light.intensity.g, light.intensity.b});
        style.color = strongest > 0 ? glm::vec4(glm::max(light.intensity, glm::vec3(0)) / strongest, style.color.a) : glm::vec4(.4f, .4f, .4f, style.color.a);
        draws.cross(light.position, std::max(.1f, 2 * light.radius), style);
        if (!(light.outer > 0)) {
            draws.sphere(light.position, light.range, style);
            continue;
        }
        // The cone ends in the ball of the range. A very wide one is cut off, because a flat cone has no end.
        const float outer = std::min(light.outer, 1.5f), inner = std::min(light.inner, outer);
        const auto along = light.range * std::cos(outer) * light.direction;
        draws.cone(light.position, light.position + along, light.range * std::sin(outer), style);
        if (inner > 0)
            draws.circle(light.position + along, light.direction, light.range * std::cos(outer) * std::tan(inner), style);
    }
}
} // namespace engine::render
