#pragma once
// The device side of render::Weather: how it looks, what Pipeline reports and the constants that both devices upload.
// GPU-free, so the portable tests check them. See docs/rain-and-snow.md.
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
    float brightness = 1;  // Light of drops and flakes near the camera. 1 is real. [0, 16].
    float veil = 2;        // How much more the drops within 50 metres show than real ones. 1 is real rain, which is faint up to 20 mm/h. Films use larger drops, as 2 does. The air farther away stays as clear as the weather says. Snow needs none. [0, 16].
    float shutter = .02f;  // Seconds that a drop leaves its streak. Longer draws longer and fainter ones. Flakes take .4 of it. [0.0005, 0.1].
    float detail = 1;      // Share of the near drops that are drawn. Fewer stand for more each. 0 leaves rain to the air alone. [0, 1].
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
    if (!(look.veil >= 0 && look.veil <= 16))
        throw std::invalid_argument("WeatherLook::veil must be 0 to 16");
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
    // Fills in what the game left out. Views of the same time get the same drift. It starts as if this wind had blown since
    // second 0, so a steady wind has the air at the same place at the same time, however a game gets there.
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
// The air

// Metres from the eye over which streaks give way to rain in the air.
inline constexpr glm::vec2 streaksEnd{47, 53};
// Visibility down to which the air of an open sky holds the haze itself. Its slices are too coarse for more.
inline constexpr float skyVisibility = 6000;

// `streaks` says that drops are drawn near the eye. `sky` is the air of an open sky, which has haze of its own, or null.
inline WeatherAirFrame weatherAir(const render::Weather& w, const render::WeatherNumbers& n, bool streaks, const render::SkyAir* sky) {
    WeatherAirFrame f;
    const double haze = std::max(0., double(n.haze) - (sky ? 3 / double(skyVisibility) : 0.));
    f.layer = {n.fog, w.fogTop, 1 / w.fogFalloff, float(haze < 1e-7 ? 0 : haze)};
    f.fall = {n.rain, n.snow, streaks ? streaksEnd.x : -2.f, streaks ? streaksEnd.y : -1.f};
    f.dust = {w.dustColor, n.dust};
    // The thicker haze and dust are, the lower they lie: two hundred metres where one sees as far.
    const double loss = haze + n.dust, low = std::sqrt(std::clamp(3 / skyVisibility / std::max(1e-9, loss), .002, 1.));
    f.more = {sky ? sky->seaLevel : 0.f, 1 / float(low * (sky ? sky->hazeHeight : 1200.f)), n.clouds.cover > 0 ? n.clouds.base + 200 : 1e6f, 0};
    return f;
}
[[nodiscard]] inline bool weatherInAir(const WeatherAirFrame& f) {
    return f.layer.x + f.layer.w + f.fall.x + f.fall.y + f.dust.w > 0;
}
// How strongly fog and haze, rain, snow and dust send light onward. WEATHER_FORWARD.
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

