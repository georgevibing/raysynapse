#pragma once
// Physically based open sky: sun, moon, stars, atmosphere and clouds, their positions for a date and place, and the
// direct light at a given height. Requires only GLM and no graphics device. Drawn through gpu::Effects::openSky. See
// docs/open-sky.md.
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

namespace raysynapse::render {
// Quality tier. Every tier draws the same sky and lights the scene with it.
//   low: clouds per view at 1/8 of its resolution per axis, with long steps
//   medium: clouds per view at 1/4 of its resolution per axis
//   high: finer cloud detail and lighting
enum class SkyTier { off, low, medium, high };

// Atmosphere. The defaults describe a clear day on Earth. All lengths are in metres.
struct SkyAir {
    float density = 1;            // Density of the molecules (Rayleigh scattering). 1 is Earth. [0, 20].
    glm::vec3 color{1};           // Scales molecular scattering per channel. [0, 8] each.
    // Meteorological visibility in metres. 20 km is hazy, 80 km a clear day after rain, 200 km high-mountain air.
    // [20, 1e7].
    float visibility = 80000;
    float hazeHeight = 1200;      // Scale height of the haze, metres. [10, 20000].
    float hazeTop = 0;            // Top of the haze layer above sea level, metres. 0: unbounded. [0, 30000].
    // Droplet diameter of the haze in micrometres. Larger droplets scatter more strongly forward and brighten land
    // below a low sun. .1 is smoke, .4 clean continental air, 1 to 2 sea spray and dust, 10 fog. [.05, 50].
    float hazeSize = .4f;
    float hazeSlope = 1.3f;       // Angstrom exponent of the haze extinction. 1.3 over land, near 0 for sea spray and dust. [0, 4].
    glm::vec3 hazeColor{.94f};    // Single-scattering albedo of the haze. [0, 1] each.
    float highDust = 1;           // Stratospheric aerosol at 20 km. 1 is typical, 20 after a major eruption. [0, 200].
    float ozone = 1;              // Ozone column. Its absorption keeps twilight blue. 1 is Earth. [0, 20].
    glm::vec3 ground{.15f, .15f, .13f}; // Albedo of the land below the horizon. [0, 1] each.
    float seaLevel = 0;           // World Y of sea level, where the air is densest.
    float planetRadius = 6.36e6f; // From the centre of the planet to sea level. [1e5, 1e8].
    float thickness = 1e5f;       // From sea level to the top of the atmosphere. [1e4, 1e6].
    bool operator==(const SkyAir&) const = default;
};

// A placed storm: a cumulonimbus tower up to SkyClouds::ceiling with an anvil that spreads downwind, and younger towers
// behind it. Advect it with the cloud drift, otherwise it moves relative to the other clouds.
struct SkyStorm {
    double x = 0, z = 0;    // World position of its centre, metres.
    float radius = 0;       // Metres. 0: no storm. Typically 3000 to 8000. [0, 20000].
    float age = .5f;        // Life cycle, in nature one to three hours: 0 starts, .3 to .7 mature, 1 dissolved. [0, 1].
    float anvil = 40000;    // Final length of the anvil, metres. [0, 200000].
    float rain = 40;        // Rain rate below it, mm/h. [0, 300].
    float flashes = 0;      // Lightning flashes per minute, for all storms together at most mostFlashes. [0, 60].
    bool operator==(const SkyStorm&) const = default;
};
// Clouds of the lower atmosphere. None by default. Raise `cover` for fair-weather clouds. All fields can be animated:
// the clouds then grow, dissolve or close in place.
struct SkyClouds {
    float cover = 0;        // Fraction of the ground below cloud. 0 draws none, .3 is fair weather, 1 is overcast. [0, 1].
    float heaps = 1;        // 1: separate cumulus clouds. 0: a stratiform layer. Values between combine both. [0, 1].
    float height = 1500;    // Height of the flat cloud base above sea level, metres. [100, 15000].
    float thickness = 1200; // Base to highest tops, metres. 300: small fair-weather clouds, 4000: towering cumulus. A layer with gaps is at most 1200. [50, 15000].
    float density = 1;      // Extinction relative to ordinary cloud. [0, 10].
    float size = .5f;       // 0: many small clouds, 1: few wide ones. [0, 1].
    float groups = .7f;     // Clustering, which leaves wide gaps between groups. [0, 1].
    float streets = .35f;   // Alignment into streets along the wind. [0, 1].
    float rolls = 0;        // Pattern of a layer: 0 cells, 1 long rolls along the wind. [0, 1].
    float ragged = .5f;     // Raggedness of dissolving edges. [0, 1].
    float shear = .25f;     // Horizontal offset of a tower along the wind per metre of height. [0, 2].
    float rain = 0;         // Peak rate below a thick layer and the widest clouds, mm/h. Less below small clouds. [0, 300].
    float snow = 0;         // Fraction of the precipitation that is snow, also below storms. [0, 1].
    // Wind at cloud height, m/s. Orients streets, sheared towers and anvils. It does not move the clouds: see
    // OpenSky::driftX and driftZ.
    glm::vec2 wind{6, 2};
    float ceiling = 11500;  // Top of storms above sea level, where anvils spread, metres. [3000, 18000].
    std::uint32_t seed = 7; // Selects another sky with the same statistics.
    std::array<SkyStorm, 4> storms{};
    [[nodiscard]] bool any() const {
        return cover > 0 || std::ranges::any_of(storms, [](const SkyStorm& s) { return s.radius > 0; });
    }
    bool operator==(const SkyClouds&) const = default;
};

// Progress of a cloud transition, written by blend(). The renderer uses it to prepare the target clouds in advance and
// to interpolate over the transition. Active while `share` is below 1 and the clouds equal the blend of both.
struct SkyChange {
    SkyClouds from{}, to{};
    float share = 1;
    bool operator==(const SkyChange&) const = default;
};

// Complete sky state, set once per frame. The view, the sun or moon light, ambient light, reflections and aerial
// perspective derive from it. Set `tier` to draw it.
struct OpenSky {
    SkyTier tier = SkyTier::off;
    glm::vec3 sun{.45f, .8f, .4f};     // Direction toward the sun. Any nonzero length. May point below the horizon.
    float sunlight = 4;                // Sunlight above the atmosphere, in the unit of gpu::Lighting::radiance. [0, 1e6].
    glm::vec3 sunColor{1};             // Scales the sunlight per channel. [0, 8] each.
    glm::vec3 moon{-.45f, -.8f, -.4f}; // Direction toward the moon. Its phase follows from sun and moon.
    float moonlight = 1;               // 1 is the natural ratio to sunlight, about 1 / 400000. Raise it for visibility at night. [0, 1e6].
    glm::vec3 moonColor{1};            // Scales the moonlight per channel. [0, 8] each.
    float sunSize = 1, moonSize = 1;   // Angular size of the discs relative to those seen from Earth. [0.1, 40].
    float stars = 1;                   // Brightness of the stars. 0 draws none. [0, 1e6].
    glm::vec3 pole{0, .7f, -.7f};      // Rotation axis of the star field. Any nonzero length.
    float starTurn = 0;                // Rotation around the pole, radians.
    float shootingStars = 0;           // Meteors per hour on a dark night, one at a time. [0, 900].
    double time = 0;                   // Time in seconds, precise over months. Animates the cloud shapes.
    // Accumulated displacement of the clouds toward world X and Z, metres. Under constant wind this is speed times
    // time. Integrate it per frame when the wind changes to keep it continuous. Subtract any shift of the scene origin.
    double driftX = 0, driftZ = 0;
    SkyAir air{};
    SkyClouds clouds{};
    SkyHighClouds highClouds{};
    SkyLook look{};                    // Artistic adjustments. The defaults are physically based.
    LightningLook lightning{};         // Applies to the storms in `clouds`.
    SkyChange change{};                // Written by blend().
    bool operator==(const OpenSky&) const = default;
    [[nodiscard]] bool enabled() const { return tier != SkyTier::off; }
};

// Direct light from the brighter of sun and moon.
struct SkyLight {
    glm::vec3 direction{0, 1, 0}; // Unit vector toward the light. For gpu::Lighting::direction.
    glm::vec3 radiance{0};        // On a surface facing it, in the unit of OpenSky::sunlight. For gpu::Lighting::radiance.
    bool moon = false;            // True when the moon is the source.
};

// Geographic position and its orientation in the scene.
struct SkyPlace {
    double latitude = 47, longitude = 8; // Degrees, north and east positive.
    glm::vec3 north{0, 0, -1};           // Horizontal direction of north in the scene.
};
// Universal Time. `hour` is unrestricted: 25.5 is 01:30 on the next day.
struct SkyTime {
    int year = 2026, month = 6, day = 21;
    double hour = 12;
};
// Positions of sun, moon and stars. See placeSky.
struct SkyBodies {
    glm::vec3 sun{0, 1, 0}, moon{0, -1, 0}; // Unit apparent directions, including atmospheric refraction.
    glm::vec3 pole{0, 1, 0};                // Rotation axis of the star field.
    float starTurn = 0;                     // Radians.
    float moonLit = 0;                      // Illuminated fraction of the lunar disc, 0 to 1.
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
    if (!in(s.shootingStars, 0, 900))
        fail("OpenSky::shootingStars must be in [0, 900]");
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
    double flashes = 0;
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
        if (!in(storm.flashes, 0, mostFlashes))
            fail("SkyStorm::flashes must be in [0, 60] a minute, one a second");
        flashes += storm.radius > 0 ? storm.flashes : 0;
    }
    if (flashes > mostFlashes * 1.00001) // Allows for rounding of a blend.
        fail("SkyStorm::flashes of all storms together must be at most 60 a minute, one a second");
    validateSkyHighClouds(s.highClouds);
    validateSkyLook(s.look);
    validateLightningLook(s.lightning);
}

