#pragma once
// The open sky of a game: sun, moon, stars, air and clouds, where they stand on a day of the year, and the light that
// reaches a height. Needs GLM alone and no graphics device. gpu::Effects::openSky draws it. See docs/open-sky.md.
#include "lightning-look.hpp"
#include "open-sky-air.hpp"
#include "sky-high-clouds.hpp"
#include "sky-look.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace engine::render {
// How much work the sky may take. Every tier shows the same sky and lights the scene with it.
//   low     clouds come from one picture of the whole sky that is renewed over many frames
//   medium  clouds are worked out for each view, at a quarter of its pixels across and down
//   high    finer clouds and light, for a fast graphics card
enum class SkyTier { off, low, medium, high };

// What the air is made of. The defaults are a clear day on earth. All lengths are metres.
struct SkyAir {
    float density = 1;            // Of the air itself, which makes the sky blue. 1 is the earth. [0, 20].
    glm::vec3 color{1};           // Scales what the air scatters, for the sky of another world. [0, 8] each.
    // Metres at which a dark hill fades into the haze, as weather reports give it. 20 km is hazy, 80 km a clear day
    // after rain, 200 km the air of high mountains. [20, 1e7].
    float visibility = 80000;
    float hazeHeight = 1200;      // Metres over which the haze thins to about a third. [10, 20000].
    float hazeTop = 0;            // Metres above the sea where the haze ends, as under a warm layer. 0: it never does. [0, 30000].
    // Micrometres across its droplets. Larger ones gather the glow around the sun, and more of it lies as a veil over land
    // below a low sun. .32 is clean land air with little veil, .5 to 1 sea spray and dust, 10 fog. [.05, 50].
    float hazeSize = .4f;
    float hazeSlope = 1.3f;       // How much more it takes of blue than of red. 1.3 over land, near 0 for sea spray and dust. [0, 4].
    glm::vec3 hazeColor{.94f};    // Share of the light that haze scatters and does not swallow. [0, 1] each.
    float highDust = 1;           // Thin dust 20 km up, which lights up after sunset. 1 is usual, 20 follows a great eruption. [0, 200].
    float ozone = 1;              // Keeps the sky blue after sunset. 1 is the earth. [0, 20].
    glm::vec3 ground{.15f, .15f, .13f}; // Share of light that the land below the horizon returns. [0, 1] each.
    float seaLevel = 0;           // World Y of the sea, where the air is densest.
    float planetRadius = 6.36e6f; // From the middle of the planet to the sea. [1e5, 1e8].
    float thickness = 1e5f;       // From the sea to where the air ends. [1e4, 1e6].
    bool operator==(const SkyAir&) const = default;
};

// A storm that the game places: a tower up to SkyClouds::ceiling with an anvil that spreads where the wind goes, and
// younger towers behind it. Move it with the drift of the clouds, or it slides through them.
struct SkyStorm {
    double x = 0, z = 0;    // World metres of its middle.
    float radius = 0;       // Metres. 0: there is none. Most are 3000 to 8000. [0, 20000].
    float age = .5f;        // 0 it begins, .3 to .7 it stands, 1 it is gone. Real ones take one to three hours. [0, 1].
    float anvil = 40000;    // Metres that the anvil reaches at last. [0, 200000].
    float rain = 40;        // Millimetres an hour below it. [0, 300].
    float flashes = 0;      // Of lightning, in a minute. [0, 30].
    bool operator==(const SkyStorm&) const = default;
};
// The clouds of the lower sky. The default has none. Raise `cover` for fair weather. All fields may change at any
// time: clouds then grow, thin out or close up where they are.
struct SkyClouds {
    float cover = 0;        // Share of the ground with cloud above it. 0 draws none, .3 is a fine day, 1 is overcast. [0, 1].
    float heaps = 1;        // 1: single clouds that rise and dissolve. 0: a layer. Between them both. [0, 1].
    float height = 1500;    // Metres above the sea of their flat base. [100, 15000].
    float thickness = 1200; // Metres to the highest tops. 300 are small fair-weather clouds, 4000 great towers. [50, 15000].
    float density = 1;      // How much light they hold back. 1 is ordinary cloud. [0, 10].
    float size = .5f;       // 0: many small clouds, 1: few wide ones. [0, 1].
    float groups = .7f;     // How much they gather and leave wide gaps. [0, 1].
    float streets = .35f;   // How much they line up along the wind. [0, 1].
    float rolls = 0;        // A layer of cells at 0, of long rolls along the wind at 1. [0, 1].
    float ragged = .5f;     // How torn their old side is. [0, 1].
    float shear = .25f;     // Metres that a tower leans with the wind for each metre up. [0, 2].
    float rain = 0;         // Millimetres an hour below the thick parts of a layer. [0, 300].
    float snow = 0;         // Share of it that falls as snow, below storms too. [0, 1].
    // The wind at their height, metres a second. It turns streets, leaning towers and anvils. It moves nothing: that is
    // OpenSky::driftX and driftZ.
    glm::vec2 wind{6, 2};
    float ceiling = 11500;  // Metres above the sea where storms stop and their anvils spread. [3000, 18000].
    std::uint32_t seed = 7; // Another number gives another sky of the same kind.
    std::array<SkyStorm, 4> storms{};
    [[nodiscard]] bool any() const {
        return cover > 0 || std::ranges::any_of(storms, [](const SkyStorm& s) { return s.radius > 0; });
    }
    bool operator==(const SkyClouds&) const = default;
};

