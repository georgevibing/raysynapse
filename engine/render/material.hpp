#pragma once

#include <glm/glm.hpp>
#include <string>

namespace engine::render {
// Texture indices refer to the owning scene. A negative index means no map.
struct Material {
    std::string name;                  // Material identifier used by Stage::material() and retexture().
    glm::vec4 base{1};                 // Linear RGBA base colour factor, each channel in [0, 1].
    glm::vec3 emissive{0};             // Linear RGB emissive radiance in [0, 65504].
    float roughness = 1;               // Perceptual roughness in [0, 1].
    float metallic = 0;                // Metallic factor in [0, 1].
    float normalScale = 1;             // Tangent-space normal map strength in [0, 8].
    float cutoff = 0;                  // Alpha-test threshold in [0, 1]. Zero disables cutout.
    int albedo = -1, normal = -1, orm = -1; // Scene texture indices; -1 means no map.
    bool blend = false;                // Alpha-blended transparent surface (casts no shadow).
    bool doubleSided = false;          // Disable back-face culling.
    bool wireframe = false;            // Forward Device only; Pipeline rejects wireframe.
    float coat = -1;                   // Clear-coat intensity in [0, 1], or -1 for off.
    float reflection = 1;              // Environment reflection scale in [0, 1].
    bool unlit = false; // Display base colour plus emission through the same exposure and finish.
    // Index into gpu::Quality::shaders, or -1 for the stock surface. Pipeline only. The
    // forward Device draws the stock surface. Parameters are the host shader's own data.
    int shader = -1;
    glm::vec4 parameters{0};           // Four host-defined floats passed to custom surface shaders.

    [[nodiscard]] glm::vec4 surfaceFactors() const {
        return {roughness, metallic, normal < 0 ? 0.f : normalScale, cutoff};
    }
};
} // namespace engine::render
