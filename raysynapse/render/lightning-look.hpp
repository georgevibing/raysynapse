#pragma once
// Appearance of lightning. Requires only GLM. Used by lightning.hpp. See docs/open-sky.md.
#include <glm/glm.hpp>
#include <stdexcept>

namespace raysynapse::render {
// Maximum number of flashes per minute, for all storms of a sky together: one in any second. WCAG 2.2 success criterion
// 2.3.1 allows three for photosensitive players. The others are left for flashes that appear late or pass to another
// storm while the rates change.
inline constexpr float mostFlashes = 60;

// The defaults follow typical natural flashes. Values that scale light end at 1e6, so that their products stay within
// 32-bit floats.
struct LightningLook {
    glm::vec3 color{1};      // Tint relative to the natural blue-white colour, linear sRGB. [0, 1e6].
    // Overall brightness. 1 keeps the natural ratio to OpenSky::sunlight. Scale it together with artificially bright
    // nights. Expose a player setting to reduce it for photosensitivity. 0 disables lightning. [0, 1e6].
    float strength = 1;
    // Distribution of flash kinds. The remainder is intracloud.
    float bolts = .25f;      // Fraction that strikes the ground. [0, 1].
    float crawlers = .08f;   // Fraction of the others that runs along the underside of the cloud. [0, 1].
    float forks = .4f;       // Fraction of bolts with several strike points. [0, 1].
    // Channels
    float line = 1;          // Channel brightness relative to the emitted light. [0, 1e6].
    float width = 1;         // Channel width factor. The drawn width is at least two pixels. [.1, 100].
    float glow = 1;          // Scattered light around channels in rain and haze. [0, 1e6].
    // `branches` and `reach` both add segments, and a channel geometry holds 2048. BoltPath::cut reports more.
    float branches = 1;      // Number of branches, relative. 0 draws none. [0, 3].
    float reach = 1;         // Length of branches, relative. [0, 3].
    float crooked = 1;       // Displacement of all channels, relative. 0 is straight. [0, 2].
    // Light received
    float clouds = 1, rain = 1, ground = 1; // [0, 1e6].
    // Timing
    float duration = 1;      // Relative duration. A typical flash decays within 0.5 s, and all end after 1 s. [.3, 2].
    // Several return strokes per flash at up to 10 Hz, as in nature, which exceeds the limit of WCAG. Warn players first.
    bool flicker = false;
    bool operator==(const LightningLook&) const = default;
};

inline void validateLightningLook(const LightningLook& l) {
    const auto check = [](double v, double low, double high, const char* text) {
        if (!(v >= low && v <= high)) // Also rejects NaN.
            throw std::invalid_argument(text);
    };
    constexpr double most = 1e6;
    for (int i = 0; i < 3; ++i)
        check(l.color[i], 0, most, "LightningLook::color must be in [0, 1000000] in each channel");
    check(l.strength, 0, most, "LightningLook::strength must be in [0, 1000000]");
    check(l.bolts, 0, 1, "LightningLook::bolts must be in [0, 1]");
    check(l.crawlers, 0, 1, "LightningLook::crawlers must be in [0, 1]");
    check(l.forks, 0, 1, "LightningLook::forks must be in [0, 1]");
    check(l.line, 0, most, "LightningLook::line must be in [0, 1000000]");
    check(l.width, .1, 100, "LightningLook::width must be in [.1, 100]");
    check(l.glow, 0, most, "LightningLook::glow must be in [0, 1000000]");
    check(l.branches, 0, 3, "LightningLook::branches must be in [0, 3]");
    check(l.reach, 0, 3, "LightningLook::reach must be in [0, 3]");
    check(l.crooked, 0, 2, "LightningLook::crooked must be in [0, 2]");
    check(l.clouds, 0, most, "LightningLook::clouds must be in [0, 1000000]");
    check(l.rain, 0, most, "LightningLook::rain must be in [0, 1000000]");
    check(l.ground, 0, most, "LightningLook::ground must be in [0, 1000000]");
    check(l.duration, .3, 2, "LightningLook::duration must be in [.3, 2]");
}
} // namespace raysynapse::render