// The sky of a game. State it once a frame, and the view, the light of the sun or the moon, the light from the sky,
// reflections and the air between things follow from it. Set `tier` to draw it.
struct OpenSky {
    SkyTier tier = SkyTier::off;
    glm::vec3 sun{.45f, .8f, .4f};     // Direction toward the sun, of any length. May point below the ground.
    float sunlight = 4;                // Light of the sun above the air, in the unit of gpu::Lighting::radiance. [0, 1e6].
    glm::vec3 sunColor{1};             // Scales it, for another star. [0, 8] each.
    glm::vec3 moon{-.45f, -.8f, -.4f}; // Direction toward the moon. Sun and moon together give its phase.
    float moonlight = 1;               // 1 is as faint beside the sun as on earth, 400000 times. Raise it to see at night. [0, 1e6].
    glm::vec3 moonColor{1};            // Scales it, for another moon or one in eclipse. [0, 8] each.
    float sunSize = 1, moonSize = 1;   // Of their discs, beside those seen from the earth. [0.1, 40].
    float stars = 1;                   // Brightness of the stars. 0 draws none. [0, 1e6].
    glm::vec3 pole{0, .7f, -.7f};      // Direction around which the stars turn, of any length.
    float starTurn = 0;                // How far they have turned around it, in radians.
    double time = 0;                   // Seconds of the game, for months. The clouds change their shape with it.
    // Metres that the clouds have moved toward world X and Z. In a steady wind that is its speed times the time. Add
    // up small steps when the wind changes, or they jump. Take a shift of the scene's origin away from it.
    double driftX = 0, driftZ = 0;
    SkyAir air{};
    SkyClouds clouds{};
    SkyHighClouds highClouds{};
    SkyLook look{};                    // Taste. The defaults are nature.
    LightningLook lightning{};         // Of the storms in `clouds`.
    bool operator==(const OpenSky&) const = default;
    [[nodiscard]] bool enabled() const { return tier != SkyTier::off; }
};

