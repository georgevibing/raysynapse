#pragma once
// The open sky of gpu::Pipeline: what a game says about sun, moon, air and clouds, where they stand on a day of the
// year, the light that reaches a height, and the constants both devices upload. Header-only and GPU-free, so the
// portable tests check the same numbers the shaders use. See docs/open-sky.md.
#include "fog.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>

namespace engine::gpu {
// How much work the sky may take. Every tier shows the same sky and lights the scene with it.
//   low     clouds come from one picture of the whole sky that is renewed over many frames
//   medium  clouds are worked out for each view, at a quarter of its pixels across and down
//   high    finer clouds and light, for a fast graphics card
enum class SkyTier { off, low, medium, high };

// What the air is made of. The defaults are a clear day on earth. All lengths are metres.
struct SkyAir {
    float density = 1;            // Of the air itself, which makes the sky blue. 1 is the earth. [0, 20].
    glm::vec3 color{1};           // Scales what the air scatters, for the sky of another world. [0, 8] each.
    float haze = 1;               // Dust and water in the air. 0 none, 1 a clear day, 5 hazy, 30 mist. [0, 200].
    float hazeHeight = 1200;      // Metres over which the haze thins to about a third. [10, 20000].
    glm::vec3 hazeColor{.9f};     // Share of the light that haze scatters and does not swallow. [0, 1] each.
    float hazeForward = .8f;      // How strongly haze glows around the sun. [0, 0.95].
    float ozone = 1;              // Keeps the sky blue after sunset. 1 is the earth. [0, 20].
    glm::vec3 ground{.12f, .12f, .1f}; // Share of light that the land below the horizon returns. [0, 1] each.
    float seaLevel = 0;           // World Y of the sea, where the air is densest.
    float planetRadius = 6.36e6f; // From the middle of the planet to the sea. [1e5, 1e8].
    float thickness = 1e5f;       // From the sea to where the air ends. [1e4, 1e6].
    bool operator==(const SkyAir&) const = default;
};

// A layer of clouds. The default has none.
struct SkyClouds {
    float cover = 0;        // Share of the sky with clouds. 0 draws none, 1 is overcast. [0, 1].
    float height = 1500;    // Metres above the sea where they begin. [100, 15000].
    float thickness = 1200; // Metres from their base to the highest tops. [50, 15000].
    float density = 1;      // How much light they hold back. 1 is ordinary fair-weather cloud. [0, 10].
    bool operator==(const SkyClouds&) const = default;
};

// The sky of a game. State it once a frame, and the view, the light of the sun or the moon, the light from the sky,
// reflections and the air between things follow from it. Set `tier` to draw it.
struct OpenSky {
    SkyTier tier = SkyTier::off;
    glm::vec3 sun{.45f, .8f, .4f};     // Direction toward the sun, of any length. May point below the ground.
    float sunlight = 4;                // Light of the sun above the air, in the unit of Lighting::radiance. [0, 1e6].
    glm::vec3 sunColor{1};             // Scales it, for another star. [0, 8] each.
    glm::vec3 moon{-.45f, -.8f, -.4f}; // Direction toward the moon. Sun and moon together give its phase.
    float moonlight = 1;               // 1 is as faint beside the sun as on earth, 400000 times. Raise it to see at night. [0, 1e6].
    float sunSize = 1, moonSize = 1;   // Of their discs, beside those seen from the earth. [0.1, 40].
    float stars = 1;                   // Brightness of the stars. 0 draws none. [0, 1e6].
    glm::vec3 pole{0, .7f, -.7f};      // Direction around which the stars turn, of any length.
    float starTurn = 0;                // How far they have turned around it, in radians.
    float time = 0;                    // Seconds of the game. Moves clouds. It stands still when this does.
    glm::vec2 wind{8, 3};              // Metres a second toward world X and Z, at the height of the clouds.
    SkyAir air{};
    SkyClouds clouds{};
    bool operator==(const OpenSky&) const = default;
    [[nodiscard]] bool enabled() const { return tier != SkyTier::off; }
};

// The light that falls on a scene from the brighter of sun and moon.
struct SkyLight {
    glm::vec3 direction{0, 1, 0}; // Unit, toward it. For Lighting::direction.
    glm::vec3 radiance{0};        // On a face turned to it, in the unit of OpenSky::sunlight. For Lighting::radiance.
    bool moon = false;            // It comes from the moon.
};

// A place on the earth and how it lies in the scene.
struct SkyPlace {
    double latitude = 47, longitude = 8; // Degrees, north and east positive.
    glm::vec3 north{0, 0, -1};           // Horizontal direction of north in the scene.
};
// Universal time, not that of a time zone. `hour` may be any number: 25.5 is half past one on the next day.
struct SkyTime {
    int year = 2026, month = 6, day = 21;
    double hour = 12;
};
// Where sun, moon and stars stand. See placeSky.
struct SkyBodies {
    glm::vec3 sun{0, 1, 0}, moon{0, -1, 0}; // Unit directions as they are seen, with the bend of light in the air.
    glm::vec3 pole{0, 1, 0};                // Around which the stars turn.
    float starTurn = 0;                     // Radians.
    float moonLit = 0;                      // Lit share of the disc of the moon, 0 to 1.
};

// What Effects::openSky drew in the last view.
struct OpenSkyState {
    SkyTier asked = SkyTier::off, tier = SkyTier::off; // `tier` is what ran.
    std::string reason;                                // Why it is not what was asked. Empty when it is.
    SkyLight light{};                                  // What Lighting::direction and radiance were set to.
    float lightAge = 0;                                // Frames since the light from the sky was last complete.
    std::uint64_t bytes = 0;                           // Graphics memory of the sky.
};

namespace detail {
inline constexpr double skyPi = std::numbers::pi;
// Of the earth's air at the sea, per metre, for the wavelengths 680, 550 and 440 nm.
inline constexpr glm::dvec3 airScatter{5.802e-6, 13.558e-6, 33.1e-6};
inline constexpr double airHeight = 8000;      // Metres over which it thins to a third.
inline constexpr double hazeLoss = 4.44e-6;    // Of SkyAir::haze 1.
inline constexpr glm::dvec3 ozoneLoss{.65e-6, 1.881e-6, .085e-6};
inline constexpr double ozoneHeight = 25000, ozoneWidth = 15000;
inline constexpr float sunRadius = .004675f, moonRadius = .00452f; // Radians.
inline constexpr float moonShare = 1.f / 400000;                   // Of a full moon beside the sun.
inline constexpr float skyFarKm = 200; // How far the air between camera and surfaces is worked out.
} // namespace detail

inline void validateOpenSky(const OpenSky& s) {
    const auto in = [](float v, float low, float high) { return v >= low && v <= high; };
    const auto all = [&](glm::vec3 v, float low, float high) { return in(v.x, low, high) && in(v.y, low, high) && in(v.z, low, high); };
    const auto fail = [](const char* text) { throw std::invalid_argument(text); };
    const auto direction = [&](glm::vec3 v) {
        const float length = glm::length(v);
        return std::isfinite(length) && length >= 1e-6f;
    };
    if (s.tier < SkyTier::off || s.tier > SkyTier::high)
        fail("OpenSky::tier must be off, low, medium or high");
    if (!direction(s.sun))
        fail("OpenSky::sun must be a finite direction that is not zero");
    if (!in(s.sunlight, 0, 1e6f))
        fail("OpenSky::sunlight must be in [0, 1000000]");
    if (!all(s.sunColor, 0, 8))
        fail("OpenSky::sunColor must be in [0, 8] in each channel");
    if (!direction(s.moon))
        fail("OpenSky::moon must be a finite direction that is not zero");
    if (!in(s.moonlight, 0, 1e6f))
        fail("OpenSky::moonlight must be in [0, 1000000]");
    if (!in(s.sunSize, .1f, 40))
        fail("OpenSky::sunSize must be in [0.1, 40]");
    if (!in(s.moonSize, .1f, 40))
        fail("OpenSky::moonSize must be in [0.1, 40]");
    if (!in(s.stars, 0, 1e6f))
        fail("OpenSky::stars must be in [0, 1000000]");
    if (!direction(s.pole))
        fail("OpenSky::pole must be a finite direction that is not zero");
    if (!std::isfinite(s.starTurn))
        fail("OpenSky::starTurn must be a finite angle in radians");
    if (!in(s.time, -1e7f, 1e7f))
        fail("OpenSky::time must be seconds within 10000000 of zero");
    if (!in(s.wind.x, -200, 200) || !in(s.wind.y, -200, 200))
        fail("OpenSky::wind must be in [-200, 200] metres a second");
    const auto& a = s.air;
    if (!in(a.density, 0, 20))
        fail("SkyAir::density must be in [0, 20]");
    if (!all(a.color, 0, 8))
        fail("SkyAir::color must be in [0, 8] in each channel");
    if (!in(a.haze, 0, 200))
        fail("SkyAir::haze must be in [0, 200]");
    if (!in(a.hazeHeight, 10, 20000))
        fail("SkyAir::hazeHeight must be in [10, 20000] metres");
    if (!all(a.hazeColor, 0, 1))
        fail("SkyAir::hazeColor must be in [0, 1] in each channel");
    if (!in(a.hazeForward, 0, .95f))
        fail("SkyAir::hazeForward must be in [0, 0.95]");
    if (!in(a.ozone, 0, 20))
        fail("SkyAir::ozone must be in [0, 20]");
    if (!all(a.ground, 0, 1))
        fail("SkyAir::ground must be in [0, 1] in each channel");
    if (!in(a.seaLevel, -1e6f, 1e6f))
        fail("SkyAir::seaLevel must be finite metres within 1000000");
    if (!in(a.planetRadius, 1e5f, 1e8f))
        fail("SkyAir::planetRadius must be in [100000, 100000000] metres");
    if (!in(a.thickness, 1e4f, 1e6f))
        fail("SkyAir::thickness must be in [10000, 1000000] metres");
    const auto& c = s.clouds;
    if (!in(c.cover, 0, 1))
        fail("SkyClouds::cover must be in [0, 1]");
    if (!in(c.height, 100, 15000))
        fail("SkyClouds::height must be in [100, 15000] metres");
    if (!in(c.thickness, 50, 15000))
        fail("SkyClouds::thickness must be in [50, 15000] metres");
    if (!in(c.density, 0, 10))
        fail("SkyClouds::density must be in [0, 10]");
}

namespace detail {
// The planet in kilometres, as open-sky.slang has it. Never squares the radius, so a height of centimetres stays.
struct SkyBall {
    double radius, top;
    [[nodiscard]] double height(double h, double mu, double along) const {
        const double delta = h * (2 * radius + h) + along * (along + 2 * (radius + h) * mu);
        return delta / (radius + std::sqrt(std::max(0., radius * radius + delta)));
    }
    [[nodiscard]] double toTop(double h, double mu) const {
        const double b = (radius + h) * mu;
        return std::max(0., std::sqrt(std::max(0., b * b + (top - h) * (2 * radius + h + top))) - b);
    }
    // Cosine to the zenith of the horizon.
    [[nodiscard]] double horizon(double h) const { return -std::sqrt(std::max(0., h * (2 * radius + h))) / (radius + h); }
};
inline SkyBall skyBall(const SkyAir& a) { return {a.planetRadius / 1000., a.thickness / 1000.}; }
// Kilometres above the sea, as the shaders clamp it.
inline double skyHeight(const SkyAir& a, double y) {
    return std::clamp((y - a.seaLevel) / 1000, .0005, a.thickness / 1000. - .01);
}
// Extinction per kilometre.
inline glm::dvec3 airLoss(const SkyAir& a, double h) {
    h = std::max(0., h);
    const double layer = std::max(0., 1 - std::abs(h - ozoneHeight / 1000) / (ozoneWidth / 1000));
    return 1000. * (airScatter * glm::dvec3(a.color) * double(a.density) * std::exp(-h / (airHeight / 1000)) +
                    glm::dvec3(hazeLoss * a.haze) * std::exp(-h * 1000 / a.hazeHeight) + ozoneLoss * double(a.ozone) * layer);
}
// Share of a beam from outside the air that reaches height h (km), like csThrough. Zero below the horizon.
inline glm::dvec3 airThrough(const SkyAir& a, double h, double mu) {
    const auto ball = skyBall(a);
    const double end = ball.toTop(h, mu);
    glm::dvec3 depth(0);
    constexpr int steps = 40;
    for (int i = 0; i < steps; ++i)
        depth += airLoss(a, ball.height(h, mu, end * (i + .5) / steps)) * (end / steps);
    return glm::exp(-depth);
}
// The same for a disc, which the planet hides bit by bit. Mirrors skyBeam.
inline glm::dvec3 airBeam(const SkyAir& a, double h, double mu, double radius) {
    const double low = skyBall(a).horizon(h), t = std::clamp((mu - low + radius) / (2 * radius), 0., 1.), seen = t * t * (3 - 2 * t);
    return seen > 0 ? seen * airThrough(a, h, std::max(mu, low + 1e-4)) : glm::dvec3(0);
}
// Of the light of a full moon, from the angle at the moon between sun and earth. After Allen's magnitudes.
inline float moonPhase(glm::vec3 sun, glm::vec3 moon) {
    const double angle = std::acos(std::clamp(-double(glm::dot(sun, moon)), -1., 1.)) * 180 / skyPi;
    return float(std::pow(10., -.4 * (.026 * angle + 4e-9 * angle * angle * angle * angle)));
}
inline glm::vec3 moonIlluminance(const OpenSky& s) {
    return s.sunColor * (s.sunlight * s.moonlight * moonShare * moonPhase(glm::normalize(s.sun), glm::normalize(s.moon)));
}
} // namespace detail

// The light of the sun, or of the moon once the sun is gone, at a world height in metres. The sun fades to nothing as
// it sets, and only then the moon comes up from nothing. Pipeline puts this into the Lighting of each view.
[[nodiscard]] inline SkyLight openSkyLight(const OpenSky& sky, float y) {
    const double h = detail::skyHeight(sky.air, y);
    const glm::vec3 sun = glm::normalize(sky.sun), moon = glm::normalize(sky.moon);
    const double radius = detail::sunRadius * sky.sunSize, low = detail::skyBall(sky.air).horizon(h);
    if (double(sun.y) - low > -radius)
        return {sun, glm::vec3(glm::dvec3(sky.sunColor * sky.sunlight) * detail::airBeam(sky.air, h, sun.y, radius)), false};
    // Five degrees later the sky no longer outshines it.
    const double t = std::clamp((low - radius - sun.y) / .087, 0., 1.);
    const auto light = glm::dvec3(detail::moonIlluminance(sky)) * (t * t * (3 - 2 * t)) *
                       detail::airBeam(sky.air, h, moon.y, detail::moonRadius * sky.moonSize);
    return {moon, glm::vec3(light), true};
}

// Sun, moon and stars for a place on the earth and a time. The sun is right to about 0.01 degrees and the moon to
// about 0.3, from 1950 to 2050. After the low-precision formulas of the Astronomical Almanac.
[[nodiscard]] inline SkyBodies placeSky(const SkyPlace& place, const SkyTime& time) {
    if (!(std::abs(place.latitude) <= 90))
        throw std::invalid_argument("SkyPlace::latitude must be in [-90, 90] degrees");
    if (!std::isfinite(place.longitude))
        throw std::invalid_argument("SkyPlace::longitude must be finite degrees");
    const glm::dvec3 flat(place.north.x, 0, place.north.z);
    if (!(glm::length(flat) >= 1e-6) || !std::isfinite(glm::length(flat)))
        throw std::invalid_argument("SkyPlace::north must be a horizontal direction that is not zero");
    if (time.month < 1 || time.month > 12)
        throw std::invalid_argument("SkyTime::month must be 1 to 12");
    if (time.day < 1 || time.day > 31)
        throw std::invalid_argument("SkyTime::day must be 1 to 31");
    if (!std::isfinite(time.hour))
        throw std::invalid_argument("SkyTime::hour must be finite hours");
    constexpr double rad = detail::skyPi / 180;
    // Days since noon of 1 January 2000, from the Gregorian calendar.
    const long long y = time.month > 2 ? time.year : time.year - 1LL, m = (time.month + 9) % 12;
    const long long era = (y >= 0 ? y : y - 399) / 400, year = y - era * 400, day = (153 * m + 2) / 5 + time.day - 1;
    const long long civil = era * 146097 + year * 365 + year / 4 - year / 100 + day - 719468; // Since 1970.
    const double days = double(civil) - 10957.5 + time.hour / 24, century = days / 36525;
    const auto s = [&](double degrees) { return std::sin(std::fmod(degrees, 360.) * rad); };
    const auto c = [&](double degrees) { return std::cos(std::fmod(degrees, 360.) * rad); };
    // Directions in the system of the equator, x to the spring point.
    const double tilt = 23.439 - 4e-7 * days;
    const auto equator = [&](double longitude, double latitude) {
        const glm::dvec3 e{c(latitude) * c(longitude), c(latitude) * s(longitude), s(latitude)};
        return glm::dvec3(e.x, c(tilt) * e.y - s(tilt) * e.z, s(tilt) * e.y + c(tilt) * e.z);
    };
    const double g = 357.528 + .9856003 * days;
    const glm::dvec3 sun = equator(280.460 + .9856474 * days + 1.915 * s(g) + .020 * s(2 * g), 0);
    const double t = century;
    const glm::dvec3 moon = equator(
        218.32 + 481267.881 * t + 6.29 * s(135.0 + 477198.87 * t) - 1.27 * s(259.3 - 413335.36 * t) + .66 * s(235.7 + 890534.22 * t) +
            .21 * s(269.9 + 954397.74 * t) - .19 * s(357.5 + 35999.05 * t) - .11 * s(186.5 + 966404.03 * t),
        5.13 * s(93.3 + 483202.02 * t) + .28 * s(228.2 + 960400.89 * t) - .28 * s(318.3 + 6003.15 * t) - .17 * s(217.6 - 407332.21 * t));
    const double near = .9508 + .0518 * c(135.0 + 477198.87 * t) + .0095 * c(259.3 - 413335.36 * t) + .0078 * c(235.7 + 890534.22 * t) +
                        .0028 * c(269.9 + 954397.74 * t); // Its parallax: how much lower it stands than from the middle of the earth.
    // Sidereal time, then the axes of the place in that system.
    const double turn = 15 * std::fmod(18.697374558 + 24.06570982441908 * days, 24.) + place.longitude;
    const glm::dvec3 up{c(place.latitude) * c(turn), c(place.latitude) * s(turn), s(place.latitude)};
    const glm::dvec3 north{-s(place.latitude) * c(turn), -s(place.latitude) * s(turn), c(place.latitude)};
    const glm::dvec3 east{-s(turn), c(turn), 0};
    const glm::dvec3 sceneNorth = glm::normalize(flat), sceneEast{-sceneNorth.z, 0, sceneNorth.x};
    const auto seen = [&](glm::dvec3 d, double parallax) {
        const double height = std::asin(std::clamp(glm::dot(d, up), -1., 1.)) / rad;
        double shown = height - parallax * std::cos(height * rad);
        // The air bends light and lifts what is near the horizon, by half a degree there. After Saemundsson.
        if (shown > -1)
            shown += 1.02 / std::tan((shown + 10.3 / (shown + 5.11)) * rad) / 60;
        else
            shown += .646 * std::max(0., 1 - (-1 - shown) / 4); // Fades away below, without a step.
        const glm::dvec2 flatly(glm::dot(d, east), glm::dot(d, north));
        const double length = glm::length(flatly), across = std::cos(shown * rad) / std::max(1e-12, length);
        return glm::vec3(glm::normalize(sceneEast * (flatly.x * across) + sceneNorth * (flatly.y * across) + glm::dvec3(0, std::sin(shown * rad), 0)));
    };
    SkyBodies b;
    b.sun = seen(sun, 0);
    b.moon = seen(moon, near);
    b.pole = glm::vec3(sceneNorth * std::cos(place.latitude * rad) + glm::dvec3(0, std::sin(place.latitude * rad), 0));
    b.starTurn = float(std::fmod(std::fmod(turn, 360.) + 360, 360.) * rad);
    b.moonLit = float(.5 * (1 - glm::dot(sun, moon)));
    return b;
}
// The same, written into a sky.
inline void placeSky(OpenSky& sky, const SkyPlace& place, const SkyTime& time) {
    const auto b = placeSky(place, time);
    sky.sun = b.sun, sky.moon = b.moon, sky.pole = b.pole, sky.starTurn = b.starTurn;
}

namespace detail {
// Constants of the open-sky shaders for one view and frame, as open-sky.slang lays them out.
struct alignas(16) SkyFrame {
    glm::vec4 eye;                                                       // Metres. w: kilometres above the sea.
    glm::vec4 forward;                                                   // w: 1 for a parallel view.
    glm::vec4 right, up;                                                 // Times the half extent.
    glm::vec4 previousEye, previousForward, previousRight, previousUp;   // w of the first: 1 if valid.
    glm::vec4 screen;                                                    // Pixels and their inverses.
    glm::vec4 jitter;                                                    // Pixels, this frame and the last.
    glm::vec4 clock;                                                     // Seconds, step, frame, exposure.
    glm::vec4 sun, sunLight, moon, moonLight;
    glm::vec4 molecules, haze, hazeLoss, ozone, ground, shell;
    std::array<glm::vec4, 3> stars;
};
static_assert(sizeof(SkyFrame) == 384);

// The part that follows from the sky alone.
inline SkyFrame skyFrame(const OpenSky& s) {
    SkyFrame f{};
    const auto& a = s.air;
    const glm::vec3 sun = glm::normalize(s.sun), moon = glm::normalize(s.moon);
    f.sun = {sun, sunRadius * s.sunSize};
    f.sunLight = {s.sunColor * s.sunlight, 1};
    f.moon = {moon, moonRadius * s.moonSize};
    f.moonLight = {moonIlluminance(s), .5f - .5f * glm::dot(sun, moon)};
    f.molecules = {glm::vec3(1000. * airScatter * glm::dvec3(a.color) * double(a.density)), float(airHeight / 1000)};
    const glm::vec3 loss(float(1000 * hazeLoss * a.haze));
    f.haze = {loss * a.hazeColor, a.hazeHeight / 1000};
    f.hazeLoss = {loss, a.hazeForward};
    f.ozone = {glm::vec3(1000. * ozoneLoss * double(a.ozone)), float(ozoneHeight / 1000)};
    f.ground = {a.ground, a.planetRadius / 1000};
    f.shell = {a.thickness / 1000, float(ozoneWidth / 1000), skyFarKm, 0};
    // Rows of the turn from the scene to the stars, whose z is the pole.
    const glm::vec3 pole = glm::normalize(s.pole);
    const glm::vec3 west = glm::normalize(glm::cross(std::abs(pole.y) < .999f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, -1), pole));
    const glm::vec3 south = glm::cross(pole, west); // Where the equator of the stars crosses the meridian.
    const float c = std::cos(s.starTurn), n = std::sin(s.starTurn);
    f.stars[0] = {south * c + west * n, s.stars};
    f.stars[1] = {south * n - west * c, s.stars};
    f.stars[2] = {pole, s.stars};
    return f;
}
inline void skyView(SkyFrame& f, const OpenSky& s, const FogBasis& view, const FogBasis* previous, glm::uvec2 screen,
                    glm::vec2 jitter, glm::vec2 lastJitter, float step, std::uint64_t frame, float exposure) {
    f.eye = {view.eye, float(skyHeight(s.air, view.eye.y))};
    f.forward = {view.forward, view.orthographic ? 1.f : 0.f};
    f.right = {view.right, 0};
    f.up = {view.up, 0};
    const bool valid = previous && previous->orthographic == view.orthographic;
    const FogBasis& p = valid ? *previous : view;
    f.previousEye = {p.eye, valid ? 1.f : 0.f};
    f.previousForward = {p.forward, 0};
    f.previousRight = {p.right, 0};
    f.previousUp = {p.up, 0};
    f.screen = {float(screen.x), float(screen.y), 1.f / float(screen.x), 1.f / float(screen.y)};
    f.jitter = {jitter, lastJitter};
    f.clock = {s.time, step, float(frame % 65536), exposure};
}
// Whether the tables that belong to the air alone have to be worked out again.
inline bool sameAir(const SkyFrame& a, const SkyFrame& b) {
    return a.molecules == b.molecules && a.haze == b.haze && a.hazeLoss == b.hazeLoss && a.ozone == b.ozone && a.ground == b.ground &&
           a.shell == b.shell;
}
} // namespace detail
} // namespace engine::gpu
