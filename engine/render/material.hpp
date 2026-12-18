#pragma once

#include <glm/glm.hpp>
#include <string>

namespace engine::render {
// Texture indices refer to the owning scene. A negative index means no map.
struct Material {
    std::string name;
    glm::vec4 base{1};
    glm::vec3 emissive{0};
    float roughness = 1, metallic = 0, normalScale = 1, cutoff = 0;
    int albedo = -1, normal = -1, orm = -1;
    bool blend = false, doubleSided = false, wireframe = false;
    float coat = -1, reflection = 1;
    bool unlit = false; // Display base colour plus emission through the same exposure and finish.

    [[nodiscard]] glm::vec4 surfaceFactors() const {
        return {roughness, metallic, normal < 0 ? 0.f : normalScale, cutoff};
    }
};
} // namespace engine::render
