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
    // Pixels a local unit covers at most, anywhere in a bounding sphere placed by `world`. Infinite
    // where the sphere crosses the eye plane.
    [[nodiscard]] double pixels(const glm::mat4& world, glm::vec3 center, float radius) const {
        const glm::dmat4 placed(world);
        // Gershgorin bound on the largest stretch. Exact for rotation and
        // axis scale, conservative when a parent introduces shear.
        const glm::dmat3 axes(placed);
        const auto gram = glm::transpose(axes) * axes;
        double stretch = 0;
        for (int c = 0; c < 3; ++c)
            stretch = (std::max)(stretch, std::abs(gram[c].x) + std::abs(gram[c].y) + std::abs(gram[c].z));
        stretch = std::sqrt(stretch);
        const double w = glm::dot(depthRow, placed * glm::dvec4(glm::dvec3(center), 1)),
                     spread = depthSpread * radius * stretch;
        // Use the nearest clip depth of the sphere.
        const double depth = w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0;
        return depth > 0 ? stretch * scale / depth : std::numeric_limits<double>::infinity();
    }
};
} // namespace engine::render
