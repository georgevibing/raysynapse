#pragma once
// Device side of render::Weather: its appearance, the state that Pipeline reports and the constants that every
// backend uploads. GPU-free, so the portable tests check them. See docs/rain-and-snow.md.
#include "fog.hpp"
#include "ranges.hpp"
#include "../render/open-sky.hpp"
#include "../render/weather-state.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::gpu {
// Appearance of Effects::weather. Does not affect the weather itself.
struct WeatherLook {
    float brightness = 1;  // Brightness of drops and flakes near the camera. 1 is physical. Not negative.
    float veil = 2;        // Visibility of rain within 50 metres, relative to real rain. 1 is physical, which is faint up to 20 mm/h. Higher values correspond to larger drops. Distant rain follows the configured visibility. Does not affect snow. Not negative.
    float shutter = .02f;  // Exposure time of a streak in seconds. Higher is longer and fainter. Flakes use .4 of it. [0.0005, 0.1].
    float detail = 1;      // Fraction of the near drops drawn, each for more of them. 0 draws rain as a medium only. [0, 1].
    bool splashes = true;  // Splashes where drops land.
    bool operator==(const WeatherLook&) const = default;
};

// State of Effects::weather in the last submitted view.
struct WeatherState {
    render::WeatherNumbers numbers{}; // Values derived from Effects::weather. See render::weather::derive.
    unsigned drops = 0;               // Simulated streaks or flakes, and those with a splash.
    bool sheltered = false;           // A shelter map was available.
    std::string reason;               // Why precipitation does not draw as particles. Empty when it does, or when dry.
    std::uint64_t bytes = 0;          // GPU memory of the weather.
};

