#pragma once

#include "lobes.hpp"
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
    // Index into gpu::Quality::shaders, or -1 for the stock surface. Pipeline only. The
    // forward Device draws the stock surface. Parameters are the host shader's own data.
    int shader = -1;
    glm::vec4 parameters{0};
    // Transmission, volume, sheen, specular, ior and glTF anisotropy. Defaults draw the stock
    // surface. Drawn by the photometric Pipeline with Quality::lobes. See lobes.hpp.
    MaterialLobes lobes{};

    [[nodiscard]] glm::vec4 surfaceFactors() const {
        return {roughness, metallic, normal < 0 ? 0.f : normalScale, cutoff};
    }
};
} // namespace engine::render