namespace detail {
inline SkyBall skyBall(const SkyAir& a) { return {a.planetRadius / 1000., a.thickness / 1000.}; }
// Height above sea level in kilometres, clamped as in the shaders.
inline double skyHeight(const SkyAir& a, double y) {
    return std::max((double(y) - a.seaLevel) / 1000, .0005);
}
// Atmosphere coefficients shared by the shaders and the sunlight.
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
// Sunlight above the atmosphere at the three wavelengths, in the unit of OpenSky::sunlight.
inline glm::dvec3 sunWaves(const OpenSky& s) {
    return skyWaves(glm::dvec3(s.sunColor) * skyColour(glm::dvec3(1))) * double(s.sunlight);
}
inline glm::dvec3 moonIlluminance(const OpenSky& s) {
    const double angle = std::acos(std::clamp(-double(glm::dot(glm::normalize(s.sun), glm::normalize(s.moon))), -1., 1.));
    return sunWaves(s) * moonWaves * tintWaves(s.moonColor) * (double(s.moonlight) * moonShare * moonPhase(angle));
}
// Conversion from the three wavelengths to linear sRGB including SkyLook. All passes and the sun and moon light share
// it, so they stay consistent. `own` applies to sources that keep their colour at night: discs, stars and lightning.
struct SkyColours {
    SkyRows sky{}, own{};
    double night = 0; // 0 by day and in twilight, 1 after twilight.
    double soft = 0;  // Start of the gamut compression for raised saturation. See skyColour.
};
inline SkyColours skyColours(const OpenSky& s, double h) {
    SkyColours c;
    const auto& look = s.look;
    const double up = double(glm::normalize(s.sun).y) - skyBall(s.air).horizon(h); // Above the visible horizon.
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

// Light of the sun, or of the moon after sunset, at a world height in metres. Sunlight fades to zero at the horizon
// before moonlight fades in, so the light is continuous. gpu::Pipeline copies it into the Lighting of each view.
[[nodiscard]] inline SkyLight openSkyLight(const OpenSky& sky, float y) {
    const double h = detail::skyHeight(sky.air, y);
    const glm::vec3 sun = glm::normalize(sky.sun), moon = glm::normalize(sky.moon);
    const auto air = detail::airNumbers(sky.air);
    const double radius = detail::sunRadius * sky.sunSize, low = detail::skyBall(sky.air).horizon(h);
    const auto [rows, own, night, soft] = detail::skyColours(sky, h);
    if (double(sun.y) - low > -radius)
        return {sun, glm::vec3(detail::skyColour(detail::sunWaves(sky) * detail::airBeam(air, h, sun.y, radius), rows, soft)), false};
    // Moonlight reaches full strength 5 degrees after sunset, when twilight no longer dominates.
    const double t = std::clamp((low - radius - sun.y) / .087, 0., 1.);
    const auto light = detail::skyColour(detail::moonIlluminance(sky) * (t * t * (3 - 2 * t)) *
                                         detail::airBeam(air, h, moon.y, detail::moonRadius * sky.moonSize), rows, soft);
    return {moon, glm::vec3(light), true};
}

// Positions of sun, moon and stars for a geographic position and time. Accurate to about 0.01 degrees for the sun and
// 0.3 degrees for the moon from 1950 to 2050. After the low-precision formulas of the Astronomical Almanac.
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
    // Days since J2000.0 (noon of 1 January 2000), from the Gregorian calendar.
    const long long y = time.month > 2 ? time.year : time.year - 1LL, m = (time.month + 9) % 12;
    const long long era = (y >= 0 ? y : y - 399) / 400, year = y - era * 400, day = (153 * m + 2) / 5 + time.day - 1;
    const long long civil = era * 146097 + year * 365 + year / 4 - year / 100 + day - 719468; // Days since 1970-01-01.
    const double days = double(civil) - 10957.5 + time.hour / 24, century = days / 36525;
    const auto s = [&](double degrees) { return std::sin(std::fmod(degrees, 360.) * rad); };
    const auto c = [&](double degrees) { return std::cos(std::fmod(degrees, 360.) * rad); };
    // Equatorial coordinates, x toward the vernal equinox.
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
                        .0028 * c(269.9 + 954397.74 * t); // Horizontal parallax of the moon, degrees.
    // Sidereal time, then the local axes in equatorial coordinates.
    const double turn = 15 * std::fmod(18.697374558 + 24.06570982441908 * days, 24.) + place.longitude;
    const glm::dvec3 up{c(place.latitude) * c(turn), c(place.latitude) * s(turn), s(place.latitude)};
    const glm::dvec3 north{-s(place.latitude) * c(turn), -s(place.latitude) * s(turn), c(place.latitude)};
    const glm::dvec3 east{-s(turn), c(turn), 0};
    const glm::dvec3 sceneNorth = glm::normalize(flat), sceneEast{-sceneNorth.z, 0, sceneNorth.x};
    const auto seen = [&](glm::dvec3 d, double parallax) {
        const double height = std::asin(std::clamp(glm::dot(d, up), -1., 1.)) / rad;
        double shown = height - parallax * std::cos(height * rad);
        shown += detail::skyLift(shown); // Refraction, about half a degree at the horizon.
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
// Writes the positions into a sky.
inline void placeSky(OpenSky& sky, const SkyPlace& place, const SkyTime& time) {
    const auto b = placeSky(place, time);
    sky.sun = b.sun, sky.moon = b.moon, sky.pole = b.pole, sky.starTurn = b.starTurn;
}
} // namespace raysynapse::render
