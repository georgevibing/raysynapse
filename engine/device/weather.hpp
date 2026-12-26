#pragma once
// The device side of render::Weather: how it looks, what Pipeline reports and the constants that both devices upload.
// GPU-free, so the portable tests check them. See docs/weather.md.
#include "fog.hpp"
#include "../render/open-sky.hpp"
#include "../render/weather-state.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::gpu {
// How Effects::weather is drawn. It changes nothing of the weather itself.
struct WeatherLook {
    float brightness = 1;  // Of drops and flakes in the air. 1 is real rain, which is faint. Films use 2 to 4. [0, 16].
    float shutter = .01f;  // Seconds that a drop leaves its streak. Longer draws longer and fainter ones. [0.0005, 0.1].
    float detail = 1;      // Share of the drops that are drawn. Fewer stand for more each. 0 leaves rain to the air alone. [0, 1].
    bool splashes = true;  // Where drops land.
    bool operator==(const WeatherLook&) const = default;
};

// What Effects::weather did in the last submitted view.
struct WeatherState {
    render::WeatherNumbers numbers{}; // What followed from Effects::weather. See render::weather::derive.
    unsigned drops = 0;               // Streaks or flakes that were worked out, and those with a splash.
    bool sheltered = false;           // A map of what keeps rain away was there.
    std::string reason;               // Why rain or snow does not draw as drops. Empty when it does, or when it is dry.
    std::uint64_t bytes = 0;          // Graphics memory of the weather.
};

