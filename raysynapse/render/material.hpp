#pragma once

#include "lobes.hpp"

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <stdexcept>
#include <string>

namespace raysynapse::render {
// How rain and melting snow change a material. See gpu::Effects::groundWater.
enum class Wetting : std::uint8_t {
    automatic, // By roughness: the rougher a surface without metal is, the more water it takes in and the darker it gets.
    sealed,    // Takes no water in at any roughness: matte paint, rough plastic, glazed tiles. A film and puddles form.
    porous,    // Takes water in at any roughness: cloth, earth, smooth sandstone, bare wood.
    foliage,   // Leaves and grass. Keeps most of its colour, and no film or puddle stays on it.
};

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
    // Used with gpu::Quality::weather. A glTF material states it in the custom property `raysynapseWetting`.
    Wetting wetting = Wetting::automatic;
    // Index into gpu::Quality::shaders, or -1 for the stock surface. Pipeline only. The
    // forward Device draws the stock surface. Parameters are the host shader's own data.
    int shader = -1;
    glm::vec4 parameters{0};           // Four host-defined floats passed to custom surface shaders.
    // Farthest a host shader's materialVertex moves any vertex of this material, in mesh units:
    // the space the function works in, before the draw's world transform. Culling and shadow
    // caster selection grow every draw's world bounds by it times the largest stretch of that
    // transform. 0 means it does not move. At most maxDisplacement. Moving further than
    // declared is the host's error. See docs/shaders.md.
    float displacement = 0;
    static constexpr float maxDisplacement = 1.e4f;
    // Transmission, volume, sheen, specular, ior and glTF anisotropy. Defaults draw the stock
    // surface. Drawn by the photometric Pipeline with Quality::lobes. See lobes.hpp.
    MaterialLobes lobes{};

    [[nodiscard]] glm::vec4 surfaceFactors() const {
        return {roughness, metallic, normal < 0 ? 0.f : normalScale, cutoff};
    }
    // Throws std::invalid_argument naming the material when displacement is negative, not
    // finite or above maxDisplacement.
    void checkDisplacement() const {
        if (!(displacement >= 0 && displacement <= maxDisplacement))
            throw std::invalid_argument("Material::displacement of " + name +
                                        " must be from 0 to 10000 mesh units");
    }
};
} // namespace raysynapse::render