namespace detail {
inline void validateLook(const WeatherLook& look) {
    requireRange("WeatherLook::brightness", look.brightness, 0);
    requireRange("WeatherLook::veil", look.veil, 0);
    requireRange("WeatherLook::shutter", look.shutter, .0005f, .1f, " seconds"); // A longer streak leaves its box of drops.
    requireRange("WeatherLook::detail", look.detail, 0, 1);
}

// ---------------------------------------------------------------------------
// Time and drift

// Accumulates the drift of the air for a host that supplies a wind without a drift.
struct WeatherTrack {
    glm::dvec2 drift{0}, aloft{0};
    double seconds = 0;
    bool started = false;
    // Fills in the values that the host left out. Views of the same time get the same drift. Starts as if this wind had
    // blown since second 0, so that a constant wind gives the same drift at the same time on every path to it.
    void advance(render::Weather& w) {
        if (w.carried)
            return;
        const double step = started ? w.seconds - seconds : w.seconds;
        drift += glm::dvec2(w.wind) * step;
        aloft += glm::dvec2(render::weather::windAloft(w)) * step;
        seconds = w.seconds;
        started = true;
        w.drift = drift;
        w.driftAloft = aloft;
    }
};

// ---------------------------------------------------------------------------
// Airborne media

// Distance from the eye in metres over which streaks fade into the rain medium.
inline constexpr glm::vec2 streaksEnd{47, 53};
// Lower limit of the visibility, in metres, whose haze the aerial perspective of an open sky represents. Its
// depth slices are too coarse for denser haze.
inline constexpr float skyVisibility = 6000;

// `streaks`: drops are drawn near the eye. `sky`: the air of an open sky, which has haze of its own, or null.
inline WeatherAirFrame weatherAir(const render::Weather& w, const render::WeatherNumbers& n, bool streaks, const render::SkyAir* sky) {
    WeatherAirFrame f;
    const double haze = std::max(0., double(n.haze) - (sky ? 3 / double(skyVisibility) : 0.));
    f.layer = {n.fog, w.fogTop, 1 / w.fogFalloff, float(haze < 1e-7 ? 0 : haze)};
    f.fall = {n.rain, n.snow, streaks ? streaksEnd.x : -2.f, streaks ? streaksEnd.y : -1.f};
    f.dust = {w.dustColor, n.dust};
    // Denser haze and dust form a lower layer, about 200 m high at a visibility of 200 m.
    const double loss = haze + n.dust, low = std::sqrt(std::clamp(3 / skyVisibility / std::max(1e-9, loss), .002, 1.));
    f.more = {sky ? sky->seaLevel : 0.f, 1 / float(low * (sky ? sky->hazeHeight : 1200.f)), n.clouds.cover > 0 ? n.clouds.base + 200 : 1e6f, 0};
    return f;
}
[[nodiscard]] inline bool weatherInAir(const WeatherAirFrame& f) {
    return f.layer.x + f.layer.w + f.fall.x + f.fall.y + f.dust.w > 0;
}
// Forward scattering anisotropy of fog and haze, rain, snow and dust. WEATHER_FORWARD.
inline constexpr glm::dvec4 weatherForward{.8, .75, .5, .7};
// The extinction at a place, `away` metres from the eye, and the optical depth of fog with haze, of rain, of snow and of
// dust between two distances along a line that starts at height y and rises by `slope` in each metre. Both are those of
// weather-air.slang, in double.
[[nodiscard]] inline double weatherLoss(const WeatherAirFrame& f, glm::dvec3 p, double away) {
    double share = std::clamp((away - f.fall.z) / std::max(1e-3f, f.fall.w - f.fall.z), 0., 1.);
    share *= share * (3 - 2 * share) * (p.y < f.more.z ? 1 : 0);
    return f.layer.x / (1 + std::exp(std::clamp((p.y - f.layer.y) * f.layer.z, -40., 40.))) +
           (f.layer.w + f.dust.w) * std::exp(-std::max(0., p.y - f.more.x) * f.more.y) + (f.fall.x + f.fall.y) * share;
}
[[nodiscard]] inline glm::dvec4 weatherDepths(const WeatherAirFrame& f, double y, double slope, double from, double to) {
    const auto soft = [](double u) { return u < -30 ? -u : u > 30 ? 0. : std::log1p(std::exp(-u)); };
    const auto thin = [](double v) { return v < 0 ? v : 1 - std::exp(-v); };
    const double a = y + slope * from, b = y + slope * to, run = to - from;
    const double u0 = (a - f.layer.y) * f.layer.z, u1 = (b - f.layer.y) * f.layer.z, v0 = (a - f.more.x) * f.more.y, v1 = (b - f.more.x) * f.more.y;
    const double layer = std::abs(u1 - u0) > 1e-4 ? (soft(u0) - soft(u1)) / (u1 - u0) : 1 / (1 + std::exp(std::clamp(.5 * (u0 + u1), -40., 40.)));
    const double low = run * (std::abs(v1 - v0) > 1e-4 ? (thin(v1) - thin(v0)) / (v1 - v0) : std::exp(-std::max(0., .5 * (v0 + v1))));
    const auto fall = [&](double t) {
        const double wide = std::max(1e-3f, f.fall.w - f.fall.z), u = (t - f.fall.z) / wide;
        return u <= 0 ? 0. : u < 1 ? wide * u * u * u * (1 - .5 * u) : wide * (u - .5);
    };
    const double cross = std::abs(slope) > 1e-6 ? (f.more.z - y) / slope : (y < f.more.z) == (slope >= 0) ? 1e9 : -1e9;
    const double first = slope >= 0 ? from : std::max(from, cross), last = slope >= 0 ? std::min(to, cross) : to;
    const double wet = last > first ? fall(last) - fall(first) : 0;
    return {f.layer.x * layer * run + f.layer.w * low, f.fall.x * wet, f.fall.y * wet, f.dust.w * low};
}

// Constants of AIR_WEATHER: airWeather in fog.slang evaluates it for each pixel.
struct WeatherMediumFrame {
    glm::vec4 ambient{0};           // Ambient light. w: 1 in an orthographic view.
    glm::vec4 eye{0}, forward{0};   // World. forward.w: fraction of the precipitation that the sky image already has.
    glm::vec4 right{0}, up{0};      // Times half the extent, as in FogBasis.
    WeatherAirFrame air;
};
static_assert(sizeof(WeatherMediumFrame) == 144);
inline WeatherMediumFrame weatherMedium(const WeatherAirFrame& air, const render::Perspective& camera, glm::vec3 ambient) {
    const auto view = fogBasis(camera);
    return {{ambient, view.orthographic ? 1.f : 0.f}, {view.eye, 0}, {view.forward, 0}, {view.right, 0}, {view.up, 0}, air};
}
// Attenuation of sunlight by dense weather at a height: a fraction stays directional and the rest becomes ambient
// light. `toward` points at the sun and `light` is the illuminance above the weather.
struct WeatherLight {
    float beam = 1;      // Fraction of the sunlight that stays directional.
    glm::vec3 spread{0}; // Ambient radiance that replaces the rest.
};
inline WeatherLight weatherLight(WeatherAirFrame air, double y, glm::vec3 toward, glm::vec3 light) {
    air.fall.z = -2, air.fall.w = -1; // Independent of whether drops are drawn.
    if (!weatherInAir(air) || toward.y <= 0)
        return {};
    const double depth = glm::dot(weatherDepths(air, y, std::max(.02f, toward.y), 0, 2e5), 1. - weatherForward);
    const double beam = std::exp(-depth);
    return {float(beam), light * float((1 - beam) * toward.y / (1 + .75 * depth) * .75 / 3.14159265)};
}
// Removes the precipitation of the clouds from the air, as far as the cloud rays of a view already include it.
// Otherwise it would count twice. `shown`: fraction of the clouds that the view draws, 0 to 1.
inline void rainOfClouds(WeatherAirFrame& air, const render::OpenSky& sky, glm::dvec2 place, float shown) {
    if (shown <= 0)
        return;
    double rate = sky.clouds.cover > 0 ? sky.clouds.rain : 0;
    for (const auto& storm : sky.clouds.storms)
        if (glm::length(place - glm::dvec2(storm.x, storm.z)) < storm.radius)
            rate = std::max(rate, double(storm.rain));
    air.fall.x = std::max(0.f, air.fall.x - float(render::weather::rainLoss(rate * shown * (1 - sky.clouds.snow))));
    air.fall.y = std::max(0.f, air.fall.y - float(render::weather::snowLoss(rate * shown * sky.clouds.snow)));
}
// Fraction of the sunlight that the clouds of an open sky transmit to the ground around a position.
inline float sunPastClouds(const render::OpenSky& sky, glm::dvec2 place) {
    double share = 1 - sky.clouds.cover;
    for (const auto& storm : sky.clouds.storms)
        if (storm.radius > 0)
            share *= glm::smoothstep(.8, 1.2, glm::length(place - glm::dvec2(storm.x, storm.z)) / storm.radius);
    return float(share);
}
// Fraction of the cloud precipitation that the air of a view may include, 0 to 1. The low tier has no cloud rays in
// front of terrain, so under an overcast sky the air includes it there.
inline float rainInAir(const render::OpenSky& sky, const render::Weather& w) {
    return sky.tier == render::SkyTier::low && sky.clouds.rain > 0 ? std::min(1.f, w.precipitation / sky.clouds.rain) : 0;
}
// Applies the weather to an open sky: the haze of its visibility, and the wind that moves its clouds unless the host
// moves them itself.
inline void weatherHaze(render::OpenSky& sky, const render::Weather& w) {
    if (w.visibility > 0)
        sky.air.visibility = std::max(skyVisibility, w.visibility);
    if (sky.driftX == 0 && sky.driftZ == 0) {
        sky.driftX = w.driftAloft.x;
        sky.driftZ = w.driftAloft.y;
    }
}

// ---------------------------------------------------------------------------
// Drops and flakes around the camera. weather-drops.slang.

inline constexpr unsigned dropLevels = 2;
inline constexpr double dropPeriod = 60; // Seconds. DROP_PERIOD.
inline constexpr unsigned behindAcross = 16, behindDown = 9;
struct DropLevel {
    float box;         // Metres. Divides weather::windTile, so that the drift can wrap.
    unsigned count;    // Maximum.
    glm::vec4 fades;   // Metres at which its drops fade in and out. Adjacent levels sum to one.
};
inline constexpr std::array<DropLevel, dropLevels> dropBoxes{{{3, 4000, {.35f, .6f, 1.4f, 1.9f}},
                                                              {8, 10000, {1.4f, 1.9f, 3.8f, 5}}}};
// Beyond these levels precipitation is drawn in shells around the camera, each for the range between two of these
// distances. Beyond the last one the medium represents it. VEIL_EDGE.
inline constexpr std::array veilEdges{4.4f, 9.5f, 21.f, 50.f};
inline constexpr std::array veilContrast{1.f, .85f, .55f}; // Streaks fade into a uniform veil.
inline constexpr unsigned veilShells = unsigned(veilEdges.size()) - 1;
inline constexpr unsigned veilAcross = 64, veilDown = 36; // Lighting cells of the shells.
inline constexpr double veilRows = 4096;                  // Period of the row counter.
// Persistent state of the shells of a view: rows passed, a direction across the fall and the last velocity of the
// camera.
struct VeilTrack {
    double rows = 0;
    glm::vec3 side{0}, moves{0};
};
inline constexpr unsigned splashCount = 6000;
inline constexpr float splashSquare = 20; // Metres.
constexpr unsigned dropGroups(unsigned count) { return (count + 63) / 64 * 64; }
inline constexpr unsigned dropCapacity = [] {
    unsigned sum = dropGroups(splashCount);
    for (const auto& level : dropBoxes)
        sum += dropGroups(level.count);
    return sum;
}();
inline constexpr std::uint64_t dropBytes = 48; // Of one Drop in the shader.

struct DropFrame {
    glm::vec4 eye;                 // w: pixel width in metres at a distance of one metre.
    glm::vec4 right, up, forward;  // Unit axes. w: tangent of half the field of view across and up, shutter time in seconds.
    glm::vec4 pastEye;             // w: fraction of the last frame time that the shutter is open.
    glm::vec4 pastRight, pastUp, pastForward;
    glm::vec4 screen;              // Pixels and their inverses.
    glm::vec4 air;                 // Drift of the air, wrapped at windTile, and the wind.
    glm::vec4 clock;               // Seconds, wrapped at dropPeriod, gustiness, brightness, seconds between frames.
    glm::vec4 rain;                // Extinction, fraction of the drops, inverse slope of their size distribution in metres, 0.
    glm::vec4 snow;                // Extinction, fraction of the flakes, diameter in metres, fall speed in metres a second.
    glm::vec4 splash;              // Splashes, the first one, side of their square in metres, 1 with a shelter map.
    std::array<glm::vec4, 2 * dropLevels> levels; // Side of the box in metres, drops in it, the first one, 0. Then its fades.
    glm::vec4 axis;                // Unit direction of the fall relative to the camera. w: rows of the shells passed.
    glm::vec4 side;                // Unit axis across it. w: number of columns.
    glm::vec4 shells;              // Row height in metres, half the motion along `axis` while the shutter is open, one over eye.w, 0.
    std::array<glm::vec4, 2 * veilShells> cells; // For each shell: columns, the first one, their width in metres, radius in metres.
                                   // Then extinction times its depth, fraction of cells with a drop, 1 for few large
                                   // flakes, contrast.
    std::array<glm::vec4, 4> around; // Ambient light as a mean and a slope for each axis.
    glm::vec4 ambient;             // Uniform ambient light, exposed. w: scale that exposes `around`.
};
static_assert(sizeof(DropFrame) == 512);

struct DropPlan {
    DropFrame frame{};
    unsigned count = 0; // To simulate and to draw, 0 for a dry view.
    unsigned drops = 0; // Without the padding of their groups.
    VeilTrack veil;     // For the next frame of the view.
};
// `last` is the camera of the last frame and `step` the seconds since then, or null and 0 after a cut. `veil` is the
// state from the last plan of the view, or null.
inline DropPlan dropPlan(const render::Weather& w, const render::WeatherNumbers& n, const WeatherLook& look, const render::Perspective& camera,
                         const render::Perspective* last, double step, glm::uvec2 pixels, const VeilTrack* veil = nullptr) {
    DropPlan plan;
    if (w.precipitation <= 0 || look.detail <= 0 || camera.orthographic())
        return plan;
    auto& f = plan.frame;
    const auto now = fogBasis(camera), was = last && !last->orthographic() ? fogBasis(*last) : now;
    const glm::vec2 half{glm::length(now.right), glm::length(now.up)};
    const bool moved = step > 1e-5 && last;
    f.eye = {now.eye, 2 * half.y / float(pixels.y)};
    f.right = {now.right / half.x, half.x};
    f.up = {now.up / half.y, half.y};
    const float shutter = look.shutter * (1 - .6f * n.snowFraction);
    f.forward = {now.forward, shutter};
    f.pastEye = {was.eye, moved ? float(std::min(4., shutter / step)) : 0.f};
    f.pastRight = {glm::normalize(was.right), 0};
    f.pastUp = {glm::normalize(was.up), 0};
    f.pastForward = {was.forward, 0};
    f.screen = {float(pixels.x), float(pixels.y), 1.f / float(pixels.x), 1.f / float(pixels.y)};
    f.air = {glm::vec2(render::weather::wrapped(w.drift)), w.wind};
    const double seconds = w.seconds - dropPeriod * std::floor(w.seconds / dropPeriod);
    f.clock = {float(seconds), w.gustiness, look.brightness, float(step)};
    const double snow = n.snowFraction, rain = w.precipitation * (1 - snow), slope = render::weather::rainSlope(std::max(rain, .1));
    const auto flake = render::weather::flake(w.temperature);
    f.rain = {n.rain, 1 - n.snowFraction, float(1e-3 / slope), 0};
    f.snow = {n.snow, n.snowFraction, flake.diameter, flake.fall};
    // The physical number of drops in the box, up to the capacity. Above it each drawn drop
    // represents several.
    const double real = render::weather::rainDrops(rain, .0006) + n.snow / (.7854 * flake.diameter * flake.diameter);
    for (unsigned i = 0; i < dropLevels; ++i) {
        const auto& level = dropBoxes[i];
        const double most = std::max(64., double(level.count) * look.detail), there = real * level.box * level.box * level.box;
        const auto count = unsigned(std::clamp(there, 32., most));
        f.levels[2 * i] = {level.box, float(count), float(plan.count), 0};
        f.levels[2 * i + 1] = level.fades;
        plan.count += dropGroups(count);
        plan.drops += count;
    }
    // The shells. Rotated by the mean wind alone, so that the same time gives the same image with and without
    // playback before it.
    const auto columns = 768u << std::clamp(int(std::lround(std::log2(2 * 3.14159265 / (5.5 * f.eye.w) / 768))), 0, 2);
    plan.veil.moves = moved ? (now.eye - was.eye) / float(step) : last && veil ? veil->moves : glm::vec3(0);
    const glm::vec3 way = glm::vec3(w.wind.x, -n.fallSpeed, w.wind.y) - plan.veil.moves;
    const float speed = std::max(.05f, glm::length(way));
    const auto axis = way / speed;
    auto side = veil && last ? veil->side - axis * glm::dot(veil->side, axis) : glm::vec3(0);
    if (glm::dot(side, side) < .01f)
        side = glm::cross(axis, std::abs(axis.z) < .9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0));
    plan.veil.side = glm::normalize(side);
    const float run = speed * shutter, row = snow > .5 ? std::max(.1f, 2 * run + 6 * f.snow.z) : std::max(.1f, 2.4f * run);
    const double rows = veil && last ? veil->rows + speed * step / row : speed * w.seconds / row;
    plan.veil.rows = rows - veilRows * std::floor(rows / veilRows);
    f.axis = {axis, float(plan.veil.rows)};
    f.side = {plan.veil.side, float(columns)};
    f.shells = {row, .5f * run, 1 / f.eye.w, 0};
    for (unsigned i = 0; i < veilShells; ++i) {
        const float depth = veilEdges[i + 1] - veilEdges[i], radius = std::sqrt(veilEdges[i] * veilEdges[i + 1]);
        const bool large = snow > .5 && i < 2;
        const float count = float(columns) * (large ? .75f : 1.f), width = 6.2831853f * radius / count;
        f.cells[2 * i] = {count, std::floor(.137f * float(i) * count), width, radius};
        f.cells[2 * i + 1] = {(n.rain + n.snow) * depth, 1 - std::exp(-float(real) * depth * width * row), large ? 1.f : 0.f, veilContrast[i]};
    }
    const auto splashes = look.splashes ? unsigned(splashCount * look.detail * std::min(1., std::sqrt(rain / 40))) : 0u;
    f.splash = {float(splashes), float(plan.count), splashSquare, 0};
    plan.count += dropGroups(splashes);
    plan.drops += splashes;
    return plan;
}