namespace detail {
inline void validateLook(const WeatherLook& look) {
    if (!(look.brightness >= 0 && look.brightness <= 16))
        throw std::invalid_argument("WeatherLook::brightness must be 0 to 16");
    if (!(look.shutter >= .0005f && look.shutter <= .1f))
        throw std::invalid_argument("WeatherLook::shutter must be 0.0005 to 0.1 seconds");
    if (!(look.detail >= 0 && look.detail <= 1))
        throw std::invalid_argument("WeatherLook::detail must be 0 to 1");
}

// ---------------------------------------------------------------------------
// Time and drift

// What a Pipeline adds up for a game that states a wind but not how far it has carried the air.
struct WeatherTrack {
    glm::dvec2 drift{0}, aloft{0};
    double seconds = 0;
    bool started = false;
    // Fills in what the game left out. Views of the same time get the same drift.
    void advance(render::Weather& w) {
        if (w.carried)
            return;
        const double step = started ? w.seconds - seconds : 0;
        drift += glm::dvec2(w.wind) * step;
        aloft += glm::dvec2(render::weather::windAloft(w)) * step;
        seconds = w.seconds;
        started = true;
        w.drift = drift;
        w.driftAloft = aloft;
    }
};

// ---------------------------------------------------------------------------
// The air

// Constants of weather-air.slang. All zero is dry and clear.
struct alignas(16) WeatherAirFrame {
    glm::vec4 layer{0}; // Extinction of the fog, y of its top, 1 / the metres over which it thins, extinction of haze.
    glm::vec4 fall{0};  // Extinction of rain and of snow, then the metres from the eye between which it takes over from the streaks.
    glm::vec4 dust{0};  // Share that dust scatters, extinction.
    glm::vec4 more{0};  // y of the ground of the haze, 1 / its height, y from which it rains or snows, metres of axial depth before which the froxels hold all of this.
};
static_assert(sizeof(WeatherAirFrame) == 64);

// Metres from the eye over which streaks give way to rain in the air.
inline constexpr glm::vec2 streaksEnd{15, 20};
// Extinction of OpenSky::air at a haze of 1, and the most of it that a sky takes.
inline constexpr double skyHazeLoss = 4.44e-6;
inline constexpr float skyHazeMost = 200;

// `streaks` says that drops are drawn near the eye, `sky` that an open sky draws the haze up to its limit.
inline WeatherAirFrame weatherAir(const render::Weather& w, const render::WeatherNumbers& n, bool streaks, bool sky) {
    WeatherAirFrame f;
    const double haze = std::max(0., double(n.haze) - (sky ? skyHazeMost * skyHazeLoss : 0.));
    f.layer = {n.fog, w.fogTop, 1 / w.fogFalloff, float(haze < 1e-7 ? 0 : haze)};
    f.fall = {n.rain, n.snow, streaks ? streaksEnd.x : -2.f, streaks ? streaksEnd.y : -1.f};
    f.dust = {w.dustColor, n.dust};
    f.more = {0, 1.f / 1200, n.clouds.cover > 0 ? n.clouds.base + 200 : 1e6f, 0};
    return f;
}
[[nodiscard]] inline bool weatherInAir(const WeatherAirFrame& f) {
    return f.layer.x + f.layer.w + f.fall.x + f.fall.y + f.dust.w > 0;
}
// The same sum as weather-air.slang, for tests.
[[nodiscard]] inline double weatherLoss(const WeatherAirFrame& f, glm::dvec3 p, double far) {
    double share = std::clamp((far - f.fall.z) / std::max(1e-3f, f.fall.w - f.fall.z), 0., 1.);
    share *= share * (3 - 2 * share) * std::clamp(1 + .01 * (f.more.z - p.y), 0., 1.);
    return f.layer.x / (1 + std::exp(std::clamp((p.y - f.layer.y) * f.layer.z, -40., 40.))) +
           f.layer.w * std::exp(-std::max(0., p.y - f.more.x) * f.more.y) + (f.fall.x + f.fall.y) * share + f.dust.w;
}
// What an open sky takes from the weather: the haze of its visibility, and the wind that carries its clouds unless the
// game moves them itself.
inline void weatherSky(render::OpenSky& sky, const render::Weather& w) {
    if (w.visibility > 0)
        sky.air.haze = float(std::min(double(skyHazeMost), 3 / w.visibility / skyHazeLoss));
    if (sky.driftX == 0 && sky.driftZ == 0) {
        sky.driftX = w.driftAloft.x;
        sky.driftZ = w.driftAloft.y;
    }
}

// ---------------------------------------------------------------------------
// Drops and flakes around the camera. weather-drops.slang.

inline constexpr unsigned dropLevels = 4;
inline constexpr double dropPeriod = 60; // Seconds. DROP_PERIOD.
inline constexpr unsigned behindAcross = 16, behindDown = 9;
struct DropLevel {
    float box;         // Metres. Divides weather::windTile, so that the drift can wrap.
    unsigned count;    // At most.
    glm::vec4 fades;   // Metres at which its drops come and go. Neighbours add up to one.
};
inline constexpr std::array<DropLevel, dropLevels> dropBoxes{{{3, 4000, {.35f, .6f, 1.4f, 1.9f}},
                                                              {8, 10000, {1.4f, 1.9f, 3.8f, 5}},
                                                              {20, 36000, {3.8f, 5, 9.5f, 12.5f}},
                                                              {32, 40000, {9.5f, 12.5f, streaksEnd.x, streaksEnd.y}}}};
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

struct alignas(16) DropFrame {
    glm::vec4 eye;                 // w: metres that a pixel covers at a distance of one metre.
    glm::vec4 right, up, forward;  // Unit axes. w: tangent of half the view across and up, seconds of the shutter.
    glm::vec4 pastEye;             // w: share of the last frame's time that the shutter is open.
    glm::vec4 pastRight, pastUp, pastForward;
    glm::vec4 screen;              // Pixels, and one over them.
    glm::vec4 air;                 // Drift of the air, wrapped at windTile, and the wind.
    glm::vec4 clock;               // Seconds, wrapped at dropPeriod, gustiness, brightness, seconds between frames.
    glm::vec4 rain;                // Extinction, share of the drops, one over the slope of their sizes in metres, 0.
    glm::vec4 snow;                // Extinction, share of the flakes, metres across, metres a second.
    glm::vec4 splash;              // Splashes, the first one, metres of their square, 1 with a map of shelter.
    std::array<glm::vec4, 2 * dropLevels> levels; // Metres of the box, drops in it, the first one, 0. Then its fades.
    std::array<glm::vec4, 4> around; // Light from all around as a mean and one slope for each axis.
    glm::vec4 ambient;             // Light that comes from everywhere alike, exposed. w: scale that exposes `around`.
};
static_assert(sizeof(DropFrame) == 432);

struct DropPlan {
    DropFrame frame{};
    unsigned count = 0; // To work out and to draw, 0 for a dry view.
    unsigned drops = 0; // Without the rest of their groups.
};
// `last` is the camera of the last frame and `step` its seconds to this one, or null and 0 after a cut.
inline DropPlan dropPlan(const render::Weather& w, const render::WeatherNumbers& n, const WeatherLook& look, const render::Perspective& camera,
                         const render::Perspective* last, double step, glm::uvec2 pixels) {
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
    f.forward = {now.forward, look.shutter};
    f.pastEye = {was.eye, moved ? float(std::min(4., look.shutter / step)) : 0.f};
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
    // As many as there really are in the box, up to what can be drawn. Then each stands for several.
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
    const auto splashes = look.splashes ? unsigned(splashCount * look.detail * std::min(1., std::sqrt(rain / 40))) : 0u;
    f.splash = {float(splashes), float(plan.count), splashSquare, 0};
    plan.count += dropGroups(splashes);
    plan.drops += splashes;
    return plan;
}

// ---------------------------------------------------------------------------
// Shelter: a map of heights that looks along the way of what falls. weather-shelter.slang.

inline constexpr unsigned shelterAcross = 768;
inline constexpr float shelterWidth = 96, shelterStep = 8, shelterAbove = 400, shelterBelow = 112;
inline constexpr std::uint64_t shelterBytes = 64 + 2ull * shelterAcross * shelterAcross;

// How far what falls moves sideways for each metre of fall. Streets and walls slow the wind, and drops of all speeds
// fall, so a map leans less than the streaks of a storm do.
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
// The map stays where it is until the eye or the wind has moved on by a step.
inline ShelterView shelterView(const ShelterView* last, glm::vec3 eye, glm::vec2 lean) {
    const float texel = shelterWidth / float(shelterAcross);
    ShelterView next{glm::round(glm::vec2(eye.x, eye.z) / shelterStep) * shelterStep, glm::round(lean / .04f) * .04f, std::round(eye.y / 16) * 16};
    next.middle = glm::round(next.middle / texel) * texel;
    if (last && glm::length(glm::vec2(eye.x, eye.z) - last->middle) < shelterStep && std::abs(eye.y - last->level) < 24 &&
        glm::length(lean - last->lean) < .05f)
        return *last;
    return next;
}
// Into the picture of the map: x and z across it, and 1 at the top down to 0, as the shadow pages keep their depth.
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

// ---------------------------------------------------------------------------
// The ground. Header of AIR_GROUND, which is all of that part. weather-ground.slang.

inline constexpr std::uint64_t groundBytes = 64;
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
} // namespace engine::gpu
