#pragma once

#include <glm/glm.hpp>

namespace raysynapse::render {
struct Bounds {
    glm::vec3 center, half;
};

// Transform the enclosing box without enumerating corners. Absolute basis
// vectors keep the result conservative under rotation, shear and reflection.
[[nodiscard]] inline Bounds worldBounds(glm::vec3 minimum, glm::vec3 maximum, const glm::mat4& world) {
    const auto local = (maximum - minimum) * .5f;
    return {glm::vec3(world * glm::vec4((minimum + maximum) * .5f, 1)),
            glm::abs(glm::vec3(world[0])) * local.x + glm::abs(glm::vec3(world[1])) * local.y +
                glm::abs(glm::vec3(world[2])) * local.z};
}

// Conservative AABB culling for a [0,1] clip-space depth range.
class Frustum {
    glm::vec4 planes[6];

  public:
    explicit Frustum(const glm::mat4& viewProjection) {
        const auto m = glm::transpose(viewProjection);
        planes[0] = m[3] + m[0];
        planes[1] = m[3] - m[0];
        planes[2] = m[3] + m[1];
        planes[3] = m[3] - m[1];
        planes[4] = m[2];
        planes[5] = m[3] - m[2];
    }
    [[nodiscard]] bool intersects(const Bounds& box) const {
        for (auto plane : planes)
            if (glm::dot(plane, glm::vec4(box.center, 1)) + glm::dot(glm::abs(glm::vec3(plane)), box.half) <
                0)
                return false;
        return true;
    }
};
} // namespace raysynapse::render
