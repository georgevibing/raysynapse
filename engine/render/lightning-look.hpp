#pragma once
// How lightning looks. Needs GLM alone. See lightning.hpp, which turns it into flashes, and docs/open-sky.md.
#include <glm/glm.hpp>
#include <stdexcept>

namespace engine::render {
// The defaults are what common flashes do in nature. All of it is taste, none of it costs more or less.
struct LightningLook {
    glm::vec3 color{1};      // Times the blueish white of a real flash, linear sRGB. [0, 10] each.
    float strength = 1;      // Of all its light. Give players a way to lower it. 0: none at all. [0, 10].
    // What kinds there are. The other flashes stay inside the cloud and light it up.
    float bolts = .25f;      // Share that strikes the ground. [0, 1].
    float crawlers = .08f;   // Share that runs along the underside of the cloud, for kilometres. [0, 1].
    float forks = .4f;       // Share of the bolts that strikes in several places at once. [0, 1].
    // The channels.
    float line = 1;          // How bright they are beside the light that they cast. [0, 10].
    float width = 1;         // How thick they are. None is drawn thinner than two pixels. [.1, 100].
    float glow = 1;          // Soft light around them, and through thin cloud in front of them. [0, 10].
    float branches = 1;      // How many. 0: bare channels. [0, 3].
    float reach = 1;         // How far branches go. [0, 3].
    float crooked = 1;       // How sharply all of them bend. 0: straight. [0, 2].
    // What the light falls on.
    float clouds = 1, rain = 1, ground = 1; // [0, 10].
    // Time.
    float duration = 1;      // A common flash fades within half a second. All are over after one. [.3, 2].
    bool flicker = false;    // Several strokes in one flash, up to ten a second, as real ones have. Warn players first.
    bool operator==(const LightningLook&) const = default;
};

inline void validateLightningLook(const LightningLook& l) {
    const auto check = [](double v, double low, double high, const char* text) {
        if (!(v >= low && v <= high)) // NaN compares false and is refused.
            throw std::invalid_argument(text);
    };
    for (int i = 0; i < 3; ++i)
        check(l.color[i], 0, 10, "LightningLook::color must be in [0, 10] in each channel");
    check(l.strength, 0, 10, "LightningLook::strength must be in [0, 10]");
    check(l.bolts, 0, 1, "LightningLook::bolts must be in [0, 1]");
    check(l.crawlers, 0, 1, "LightningLook::crawlers must be in [0, 1]");
    check(l.forks, 0, 1, "LightningLook::forks must be in [0, 1]");
    check(l.line, 0, 10, "LightningLook::line must be in [0, 10]");
    check(l.width, .1, 100, "LightningLook::width must be in [.1, 100]");
    check(l.glow, 0, 10, "LightningLook::glow must be in [0, 10]");
    check(l.branches, 0, 3, "LightningLook::branches must be in [0, 3]");
    check(l.reach, 0, 3, "LightningLook::reach must be in [0, 3]");
    check(l.crooked, 0, 2, "LightningLook::crooked must be in [0, 2]");
    check(l.clouds, 0, 10, "LightningLook::clouds must be in [0, 10]");
    check(l.rain, 0, 10, "LightningLook::rain must be in [0, 10]");
    check(l.ground, 0, 10, "LightningLook::ground must be in [0, 10]");
    check(l.duration, .3, 2, "LightningLook::duration must be in [.3, 2]");
}
} // namespace engine::render
