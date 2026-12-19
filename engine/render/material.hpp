#pragma once

#include <cmath>
#include <glm/glm.hpp>
#include <stdexcept>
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
    // Index into gpu::Quality::shaders, or -1 for the stock surface. Pipeline only. The
    // forward Device draws the stock surface. Parameters are the host shader's own data.
    int shader = -1;
    glm::vec4 parameters{0};
    // Farthest a host shader's materialVertex moves any vertex of this material, in metres.
    // Culling and shadow caster selection grow every draw's bounds by it. 0 means it does not
    // move. Moving further than declared is the host's error. See docs/shaders.md.
    float displacement = 0;

    [[nodiscard]] glm::vec4 surfaceFactors() const {
        return {roughness, metallic, normal < 0 ? 0.f : normalScale, cutoff};
    }
    // Throws std::invalid_argument naming the material when displacement is negative or not finite.
    void checkDisplacement() const {
        if (!(displacement >= 0 && std::isfinite(displacement)))
            throw std::invalid_argument("Material::displacement of " + name +
                                        " must be a finite number of metres, 0 or more");
    }
};
} // namespace engine::render