// The part AIR_WEATHER of the air: airWeather in fog.slang works it out for each pixel.
struct WeatherMediumFrame {
    glm::vec4 ambient{0};           // Light from everywhere. w: 1 for a parallel view.
    glm::vec4 eye{0}, forward{0};   // World.
    glm::vec4 right{0}, up{0};      // Times half the extent, as in FogBasis.
    WeatherAirFrame air;
};
static_assert(sizeof(WeatherMediumFrame) == 144);
inline WeatherMediumFrame weatherMedium(const WeatherAirFrame& air, const render::Perspective& camera, glm::vec3 ambient) {
    const auto view = fogBasis(camera);
    return {{ambient, view.orthographic ? 1.f : 0.f}, {view.eye, 0}, {view.forward, 0}, {view.right, 0}, {view.up, 0}, air};
}
// What thick weather makes of the light of the sun at a height: it leaves a share of it in its direction and spreads the
// rest, which then comes from everywhere. `toward` points at the sun and `light` is what arrives above the weather.
struct WeatherLight {
    float beam = 1;      // Share of the sun that still comes from where it stands.
    glm::vec3 spread{0}; // Radiance from everywhere that takes the place of the rest.
};
inline WeatherLight weatherLight(WeatherAirFrame air, double y, glm::vec3 toward, glm::vec3 light) {
    air.fall.z = -2, air.fall.w = -1; // Here it does not matter who draws the drops.
    if (!weatherInAir(air) || toward.y <= 0)
        return {};
    const double depth = glm::dot(weatherDepths(air, y, std::max(.02f, toward.y), 0, 2e5), 1. - weatherForward);
    const double beam = std::exp(-depth);
    return {float(beam), light * float((1 - beam) * toward.y / (1 + .75 * depth) * .75 / 3.14159265)};
}
// The air without what falls out of the clouds, as far as rays through the clouds of a view show that already, or one
// would look through the same rain twice. `shown` is how much of the clouds the view draws, 0 to 1.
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
// The share of the sun's light that the clouds of an open sky leave on the land around a place.
inline float sunPastClouds(const render::OpenSky& sky, glm::dvec2 place) {
    double share = 1 - sky.clouds.cover;
    for (const auto& storm : sky.clouds.storms)
        if (storm.radius > 0)
            share *= glm::smoothstep(.8, 1.2, glm::length(place - glm::dvec2(storm.x, storm.z)) / storm.radius);
    return float(share);
}
// What an open sky takes from the weather: the haze of its visibility, and the wind that carries its clouds unless the
// game moves them itself.
inline void weatherHaze(render::OpenSky& sky, const render::Weather& w) {
    if (w.visibility > 0)
        sky.air.visibility = std::max(skyVisibility, w.visibility);
    // The low tier has no rays through the clouds in front of land. The air holds the rain there, so its picture of a
    // closed sky leaves it out.
    if (sky.tier == render::SkyTier::low && sky.clouds.cover >= 1)
        sky.clouds.rain = std::max(0.f, sky.clouds.rain - w.precipitation);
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
    unsigned count;    // At most.
    glm::vec4 fades;   // Metres at which its drops come and go. Neighbours add up to one.
};
inline constexpr std::array<DropLevel, dropLevels> dropBoxes{{{3, 4000, {.35f, .6f, 1.4f, 1.9f}},
                                                              {8, 10000, {1.4f, 1.9f, 3.8f, 5}}}};
// Beyond them the picture draws what falls in shells around the camera, each for all between two of these distances.
// From the last one on the air holds it. VEIL_EDGE.
inline constexpr std::array veilEdges{4.4f, 9.5f, 21.f, 50.f};
inline constexpr std::array veilContrast{1.f, .85f, .55f}; // Streaks give way to an even veil.
inline constexpr unsigned veilShells = unsigned(veilEdges.size()) - 1;
inline constexpr unsigned veilAcross = 64, veilDown = 36; // Cells of their light.
inline constexpr double veilRows = 4096;                  // After which they count from zero again.
// What the shells of a view remember: rows that went by, a direction across the fall and the last speed of the camera.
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
    glm::vec4 axis;                // Unit way of what falls as the camera sees it, both moving. w: rows of the shells that went by.
    glm::vec4 side;                // Unit axis across it. w: columns around.
    glm::vec4 shells;              // Metres of a row, half the way while the shutter is open, one over eye.w, 0.
    std::array<glm::vec4, 2 * veilShells> cells; // For each shell: columns, the first one, their width in metres, radius in metres.
                                   // Then extinction times its depth, share of cells with a drop, 1 for few large flakes, contrast.
    std::array<glm::vec4, 4> around; // Light from all around as a mean and one slope for each axis.
    glm::vec4 ambient;             // Light that comes from everywhere alike, exposed. w: scale that exposes `around`.
};
static_assert(sizeof(DropFrame) == 512);

struct DropPlan {
    DropFrame frame{};
    unsigned count = 0; // To work out and to draw, 0 for a dry view.
    unsigned drops = 0; // Without the rest of their groups.
    VeilTrack veil;     // For the next frame of the view.
};
// `last` is the camera of the last frame and `step` its seconds to this one, or null and 0 after a cut. `veil` is what the
// last plan of the view left, or null.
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
    // The shells. Turned with the mean wind alone, so that a moment looks alike whether it was played or sought.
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
// Shelter: a map of heights that looks along the way of what falls. weather-shelter.slang.

inline constexpr unsigned shelterAcross = 768;
inline constexpr float shelterWidth = 96, shelterStep = 8, shelterAbove = 400, shelterBelow = 112;
inline constexpr unsigned shelterSquare = 8; // Texels along a square of the coarse map behind it.
inline constexpr std::uint64_t shelterBytes = 64 + 3ull * shelterAcross * shelterAcross + 4ull * (shelterAcross / shelterSquare) * (shelterAcross / shelterSquare);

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
// The ground. AIR_GROUND is a header and the tile of random heights. weather-ground.slang.

inline constexpr unsigned groundAcross = 128; // Texels of .2 m.
inline constexpr std::uint64_t groundBytes = 64 + 4ull * groundAcross * groundAcross;
// Four layers of random heights in 8 bits each, smooth over 1, 4, 8 and 2 texels. All repeat with the tile.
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
} // namespace engine::gpu
