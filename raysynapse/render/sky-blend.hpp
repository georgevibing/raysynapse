#pragma once
// Interpolation between two open skies for changes of weather, time of day or look. See docs/open-sky.md.
#include "open-sky.hpp"

namespace raysynapse::render {
namespace detail {
inline float mixed(double a, double b, double t) { return float(a * (1 - t) + b * t); }
inline glm::vec3 mixed(glm::vec3 a, glm::vec3 b, double t) { return {mixed(a.x, b.x, t), mixed(a.y, b.y, t), mixed(a.z, b.z, t)}; }
// Geometric interpolation for intensities of faint light, perceptually even.
inline float mixedRatio(double a, double b, double t) { return a > 0 && b > 0 ? float(a * std::pow(b / a, t)) : mixed(a, b, t); }
// Weight of the second sky in the mix. Parameters of a component that is absent in one sky follow the other.
inline double shareOf(double a, double b, double t) {
    const double all = a * (1 - t) + b * t;
    return all > 0 ? b * t / all : t;
}
// Spherical interpolation along the shorter arc. Opposite directions pass through the zenith.
inline glm::vec3 mixedWay(glm::vec3 from, glm::vec3 to, double t) {
    const glm::dvec3 a = glm::normalize(glm::dvec3(from)), b = glm::normalize(glm::dvec3(to));
    if (a == b)
        return glm::vec3(a);
    const double c = glm::dot(a, b);
    glm::dvec3 side = b - a * c;
    if (glm::length(side) < 1e-5 && c < 0) {
        const glm::dvec3 up = std::abs(a.y) < .999 ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, -1);
        side = up - a * glm::dot(a, up);
    }
    const double angle = std::atan2(glm::length(glm::cross(a, b)), c) * t, length = glm::length(side);
    return length > 0 ? glm::vec3(a * std::cos(angle) + side * (std::sin(angle) / length)) : glm::vec3(a);
}
// Crossfade through zero for properties that cannot be interpolated.
struct SkyTurn {
    bool second; // True in the second half.
    double much; // Amount of the active one: 1 at both ends, 0 in the middle.
};
inline SkyTurn turnOver(double t) { return {t >= .5, std::abs(1 - 2 * t)}; }

inline SkyStorm blendStorm(const SkyStorm& a, const SkyStorm& b, double t, bool apart) {
    const bool first = a.radius > 0, second = b.radius > 0;
    if (!first && !second)
        return b;
    if (first && second && !apart && std::hypot(a.x - b.x, a.z - b.z) <= std::max(a.radius, b.radius)) {
        SkyStorm s;
        s.x = a.x * (1 - t) + b.x * t, s.z = a.z * (1 - t) + b.z * t;
        s.radius = mixed(a.radius, b.radius, t), s.age = mixed(a.age, b.age, t), s.anvil = mixed(a.anvil, b.anvil, t);
        s.rain = mixed(a.rain, b.rain, t), s.flashes = mixed(a.flashes, b.flashes, t);
        return s;
    }
    // Independent storms grow or decay on their own. If one replaces another, or the cloud seeds differ, each takes
    // half of the transition.
    const bool halves = apart || (first && second), dies = halves ? t < .5 : first;
    SkyStorm s = dies ? a : b;
    if (s.radius <= 0)
        return s;
    const double there = halves ? turnOver(t).much : first ? 1 - t : t;
    if (dies) {
        s.age = mixed(1, a.age, there);
    } else {
        s.age = float(b.age * there); // Young storms already have a base, so scale the radius as well.
        s.radius = float(b.radius * std::min(1., 3 * there) * std::min(1., 3 * there) * (3 - 2 * std::min(1., 3 * there)));
    }
    s.flashes = float(s.flashes * there);
    return s;
}

inline SkyClouds blendClouds(const SkyClouds& a, const SkyClouds& b, double t) {
    if (a == b)
        return a;
    const auto there = [](const SkyClouds& c) {
        return std::ranges::any_of(c.storms, [](const SkyStorm& s) { return s.radius > 0; }) ? 1.f : c.cover;
    };
    const auto wet = [&](const SkyClouds& c) {
        float most = c.cover > 0 ? c.rain : 0;
        for (const auto& s : c.storms)
            most = s.radius > 0 ? std::max(most, s.rain) : most;
        return most;
    };
    const bool apart = a.seed != b.seed && a.any() && b.any();
    const auto turn = turnOver(t);
    const double w = apart ? double(turn.second) : shareOf(there(a), there(b), t), snow = apart ? w : shareOf(wet(a), wet(b), t);
    SkyClouds c;
    c.seed = (apart ? turn.second : b.any()) ? b.seed : a.seed;
    c.cover = apart ? float((turn.second ? b : a).cover * turn.much) : mixed(a.cover, b.cover, t);
    c.heaps = mixed(a.heaps, b.heaps, w), c.height = mixed(a.height, b.height, w), c.thickness = mixed(a.thickness, b.thickness, w);
    c.density = mixed(a.density, b.density, w), c.size = mixed(a.size, b.size, w), c.groups = mixed(a.groups, b.groups, w);
    c.streets = mixed(a.streets, b.streets, w), c.rolls = mixed(a.rolls, b.rolls, w), c.ragged = mixed(a.ragged, b.ragged, w);
    c.shear = mixed(a.shear, b.shear, w), c.ceiling = mixed(a.ceiling, b.ceiling, w);
    c.wind = {mixed(a.wind.x, b.wind.x, w), mixed(a.wind.y, b.wind.y, w)};
    const double root = mixed(a.cover > 0 ? std::sqrt(a.rain) : 0, b.cover > 0 ? std::sqrt(b.rain) : 0, apart ? w : double(t)); // Square root for a perceptually even change of rain.
    c.rain = std::min(300.f, float(root * root));
    c.snow = mixed(a.snow, b.snow, snow);
    for (std::size_t i = 0; i < c.storms.size(); ++i)
        c.storms[i] = blendStorm(a.storms[i], b.storms[i], t, apart);
    return c;
}

inline SkyHighClouds blendHighClouds(const SkyHighClouds& a, const SkyHighClouds& b, double t) {
    if (a == b)
        return a;
    const bool alike = a.trailLength == b.trailLength && a.tufts == b.tufts && a.direction == b.direction && a.seed == b.seed;
    const bool apart = !alike && a.any() && b.any();
    const auto turn = turnOver(t);
    const auto& made = (apart ? turn.second : b.any()) ? b : a;
    const double k = apart ? double(turn.second) : t, much = apart ? turn.much : 1;
    SkyHighClouds c;
    c.trailLength = made.trailLength, c.tufts = made.tufts, c.direction = made.direction, c.seed = made.seed;
    const double ice = shareOf(a.cirrus, b.cirrus, k), lumps = shareOf(a.ripples, b.ripples, k);
    const double middle = shareOf(a.ripples * a.ripplesDensity + a.sheet, b.ripples * b.ripplesDensity + b.sheet, k);
    c.cirrus = float(mixed(a.cirrus, b.cirrus, k) * much), c.veil = float(mixed(a.veil, b.veil, k) * much);
    c.ripples = float(mixed(a.ripples, b.ripples, k) * much), c.sheet = float(mixed(a.sheet, b.sheet, k) * much);
    c.cirrusHeight = mixed(a.cirrusHeight, b.cirrusHeight, ice), c.cirrusThickness = mixed(a.cirrusThickness, b.cirrusThickness, ice);
    c.cirrusDensity = mixed(a.cirrusDensity, b.cirrusDensity, ice);
    c.crystals = mixed(a.crystals, b.crystals, shareOf(a.cirrus + a.veil, b.cirrus + b.veil, k));
    c.ripplesHeight = mixed(a.ripplesHeight, b.ripplesHeight, middle), c.ripplesThickness = mixed(a.ripplesThickness, b.ripplesThickness, middle);
    c.ripplesDensity = mixed(a.ripplesDensity, b.ripplesDensity, lumps), c.ripplesSize = mixed(a.ripplesSize, b.ripplesSize, lumps);
    c.rows = mixed(a.rows, b.rows, lumps), c.droplets = mixed(a.droplets, b.droplets, middle);
    for (std::size_t i = 0; i < c.trails.size(); ++i) {
        const auto &x = a.trails[i], &y = b.trails[i];
        const auto shown = [](const SkyTrail& s) { return s.density > 0 && s.from != s.to; };
        if (x.from == y.from && x.to == y.to) {
            c.trails[i] = {x.from, x.to, mixed(x.age, y.age, k), float(mixed(x.density, y.density, k) * much)};
        } else if (shown(x) && shown(y)) {
            c.trails[i] = turn.second ? y : x;
            c.trails[i].density *= float(turn.much);
        } else {
            c.trails[i] = shown(x) ? x : y;
            c.trails[i].density *= float((shown(x) ? 1 - k : k) * much);
        }
    }
    return c;
}

inline SkyAir blendAir(const SkyAir& a, const SkyAir& b, double t) {
    if (a == b)
        return a;
    SkyAir c;
    const double thick = 1 / double(a.visibility), other = 1 / double(b.visibility), w = shareOf(thick, other, t);
    c.visibility = std::clamp(float(1 / (thick * (1 - t) + other * t)), 20.f, 1e7f);
    c.hazeHeight = mixed(a.hazeHeight, b.hazeHeight, w), c.hazeSize = mixedRatio(a.hazeSize, b.hazeSize, w);
    c.hazeSlope = mixed(a.hazeSlope, b.hazeSlope, w), c.hazeColor = mixed(a.hazeColor, b.hazeColor, w);
    // A hazeTop of 0 means unbounded, so interpolate its inverse.
    const double end = mixed(a.hazeTop > 0 ? 1 / a.hazeTop : 0, b.hazeTop > 0 ? 1 / b.hazeTop : 0, t);
    c.hazeTop = end > 1 / 30000. ? float(1 / end) : 0;
    c.density = mixed(a.density, b.density, t), c.color = mixed(a.color, b.color, t);
    c.highDust = mixed(a.highDust, b.highDust, t), c.ozone = mixed(a.ozone, b.ozone, t), c.ground = mixed(a.ground, b.ground, t);
    c.seaLevel = mixed(a.seaLevel, b.seaLevel, t), c.planetRadius = mixed(a.planetRadius, b.planetRadius, t), c.thickness = mixed(a.thickness, b.thickness, t);
    return c;
}

inline SkyLook blendLook(const SkyLook& a, const SkyLook& b, double t) {
    SkyLook c;
    c.saturation = mixed(a.saturation, b.saturation, t), c.dusk = mixed(a.dusk, b.dusk, t), c.horizonGlow = mixed(a.horizonGlow, b.horizonGlow, t);
    c.nightColor = mixed(a.nightColor, b.nightColor, t), c.nightVision = mixed(a.nightVision, b.nightVision, t);
    c.nightLight = mixedRatio(a.nightLight, b.nightLight, t), c.galaxy = mixedRatio(a.galaxy, b.galaxy, t), c.twinkle = mixed(a.twinkle, b.twinkle, t);
    c.faintStars = mixed(a.faintStars, b.faintStars, t), c.starSize = mixed(a.starSize, b.starSize, t), c.starGlow = mixed(a.starGlow, b.starGlow, t);
    c.starColor = mixed(a.starColor, b.starColor, t), c.galaxyColor = mixed(a.galaxyColor, b.galaxyColor, t);
    c.galaxyContrast = mixed(a.galaxyContrast, b.galaxyContrast, t), c.nebulae = mixed(a.nebulae, b.nebulae, t);
    c.aureole = mixed(a.aureole, b.aureole, t), c.sunEdge = mixed(a.sunEdge, b.sunEdge, t);
    c.airTint = mixed(a.airTint, b.airTint, t), c.airReach = float(1 / ((1 - t) / a.airReach + t / b.airReach));
    c.cloudColor = mixed(a.cloudColor, b.cloudColor, t), c.cloudShade = mixed(a.cloudShade, b.cloudShade, t);
    c.cloudContrast = mixed(a.cloudContrast, b.cloudContrast, t), c.silver = mixed(a.silver, b.silver, t);
    c.halo = mixed(a.halo, b.halo, t), c.rainbow = mixed(a.rainbow, b.rainbow, t);
    return c;
}

inline LightningLook blendLightning(const LightningLook& a, const LightningLook& b, double t) {
    LightningLook c;
    c.color = mixed(a.color, b.color, t), c.strength = mixed(a.strength, b.strength, t);
    c.bolts = mixed(a.bolts, b.bolts, t), c.crawlers = mixed(a.crawlers, b.crawlers, t), c.forks = mixed(a.forks, b.forks, t);
    c.line = mixed(a.line, b.line, t), c.width = mixedRatio(a.width, b.width, t), c.glow = mixed(a.glow, b.glow, t);
    c.branches = mixed(a.branches, b.branches, t), c.reach = mixed(a.reach, b.reach, t), c.crooked = mixed(a.crooked, b.crooked, t);
    c.clouds = mixed(a.clouds, b.clouds, t), c.rain = mixed(a.rain, b.rain, t), c.ground = mixed(a.ground, b.ground, t);
    c.duration = mixed(a.duration, b.duration, t), c.flicker = a.flicker && b.flicker;
    return c;
}
} // namespace detail