// ---------------------------------------------------------------------------
// Shelter: a height map projected along the direction of the fall. weather-shelter.slang.

inline constexpr unsigned shelterAcross = 768;
inline constexpr float shelterWidth = 96, shelterStep = 8, shelterAbove = 400, shelterBelow = 112;
inline constexpr unsigned shelterSquare = 8; // Texels along a square of the coarse map that follows.
// The shade of a lightning flash follows the heights, their squares and their mask. See FLASH_SHADE in
// weather-shelter.slang.
inline constexpr std::uint64_t shadeAt = 64 + 3ull * shelterAcross * shelterAcross + 4ull * (shelterAcross / shelterSquare) * (shelterAcross / shelterSquare);
inline constexpr unsigned shadeAcross = 192;
inline constexpr std::uint64_t shadeBytes = 8ull * (6 + shadeAcross * shadeAcross), shelterBytes = shadeAt + shadeBytes;

// Horizontal displacement of precipitation per metre of fall. Less than the lean of the streaks: wind is weaker
// between buildings, and the fall speed varies with drop size.
inline glm::vec2 fallLean(const render::Weather& w, const render::WeatherNumbers& n) {
    const float speed = glm::length(w.wind);
    if (speed <= 0)
        return glm::vec2(0);
    const float lean = std::min(.7f * speed / (n.snowFraction > .5f ? 4 * n.fallSpeed : std::max(4.f, n.fallSpeed)), n.snowFraction > .5f ? .3f : .5f);
    return w.wind * (lean / speed);
}
struct ShelterView {
    glm::vec2 middle{0}, lean{0};
    float level = 0; // World y. The map covers from shelterBelow under it to shelterAbove over it.
    bool operator==(const ShelterView&) const = default;
};
// The map keeps its position until the eye or the wind has changed by a step.
inline ShelterView shelterView(const ShelterView* last, glm::vec3 eye, glm::vec2 lean) {
    const float texel = shelterWidth / float(shelterAcross);
    ShelterView next{glm::round(glm::vec2(eye.x, eye.z) / shelterStep) * shelterStep, glm::round(lean / .04f) * .04f, std::round(eye.y / 16) * 16};
    next.middle = glm::round(next.middle / texel) * texel;
    if (last && glm::length(glm::vec2(eye.x, eye.z) - last->middle) < shelterStep && std::abs(eye.y - last->level) < 24 &&
        glm::length(lean - last->lean) < .05f)
        return *last;
    return next;
}
// Projection of the map: x and z across it, and depth from 1 at the top down to 0, as in the shadow pages.
inline glm::mat4 shelterMatrix(const ShelterView& v) {
    const float s = 2 / shelterWidth, range = shelterAbove + shelterBelow;
    glm::mat4 m(0);
    m[0][0] = s;
    m[1][0] = s * v.lean.x;
    m[3][0] = -s * (v.middle.x + v.lean.x * v.level);
    m[2][1] = -s;
    m[1][1] = -s * v.lean.y;
    m[3][1] = s * (v.middle.y + v.lean.y * v.level);
    m[1][2] = 1 / range;
    m[3][2] = (shelterBelow - v.level) / range;
    m[3][3] = 1;
    return m;
}
// Header of AIR_SHELTER.
inline std::array<std::uint32_t, 16> shelterHeader(const ShelterView& v) {
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    return {bits(v.middle.x), bits(v.middle.y), bits(v.level), bits(1 / shelterWidth), bits(v.lean.x), bits(v.lean.y),
            shelterAcross, bits(v.level - shelterBelow), bits(shelterAbove + shelterBelow)};
}

