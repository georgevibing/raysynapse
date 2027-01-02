#pragma once

#include <glm/glm.hpp>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace raysynapse::render {
// Unit vectors in world space. Local +Z faces the viewer, +Y follows the
// projected up vector. No camera, scene or buffer ownership is retained.
struct Billboard {
    glm::vec3 right, up, normal;

    struct Footprint {
        glm::vec2 extent;
        float coverage;
    };

    // Broaden a view-parallel sprite to the sampling footprint. Use
    // consistent units for both radii. Scaling opacity by the area ratio
    // preserves the integral of a fixed profile in the sprite's UVs.
    [[nodiscard]] static Footprint footprint(glm::vec2 halfExtent, float minRadius) {
        if (!(halfExtent.x > 0 && halfExtent.y > 0 && minRadius >= 0) || !std::isfinite(halfExtent.x) ||
            !std::isfinite(halfExtent.y) || !std::isfinite(minRadius))
            throw std::invalid_argument("Invalid billboard footprint");
        const auto size = glm::max(halfExtent, glm::vec2(minRadius));
        const auto ratio = halfExtent / size;
        return {size, ratio.x * ratio.y};
    }

    [[nodiscard]] glm::mat4 transform(glm::vec3 center, glm::vec2 halfExtent) const {
        return {{right * halfExtent.x, 0}, {up * halfExtent.y, 0}, {normal, 0}, {center, 1}};
    }

    // Spherical sprites can use a fallback axis when viewed along their pole.
    // Axis-locked streaks cannot, since that would change their endpoints.
    [[nodiscard]] static Billboard facing(glm::vec3 towardEye, glm::vec3 preferredUp = {0, 1, 0}) {
        const auto n = direction(towardEye);
        auto u = direction(preferredUp);
        if (glm::abs(glm::dot(n, u)) > .99999f)
            u = glm::abs(n.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        const auto r = glm::normalize(glm::cross(u, n));
        return {r, glm::cross(n, r), n};
    }

    [[nodiscard]] static std::optional<Billboard> axial(glm::vec3 axis, glm::vec3 towardEye) {
        const auto c = glm::cross(axis, towardEye);
        const float q = glm::dot(c, c);
        if (!(q > 1e-16f) || !std::isfinite(q))
            return std::nullopt;
        const auto r = c * glm::inversesqrt(q);
        const auto u = direction(axis);
        return Billboard{r, u, glm::cross(r, u)};
    }

  private:
    static glm::vec3 direction(glm::vec3 v) {
        const auto length2 = glm::dot(v, v);
        if (!(length2 > 1e-20f) || !std::isfinite(length2))
            throw std::invalid_argument("Invalid billboard direction");
        return v * glm::inversesqrt(length2);
    }
};
} // namespace raysynapse::render
