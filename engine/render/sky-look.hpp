#pragma once
// The taste of render::OpenSky. The defaults give the sky as it is in nature. Everything here changes the light itself
// before it is gathered, so the picture, the light on the scene, reflections, fog and distance always agree. See
// docs/open-sky.md.
#include <glm/glm.hpp>
#include <stdexcept>

namespace engine::render {
struct SkyLook {
    float saturation = 1;        // Strength of all colours of the sky and its light. 0 is grey. [0, 3].
    float dusk = 1;              // The same around sunset and in dusk alone. [0, 3].
    float horizonGlow = 1;       // Brightness of the air along the horizon, by day, in dusk and at night. [0, 10].

    // The night begins as the last colours of dusk go, with the sun 6 to 13 degrees below the horizon. The discs of moon
    // and stars keep their colour.
    glm::vec3 nightColor{1};     // Scales the light of the night: that of the moon on the scene, of the sky, clouds and milky way. [0, 8] each.
    float nightVision = 0;       // 0 is how a camera sees that light. 1 is how eyes do: colours are lost and turn deep blue. [0, 1].
    float nightLight = 1;        // Of the air itself, which glows faintly without a moon. For the moon see OpenSky::moonlight. [0, 1e6].
    float galaxy = 1;            // Of the milky way beside the stars. OpenSky::stars scales both. [0, 10000].
    float twinkle = 1;           // How much stars flicker. 0 holds them still, as in space. [0, 2].

    glm::vec3 airTint{1};        // Scales the light of the air in front of surfaces and clouds. Fades where they meet the sky. [0, 8] each.
    float airReach = 1;          // How much farther one sees surfaces through the same air. 2 is twice as far. [.05, 20].

    glm::vec3 cloudColor{1};     // Scales the light of sun and moon in all clouds, and with it rings and dogs in ice. [0, 8] each.
    glm::vec3 cloudShade{1};     // Scales the light of sky and land in them, which colours their dark side. [0, 8] each.
    float cloudContrast = 1;     // How much darker the shaded side is than the lit one. 0 is flat. Ice has no sides. [0, 4].
    float silver = 1;            // Brightness of the rims of low clouds near the sun or the moon. For high ones see halo. [0, 10].
    float halo = 1;              // Brightness of rings and dogs in ice, and of coloured rings in droplets. [0, 10].
    float rainbow = 1;           // Of rainbows. [0, 10].
    bool operator==(const SkyLook&) const = default;
};

inline void validateSkyLook(const SkyLook& l) {
    const auto check = [](float v, float low, float high, const char* text) {
        if (!(v >= low && v <= high)) // NaN compares false and is refused.
            throw std::invalid_argument(text);
    };
    const auto color = [&](glm::vec3 v, const char* text) { check(v.x, 0, 8, text), check(v.y, 0, 8, text), check(v.z, 0, 8, text); };
    check(l.saturation, 0, 3, "SkyLook::saturation must be in [0, 3]");
    check(l.dusk, 0, 3, "SkyLook::dusk must be in [0, 3]");
    check(l.horizonGlow, 0, 10, "SkyLook::horizonGlow must be in [0, 10]");
    color(l.nightColor, "SkyLook::nightColor must be in [0, 8] in each channel");
    check(l.nightVision, 0, 1, "SkyLook::nightVision must be in [0, 1]");
    check(l.nightLight, 0, 1e6f, "SkyLook::nightLight must be in [0, 1e6]");
    check(l.galaxy, 0, 10000, "SkyLook::galaxy must be in [0, 10000]");
    check(l.twinkle, 0, 2, "SkyLook::twinkle must be in [0, 2]");
    color(l.airTint, "SkyLook::airTint must be in [0, 8] in each channel");
    check(l.airReach, .05f, 20, "SkyLook::airReach must be in [0.05, 20]");
    color(l.cloudColor, "SkyLook::cloudColor must be in [0, 8] in each channel");
    color(l.cloudShade, "SkyLook::cloudShade must be in [0, 8] in each channel");
    check(l.cloudContrast, 0, 4, "SkyLook::cloudContrast must be in [0, 4]");
    check(l.silver, 0, 10, "SkyLook::silver must be in [0, 10]");
    check(l.halo, 0, 10, "SkyLook::halo must be in [0, 10]");
    check(l.rainbow, 0, 10, "SkyLook::rainbow must be in [0, 10]");
}
} // namespace engine::render
