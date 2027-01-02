#pragma once
// Projects geometric errors to pixels. Used by LodView and stage::Stage to select levels of detail.

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>

namespace raysynapse::render {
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
    // Upper bound of the largest scale of `world` (Gershgorin). Exact for rotation with axis scales, conservative with
    // shear.
    [[nodiscard]] static double stretch(const glm::mat4& world) {
        const glm::dmat3 axes{glm::dmat4(world)};
        const auto gram = glm::transpose(axes) * axes;
        double most = 0;
        for (int c = 0; c < 3; ++c)
            most = (std::max)(most, std::abs(gram[c].x) + std::abs(gram[c].y) + std::abs(gram[c].z));
        return std::sqrt(most);
    }
    // Pixels per unit at clip depth one, the clip depth of a point, and the largest change of clip depth per unit.
    [[nodiscard]] double unit() const { return scale; }
    [[nodiscard]] double depth(glm::dvec3 point) const { return glm::dot(depthRow, glm::dvec4(point, 1)); }
    [[nodiscard]] double spread() const { return depthSpread; }
    // Maximum pixels per unit inside the sphere. Infinite if it intersects the eye plane.
    [[nodiscard]] double pixels(glm::dvec3 center, double radius) const {
        const double w = glm::dot(depthRow, glm::dvec4(center, 1)), spread = depthSpread * radius;
        // Use the nearest clip depth of the sphere.
        const double depth = w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0;
        return depth > 0 ? scale / depth : std::numeric_limits<double>::infinity();
    }
    // Maximum pixels per local unit at the point of the transformed box closest to `eye`. Tighter than a bounding
    // sphere for elongated boxes.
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
        // Toward the edge of the view the clip depth is smaller than the distance.
        const double w = glm::dot(depthRow, glm::dvec4(nearest, 1));
        const double depth = (std::max)(w, .6 * depthSpread * glm::distance(eye, nearest));
        return depth > 0 ? std::sqrt(double(most)) * scale / depth : std::numeric_limits<double>::infinity();
    }
    // The same for a local unit and a local sphere transformed by `world`.
    [[nodiscard]] double pixels(const glm::mat4& world, glm::vec3 center, float radius) const {
        const double most = stretch(world);
        return most * pixels(glm::dvec3(glm::dmat4(world) * glm::dvec4(glm::dvec3(center), 1)), radius * most);
    }
};
} // namespace raysynapse::render
