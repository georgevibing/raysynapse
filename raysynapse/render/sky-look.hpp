#pragma once
// Artistic adjustments of render::OpenSky. The defaults are physically based. The adjustments apply to the light before
// integration, so the sky, scene lighting, reflections, fog and aerial perspective stay consistent. See
// docs/open-sky.md.
#include <glm/glm.hpp>
#include <stdexcept>

namespace raysynapse::render {
// Values that scale light end at 1e6, as OpenSky::stars does, so that their products stay within 32-bit floats. The
// others are an exponent, a blend, a size or an amplitude.
struct SkyLook {
    float saturation = 1;        // Saturation of the sky and its light. 0 is grey. [0, 3].
    float dusk = 1;              // Additional saturation around sunset and in twilight. [0, 3].
    float horizonGlow = 1;       // Brightness of the sky near the horizon, at any time of day. [0, 1e6].

    // Night settings blend in with the sun 6 to 13 degrees below the horizon. The discs of moon and stars keep their
    // colour.
    glm::vec3 nightColor{1};     // Scales night light: moonlight on the scene, sky, clouds and Milky Way. [0, 1e6].
    float nightVision = 0;       // 0 is the camera response. 1 simulates scotopic vision: desaturated with a blue shift. [0, 1].
    float nightLight = 1;        // Airglow, the sky light without a moon. For moonlight see OpenSky::moonlight. [0, 1e6].
    float galaxy = 1;            // Milky Way relative to the stars. OpenSky::stars scales both. [0, 1e6].
    float twinkle = 1;           // Scintillation of the stars. 0 disables it. At 2 the amplitude near the horizon reaches the mean light of a star. [0, 2].
    float faintStars = 1;        // Faint stars relative to bright ones. 0 leaves a few hundred bright stars. [0, 1e6].
    float starSize = 1;          // Star diameter, 1 is 1.4 pixels. The total light grows with the area. [.5, 4].
    float starGlow = 1;          // Glare around bright stars, within a radius of 24 pixels times starSize. 0 draws points. [0, 1e6].
    float starColor = 1;         // Saturation of the star colours. 0 is white. [0, 3].
    glm::vec3 galaxyColor{1};    // Scales the light of the Milky Way. [0, 1e6].
    float galaxyContrast = 1;    // Contrast between dust lanes and star clouds of the Milky Way. [0, 3].
    float nebulae = 1;           // Brightness of its emission nebulae. [0, 1e6].

    float aureole = 1;           // Brightness of the haze aureole around sun and moon. [0, 1e6].
    float sunEdge = 1;           // Limb darkening of the solar disc. 0 is uniform. [0, 4].

    glm::vec3 airTint{1};        // Scales in-scattered light in front of surfaces and clouds. Fades out toward the sky. [0, 1e6].
    float airReach = 1;          // Visibility distance factor for surfaces. 2 doubles it. [.05, 20].

    glm::vec3 cloudColor{1};     // Scales direct sun and moon light in all clouds, including halos. [0, 1e6].
    glm::vec3 cloudShade{1};     // Scales ambient light from sky and land in clouds, which colours their shaded side. [0, 1e6].
    float cloudContrast = 1;     // Contrast between lit and shaded sides. 0 is flat. An overcast layer is fully shaded, .5 reveals its structure. No effect on ice. [0, 4].
    float silver = 1;            // Silver lining of low clouds near the sun or moon. For high clouds see halo. [0, 1e6].
    float halo = 1;              // Brightness of ice halos, sun dogs and coronas. [0, 1e6].
    float rainbow = 1;           // Brightness of rainbows. [0, 1e6].
    bool operator==(const SkyLook&) const = default;
};

inline void validateSkyLook(const SkyLook& l) {
    const auto check = [](float v, float low, float high, const char* text) {
        if (!(v >= low && v <= high)) // Also rejects NaN.
            throw std::invalid_argument(text);
    };
    constexpr float most = 1e6f;
    const auto color = [&](glm::vec3 v, const char* text) { check(v.x, 0, most, text), check(v.y, 0, most, text), check(v.z, 0, most, text); };
    check(l.saturation, 0, 3, "SkyLook::saturation must be in [0, 3]");
    check(l.dusk, 0, 3, "SkyLook::dusk must be in [0, 3]");
    check(l.horizonGlow, 0, most, "SkyLook::horizonGlow must be in [0, 1000000]");
    color(l.nightColor, "SkyLook::nightColor must be in [0, 1000000] in each channel");
    check(l.nightVision, 0, 1, "SkyLook::nightVision must be in [0, 1]");
    check(l.nightLight, 0, most, "SkyLook::nightLight must be in [0, 1000000]");
    check(l.galaxy, 0, most, "SkyLook::galaxy must be in [0, 1000000]");
    check(l.twinkle, 0, 2, "SkyLook::twinkle must be in [0, 2]");
    check(l.faintStars, 0, most, "SkyLook::faintStars must be in [0, 1000000]");
    check(l.starSize, .5f, 4, "SkyLook::starSize must be in [0.5, 4]");
    check(l.starGlow, 0, most, "SkyLook::starGlow must be in [0, 1000000]");
    check(l.starColor, 0, 3, "SkyLook::starColor must be in [0, 3]");
    color(l.galaxyColor, "SkyLook::galaxyColor must be in [0, 1000000] in each channel");
    check(l.galaxyContrast, 0, 3, "SkyLook::galaxyContrast must be in [0, 3]");
    check(l.nebulae, 0, most, "SkyLook::nebulae must be in [0, 1000000]");
    check(l.aureole, 0, most, "SkyLook::aureole must be in [0, 1000000]");
    check(l.sunEdge, 0, 4, "SkyLook::sunEdge must be in [0, 4]");
    color(l.airTint, "SkyLook::airTint must be in [0, 1000000] in each channel");
    check(l.airReach, .05f, 20, "SkyLook::airReach must be in [0.05, 20]");
    color(l.cloudColor, "SkyLook::cloudColor must be in [0, 1000000] in each channel");
    color(l.cloudShade, "SkyLook::cloudShade must be in [0, 1000000] in each channel");
    check(l.cloudContrast, 0, 4, "SkyLook::cloudContrast must be in [0, 4]");
    check(l.silver, 0, most, "SkyLook::silver must be in [0, 1000000]");
    check(l.halo, 0, most, "SkyLook::halo must be in [0, 1000000]");
    check(l.rainbow, 0, most, "SkyLook::rainbow must be in [0, 1000000]");
}
} // namespace raysynapse::render
