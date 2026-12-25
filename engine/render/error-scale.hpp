#pragma once
// How large an error of a mesh looks on screen. LodView and stage::Stage pick simpler meshes with it.

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>

namespace engine::render {
class ErrorScale {
    double scale = 0, depthSpread = 0;
    glm::dvec4 depthRow{0};

  public:
    ErrorScale() = default;
    ErrorScale(const glm::mat4& viewProjection, glm::vec2 viewport) {
        const glm::dmat4 m(viewProjection);
        const auto row = [&](int i) { return glm::dvec3(m[0][i], m[1][i], m[2][i]); };
        scale = (std::max)(glm::length(row(0)) * viewport.x, glm::length(row(1)) * viewport.y) * .5;
        depthRow = glm::dvec4(row(3), m[3][3]);
        depthSpread = glm::length(row(3));
    }
    // The largest stretch of `world`. Gershgorin bound, exact for rotation and axis scale, conservative
    // when a parent introduces shear.
    [[nodiscard]] static double stretch(const glm::mat4& world) {
        const glm::dmat3 axes{glm::dmat4(world)};
        const auto gram = glm::transpose(axes) * axes;
        double most = 0;
        for (int c = 0; c < 3; ++c)
            most = (std::max)(most, std::abs(gram[c].x) + std::abs(gram[c].y) + std::abs(gram[c].z));
        return std::sqrt(most);
    }
    // Pixels a unit covers at most, anywhere in this sphere. Infinite where it crosses the eye plane.
    [[nodiscard]] double pixels(glm::dvec3 center, double radius) const {
        const double w = glm::dot(depthRow, glm::dvec4(center, 1)), spread = depthSpread * radius;
        // Use the nearest clip depth of the sphere.
        const double depth = w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0;
        return depth > 0 ? scale / depth : std::numeric_limits<double>::infinity();
    }
    // Pixels that a local unit covers at most where a box placed by `world` comes nearest to `eye`. A sphere around a
    // wall reaches far out of it, and this does not.
    [[nodiscard]] double pixels(const glm::mat4& world, glm::vec3 minimum, glm::vec3 maximum, glm::vec3 eye) const {
        const glm::vec3 half = .5f * (maximum - minimum);
        const glm::vec3 center(world * glm::vec4(minimum + half, 1));
        glm::vec3 nearest = center;
        float most = 0;
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 axis(world[k]);
            const float square = glm::dot(axis, axis);
            most = (std::max)(most, square);
            if (square > 0)
                nearest += glm::clamp(glm::dot(eye - center, axis) / square, -half[k], half[k]) * axis;
        }
        // Clip depth is less than the distance towards the edge of the picture.
        const double w = glm::dot(depthRow, glm::dvec4(nearest, 1));
        const double depth = (std::max)(w, .6 * depthSpread * glm::distance(eye, nearest));
        return depth > 0 ? std::sqrt(double(most)) * scale / depth : std::numeric_limits<double>::infinity();
    }
    // The same for a local unit and a local sphere placed by `world`.
    [[nodiscard]] double pixels(const glm::mat4& world, glm::vec3 center, float radius) const {
        const double most = stretch(world);
        return most * pixels(glm::dvec3(glm::dmat4(world) * glm::dvec4(glm::dvec3(center), 1)), radius * most);
    }
};
} // namespace engine::render