// Continuous interpolation between two skies for t in [0, 1]. Tier, time and drift are those of `a`.
// - Physical quantities: haze by extinction instead of visibility, wind as a vector, rain by square root, faint light
//   geometrically. Sun, moon, pole and star rotation follow the shorter arc.
// - A component that is absent on one side takes its shape from the other.
// - Clouds with different `seed` values cannot be interpolated. If both skies have clouds, the first set dissolves in
//   the first half and the second grows in the other. Equal seeds interpolate directly. The same applies to the seed,
//   trailLength, tufts and direction of high clouds.
// - Storms are matched by index. Two that are closer than the larger of their radii are interpolated. Otherwise one
//   decays by age and the other grows. If both exist, the first has gone at the midpoint.
// - Lightning flicker is enabled only if both skies enable it, for the safety of photosensitive players.
[[nodiscard]] inline OpenSky blend(const OpenSky& a, const OpenSky& b, float t) {
    if (!(t >= 0 && t <= 1))
        throw std::invalid_argument("render::blend needs a share in [0, 1]");
    validateOpenSky(a);
    validateOpenSky(b);
    if (t == 0)
        return a;
    OpenSky s = b;
    s.tier = a.tier, s.time = a.time, s.driftX = a.driftX, s.driftZ = a.driftZ, s.change = {};
    if (t == 1)
        return s;
    s.sun = detail::mixedWay(a.sun, b.sun, t), s.moon = detail::mixedWay(a.moon, b.moon, t), s.pole = detail::mixedWay(a.pole, b.pole, t);
    s.sunlight = detail::mixed(a.sunlight, b.sunlight, t), s.sunColor = detail::mixed(a.sunColor, b.sunColor, t);
    s.moonlight = detail::mixedRatio(a.moonlight, b.moonlight, t), s.moonColor = detail::mixed(a.moonColor, b.moonColor, t);
    s.sunSize = detail::mixedRatio(a.sunSize, b.sunSize, t), s.moonSize = detail::mixedRatio(a.moonSize, b.moonSize, t);
    s.stars = detail::mixedRatio(a.stars, b.stars, t), s.shootingStars = detail::mixed(a.shootingStars, b.shootingStars, t);
    s.starTurn = float(a.starTurn + std::remainder(double(b.starTurn) - a.starTurn, 2 * detail::skyPi) * t);
    s.air = detail::blendAir(a.air, b.air, t);
    s.clouds = detail::blendClouds(a.clouds, b.clouds, t);
    if (!(a.clouds == b.clouds))
        s.change = {a.clouds, b.clouds, t};
    s.highClouds = detail::blendHighClouds(a.highClouds, b.highClouds, t);
    s.look = detail::blendLook(a.look, b.look, t);
    s.lightning = detail::blendLightning(a.lightning, b.lightning, t);
    return s;
}
} // namespace raysynapse::render
