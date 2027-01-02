#pragma once
// The material looks keys 1 to 3 choose. Each host shader is a file in shaders/, staged in
// CMakeLists.txt and listed in `shaders` in the same order as the Look values.
#include <raysynapse/render/material.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace looks {
enum Look { standard = -1, toon = 0, dissolve = 1, wobble = 2 };
inline const std::vector<std::string> shaders{"toon", "dissolve", "wobble"};

// Key 3 alternates between dissolve and wobble.
inline Look third(Look now) { return now == dissolve ? wobble : dissolve; }

// Set a material of a model drawn at `scale` metres per file unit to `look`, `seconds` after
// the look was chosen. wobble.slang works in the model's own units, so its numbers in metres
// are divided or multiplied by the scale.
inline void apply(raysynapse::render::Material& material, Look look, float seconds, float scale) {
    constexpr float reach = .03f, rings = 3, speed = 1.5f, core = .05f; // Metres, per metre, per second, metres.
    material.shader = look;
    if (look == toon)
        material.parameters = {4, .6f, 0, 0};
    else if (look == wobble)
        material.parameters = {reach / scale, rings * scale, speed, core / scale};
    else // Dissolve amount, oscillating between 0 (intact) and 1 (gone).
        material.parameters = {.5f - .5f * std::cos(seconds * 1.2f), 2.8f * scale, 4, 0};
    // How far wobble.slang can move a vertex, in the same units. Culling and shadows grow by it.
    material.displacement = look == wobble ? reach / scale : 0;
}
} // namespace looks