// The light that falls on a scene from the brighter of sun and moon.
struct SkyLight {
    glm::vec3 direction{0, 1, 0}; // Unit, toward it. For gpu::Lighting::direction.
    glm::vec3 radiance{0};        // On a face turned to it, in the unit of OpenSky::sunlight. For gpu::Lighting::radiance.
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

namespace detail {
inline constexpr float sunRadius = .004675f, moonRadius = .00452f; // Radians.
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
    if (!all(s.moonColor, 0, 8))
        fail("OpenSky::moonColor must be in [0, 8] in each channel");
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
    if (!(std::abs(s.time) <= 1e9))
        fail("OpenSky::time must be seconds within 1000000000 of zero");
    if (!(std::abs(s.driftX) <= 1e12) || !(std::abs(s.driftZ) <= 1e12))
        fail("OpenSky::driftX and driftZ must be finite metres");
    const auto& a = s.air;
    if (!in(a.density, 0, 20))
        fail("SkyAir::density must be in [0, 20]");
    if (!all(a.color, 0, 8))
        fail("SkyAir::color must be in [0, 8] in each channel");
    if (!in(a.visibility, 20, 1e7f))
        fail("SkyAir::visibility must be in [20, 10000000] metres");
    if (!in(a.hazeHeight, 10, 20000))
        fail("SkyAir::hazeHeight must be in [10, 20000] metres");
    if (!in(a.hazeTop, 0, 30000))
        fail("SkyAir::hazeTop must be in [0, 30000] metres");
    if (!in(a.hazeSize, .05f, 50))
        fail("SkyAir::hazeSize must be in [0.05, 50] micrometres");
    if (!in(a.hazeSlope, 0, 4))
        fail("SkyAir::hazeSlope must be in [0, 4]");
    if (!all(a.hazeColor, 0, 1))
        fail("SkyAir::hazeColor must be in [0, 1] in each channel");
    if (!in(a.highDust, 0, 200))
        fail("SkyAir::highDust must be in [0, 200]");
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
    if (!in(c.heaps, 0, 1))
        fail("SkyClouds::heaps must be in [0, 1]");
    if (!in(c.size, 0, 1))
        fail("SkyClouds::size must be in [0, 1]");
    if (!in(c.groups, 0, 1))
        fail("SkyClouds::groups must be in [0, 1]");
    if (!in(c.streets, 0, 1))
        fail("SkyClouds::streets must be in [0, 1]");
    if (!in(c.rolls, 0, 1))
        fail("SkyClouds::rolls must be in [0, 1]");
    if (!in(c.ragged, 0, 1))
        fail("SkyClouds::ragged must be in [0, 1]");
    if (!in(c.shear, 0, 2))
        fail("SkyClouds::shear must be in [0, 2]");
    if (!in(c.rain, 0, 300))
        fail("SkyClouds::rain must be in [0, 300] millimetres an hour");
    if (!in(c.snow, 0, 1))
        fail("SkyClouds::snow must be in [0, 1]");
    if (!in(c.wind.x, -200, 200) || !in(c.wind.y, -200, 200))
        fail("SkyClouds::wind must be within 200 metres a second");
    if (!in(c.ceiling, 3000, 18000))
        fail("SkyClouds::ceiling must be in [3000, 18000] metres");
    for (const auto& storm : c.storms) {
        if (!(std::abs(storm.x) <= 1e9) || !(std::abs(storm.z) <= 1e9))
            fail("SkyStorm::x and z must be metres within 1000000000 of zero");
        if (!in(storm.radius, 0, 20000))
            fail("SkyStorm::radius must be in [0, 20000] metres");
        if (!in(storm.age, 0, 1))
            fail("SkyStorm::age must be in [0, 1]");
        if (!in(storm.anvil, 0, 200000))
            fail("SkyStorm::anvil must be in [0, 200000] metres");
        if (!in(storm.rain, 0, 300))
            fail("SkyStorm::rain must be in [0, 300] millimetres an hour");
        if (!in(storm.flashes, 0, 30))
            fail("SkyStorm::flashes must be in [0, 30] a minute");
    }
    validateSkyHighClouds(s.highClouds);
    validateSkyLook(s.look);
    validateLightningLook(s.lightning);
}

namespace detail {
inline SkyBall skyBall(const SkyAir& a) { return {a.planetRadius / 1000., a.thickness / 1000.}; }
// Kilometres above the sea, as the shaders clamp it.
inline double skyHeight(const SkyAir& a, double y) {
    return std::max((double(y) - a.seaLevel) / 1000, .0005);
}
// What the shaders and the light of the sun take from the settings.
inline AirNumbers airNumbers(const SkyAir& a) {
    AirNumbers n;
    n.molecules *= glm::dvec3(a.color) * double(a.density);
    const double loss = render::detail::hazeLoss(a.visibility / 1000.);
    n.hazeLoss = loss * hazeWaves(a.hazeSlope);
    n.haze = n.hazeLoss * glm::dvec3(a.hazeColor);
    n.hazeHeight = a.hazeHeight / 1000.;
    if (a.hazeTop > 0)
        n.hazeTop = a.hazeTop / 1000., n.hazeEdge = 1 / std::max(.05, .3 * n.hazeTop);
    n.hazeAbove = loss > 0 ? std::min(1., .004 / loss) : 0;
    n.dust = .0006 * a.highDust;
    n.ozone *= double(a.ozone);
    n.shape = hazeShape(a.hazeSize);
    n.ground = a.ground;
    n.radius = a.planetRadius / 1000., n.top = a.thickness / 1000.;
    return n;
}
// Above the air, at the three wavelengths and in the unit of OpenSky::sunlight.
inline glm::dvec3 sunWaves(const OpenSky& s) {
    return skyWaves(glm::dvec3(s.sunColor) * skyColour(glm::dvec3(1))) * double(s.sunlight);
}
inline glm::dvec3 moonIlluminance(const OpenSky& s) {
    const double angle = std::acos(std::clamp(-double(glm::dot(glm::normalize(s.sun), glm::normalize(s.moon))), -1., 1.));
    return sunWaves(s) * moonWaves * tintWaves(s.moonColor) * (double(s.moonlight) * moonShare * moonPhase(angle));
}
// Where the taste of a game goes in: the rows that make the colours of the scene from the light at the three
// wavelengths. Every pass and the light of sun and moon use the same ones, so all of them agree. `own` is for what
// keeps its colour at night: discs, stars and lightning.
struct SkyColours {
    SkyRows sky{}, own{};
    double night = 0; // 0 by day and in dusk, 1 when its last colours are gone.
    double soft = 0;  // Where stronger colours bend before a channel runs out. See skyColour.
};
inline SkyColours skyColours(const OpenSky& s, double h) {
    SkyColours c;
    const auto& look = s.look;
    const double up = double(glm::normalize(s.sun).y) - skyBall(s.air).horizon(h); // Beside the horizon that is seen from there.
    const auto ease = [](double from, double to, double v) { v = std::clamp((v - from) / (to - from), 0., 1.); return v * v * (3 - 2 * v); };
    c.night = ease(-.10, -.23, up);
    const double strong = double(look.saturation) * (1 + (double(look.dusk) - 1) * ease(.1, 0, up) * (1 - c.night));
    c.soft = strong > 1 ? .6 * (1 - 1 / strong) : 0;
    const glm::dvec3 grey = skyLuma.x * skyRows[0] + skyLuma.y * skyRows[1] + skyLuma.z * skyRows[2];
    const double eye = double(look.nightVision) * c.night;
    for (std::size_t i = 0; i < 3; ++i) {
        c.own[i] = grey * (1 - strong) + skyRows[i] * strong;
        const double tint = 1 + (double(look.nightColor[int(i)]) - 1) * c.night;
        c.sky[i] = (c.own[i] * (1 - eye) + nightEye * (nightBlue[int(i)] * eye)) * tint;
    }
    return c;
}
} // namespace detail

// The light of the sun, or of the moon once the sun is gone, at a world height in metres. The sun fades to nothing as
// it sets, and only then the moon comes up from nothing. gpu::Pipeline puts this into the Lighting of each view.
[[nodiscard]] inline SkyLight openSkyLight(const OpenSky& sky, float y) {
    const double h = detail::skyHeight(sky.air, y);
    const glm::vec3 sun = glm::normalize(sky.sun), moon = glm::normalize(sky.moon);
    const auto air = detail::airNumbers(sky.air);
    const double radius = detail::sunRadius * sky.sunSize, low = detail::skyBall(sky.air).horizon(h);
    const auto [rows, own, night, soft] = detail::skyColours(sky, h);
    if (double(sun.y) - low > -radius)
        return {sun, glm::vec3(detail::skyColour(detail::sunWaves(sky) * detail::airBeam(air, h, sun.y, radius), rows, soft)), false};
    // Five degrees later the sky no longer outshines it.
    const double t = std::clamp((low - radius - sun.y) / .087, 0., 1.);
    const auto light = detail::skyColour(detail::moonIlluminance(sky) * (t * t * (3 - 2 * t)) *
                                         detail::airBeam(air, h, moon.y, detail::moonRadius * sky.moonSize), rows, soft);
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
    const double moonShift = .9508 + .0518 * c(135.0 + 477198.87 * t) + .0095 * c(259.3 - 413335.36 * t) + .0078 * c(235.7 + 890534.22 * t) +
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
        shown += detail::skyLift(shown); // Half a degree at the horizon.
        const glm::dvec2 flatly(glm::dot(d, east), glm::dot(d, north));
        const double length = glm::length(flatly), across = std::cos(shown * rad) / std::max(1e-12, length);
        return glm::vec3(glm::normalize(sceneEast * (flatly.x * across) + sceneNorth * (flatly.y * across) + glm::dvec3(0, std::sin(shown * rad), 0)));
    };
    SkyBodies b;
    b.sun = seen(sun, 0);
    b.moon = seen(moon, moonShift);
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
} // namespace engine::render