// Identifies the shade stored for a height map, so that a flash computes it in its first frame only.
struct ShadeHeld {
    std::array<std::uint32_t, 12> header{};
    unsigned generation = 0; // Of the heights.
    bool operator==(const ShadeHeld&) const = default;
};
// Header of the shade of a flash whose channel goes from `base` to `foot`, around the eye. Constant within a metre.
inline std::array<std::uint32_t, 12> shadeHead(const ShelterView& v, glm::vec3 eye, glm::vec3 base, glm::vec3 foot) {
    eye = glm::round(eye);
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    const glm::vec2 to = .5f * glm::vec2(base.x + foot.x, base.z + foot.z) - glm::vec2(eye.x, eye.z);
    const float away = std::max(60.f, glm::length(to));
    const glm::vec2 way = glm::length(to) > 1 ? glm::normalize(to) : glm::vec2(1, 0);
    // Slopes of the lines from the ground here to both ends of the channel, and to a quarter of its
    // height.
    const float top = std::clamp((base.y - eye.y) / away, .02f, 8.f), low = std::clamp((foot.y - eye.y + 1.7f) / away, 0.f, .5f * top);
    return {bits(way.x), bits(way.y), bits(v.middle.x), bits(v.middle.y), bits(v.level - shelterBelow), bits(shelterAbove + shelterBelow),
            bits(eye.y), 0, bits(top), bits(glm::mix(low, top, .25f)), bits(low), 0};
}

// ---------------------------------------------------------------------------
// The ground. AIR_GROUND is a header and a tile of random heights. weather-ground.slang.

inline constexpr unsigned groundAcross = 128; // Texels of .2 m.
inline constexpr std::uint64_t groundBytes = 64 + 4ull * groundAcross * groundAcross;
// Four layers of random heights in 8 bits each, smoothed over 1, 4, 8 and 2 texels. All repeat with the
// tile.
inline const std::vector<std::uint32_t>& groundTile() {
    static const auto tile = [] {
        std::vector<std::uint32_t> texels(groundAcross * groundAcross);
        const auto corner = [](unsigned x, unsigned y, unsigned cells, unsigned layer) {
            std::uint32_t h = (x % cells) * 0x9e3779b9u + (y % cells) * 0x85ebca6bu + layer * 0xc2b2ae35u;
            h = (h ^ h >> 16) * 0x7feb352du;
            h = (h ^ h >> 15) * 0x846ca68bu;
            return double(h >> 16) / 65535;
        };
        constexpr std::array sizes{1u, 4u, 8u, 2u};
        for (unsigned y = 0; y < groundAcross; ++y)
            for (unsigned x = 0; x < groundAcross; ++x)
                for (unsigned k = 0; k < sizes.size(); ++k) {
                    const unsigned size = sizes[k], cells = groundAcross / size, i = x / size, j = y / size;
                    const auto soft = [&](unsigned at) { const double f = double(at % size) / size; return f * f * (3 - 2 * f); };
                    const double top = glm::mix(corner(i, j, cells, k), corner(i + 1, j, cells, k), soft(x));
                    const double low = glm::mix(corner(i, j + 1, cells, k), corner(i + 1, j + 1, cells, k), soft(x));
                    texels[x + groundAcross * y] |= std::uint32_t(std::lround(255 * glm::mix(top, low, soft(y)))) << 8 * k;
                }
        return texels;
    }();
    return tile;
}
inline std::array<std::uint32_t, 16> groundHeader(const render::GroundWater& g, const render::Weather& w, const render::WeatherNumbers& n, glm::vec2 lean) {
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    const auto dust = glm::uvec3(glm::round(w.dustColor * 255.f));
    const double seconds = w.seconds - dropPeriod * std::floor(w.seconds / dropPeriod);
    const glm::vec2 wind = w.wind * float(render::weather::windProfile(1, w.groundRoughness));
    return {bits(g.wetness), bits(g.puddles), bits(g.snowWater * .01f), bits(g.dustCover),
            bits(w.precipitation * (1 - n.snowFraction)), bits(float(seconds)), bits(wind.x), bits(wind.y), bits(lean.x), bits(lean.y),
            dust.x | dust.y << 8 | dust.z << 16, bits(g.snowWater > 0 ? std::clamp(w.temperature * .25f + .25f, 0.f, 1.f) : 0.f)};
}
} // namespace detail
} // namespace raysynapse::gpu
