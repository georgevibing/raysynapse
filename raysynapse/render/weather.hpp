#pragma once

// Dynamic weather and environmental effects for any host.
//
// Simulation and drawing are separate. evaluate() turns caller-owned
// parameters and an absolute time into world-space sprites. Stage writes
// sprites into fixed quad ranges reserved at the scene tail. Fog is an
// analytic exponential height medium applied per draw through Policy, per
// sprite during Stage::write, or per pixel by a host pass fed FogConstants.
//
// Every result is a pure function of the inputs and the time in seconds, so
// seeking backwards, replaying and pausing need no saved state. The engine
// supplies no colours, textures, recipes or placements.

#include "billboard.hpp"
#include "fx.hpp"
#include "renderer.hpp"
#include "visibility.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace raysynapse::render::weather {

inline constexpr std::uint32_t maxSlots = 1u << 18; // Particles per field or plume.
inline constexpr std::uint32_t maxKeys = 8;         // Plume appearance keys.
inline constexpr std::uint32_t maxShelters = 64;    // Boxes that hide field particles.
inline constexpr std::uint32_t maxLayers = 64;      // Stage draws.
inline constexpr std::uint32_t maxAtlasCells = 64;  // Columns or rows.
inline constexpr double maxSeconds = 1e9;           // Absolute effect time.
inline constexpr float maxCoordinate = 1e6f;        // World metres.

enum class Facing : std::uint8_t {
    camera, // Square sprite facing the eye with a roll angle.
    streak, // Quad stretched along the velocity, head at the position.
};

// Region of a texture split into equal cells in row-major order from uvMin.
struct Atlas {
    glm::vec2 uvMin{0, 0}, uvMax{1, 1};
    std::uint32_t columns = 1, rows = 1;
};

// Fractions of each particle lifetime. edge fades field particles within this
// fraction of the half extent from the wrapping boundary to hide respawns.
struct Fade {
    float in = 0, out = 0, edge = 0;
};

// One drawable particle in world metres. size is full width and height. For
// a streak, size.y is the length trailing behind the position.
struct Sprite {
    glm::vec3 position{0};
    glm::vec3 velocity{0}; // m/s
    glm::vec2 size{0};
    float rotation = 0;       // Radians about the view axis for camera sprites.
    glm::vec4 color{1};       // Linear tint. Alpha is coverage.
    glm::vec4 uv{0, 0, 1, 1}; // xy minimum, zw maximum.
    Facing facing = Facing::camera;
    float heat = 0; // Plume sprites, 1 at birth falling to 0 at death.
};

// Axis-aligned world box. Field particles inside any shelter are hidden.
struct Box {
    glm::vec3 minimum{0}, maximum{0};
};

// Precipitation or suspended particles that wrap around an anchor, usually
// the camera or player. Positions are stable in world space while the anchor
// moves. Use it for rain, snow, dust, ash, pollen or insects.
struct Field {
    std::uint32_t count = 0;       // Particle slots. Zero emits nothing.
    float density = 1;             // Active fraction of slots in [0,1]. Change smoothly for intensity.
    glm::vec3 halfExtent{1, 1, 1}; // Wrapping box half size in m, (0,10000].
    glm::vec3 velocity{0};         // Mean velocity in m/s.
    glm::vec3 velocityJitter{0};   // Uniform per-particle offset in +-m/s.
    glm::vec3 wind{0};             // m/s added to every particle.
    float sway = 0;                // Lateral circular drift amplitude in m.
    float swayFrequency = 0;       // Hz.
    float minLifetime = 1, maxLifetime = 1; // Seconds between respawns, [0.01,3600].
    glm::vec2 size{.05f, .05f};             // Full width and height in m.
    float sizeVariation = 0;                // Uniform scale jitter in [0,1).
    Facing facing = Facing::camera;
    float streakSeconds = 0;       // Streak length is max(size.y, speed * streakSeconds).
    float spin = 0;                // Maximum roll rate in rad/s for camera sprites.
    glm::vec4 color{1};            // Linear tint in [0,1].
    float brightnessVariation = 0; // Random RGB darkening in [0,1].
    Fade fade{};
    Atlas atlas{}; // A random cell per respawn.
    std::uint64_t seed = 1;
};

// Plume appearance at a normalized age in [0,1]. size is the full width in m.
struct Key {
    float at = 0;
    glm::vec4 color{1};
    float size = 0;
};

// A particle plume from a disc. Use it for flames, embers, smoke and steam.
// The caller's keys describe the cooling of a flame from birth to death.
struct Plume {
    std::uint32_t count = 0;
    float density = 1;
    glm::vec3 origin{0};              // Disc centre in m.
    glm::vec3 axis{0, 1, 0};          // Unit rise direction.
    float radius = 0;                 // Disc radius in m.
    float minSpeed = 0, maxSpeed = 0; // Initial speed along the axis in m/s.
    float spread = 0;                 // Maximum initial lateral speed in m/s.
    float taper = 0;                  // Inward lateral speed per metre from the axis, 1/s. Negative widens.
    float buoyancy = 0;               // Acceleration along the axis in m/s^2.
    float drag = 0;                   // Relaxation toward the wind velocity in 1/s. Zero ignores wind.
    glm::vec3 wind{0};                // m/s.
    float turbulence = 0;             // Lateral wobble amplitude in m reached at death.
    float turbulenceFrequency = 0;    // Hz.
    float minLifetime = 1, maxLifetime = 1;
    std::array<Key, maxKeys> keys{};
    std::uint32_t keyCount = 0; // At least one key when count > 0.
    float sizeVariation = 0;    // [0,1)
    float flicker = 0;          // Brightness modulation depth in [0,1].
    float flickerFrequency = 0; // Hz.
    float spin = 0;             // rad/s
    Facing facing = Facing::camera;
    float streakSeconds = 0;
    Fade fade{}; // edge is ignored.
    Atlas atlas{};
    bool flipbook = false; // Advance atlas cells with age instead of a random cell.
    std::uint64_t seed = 1;
};

// Exponential height fog. Extinction is density * exp(-heightFalloff * (y - referenceHeight)).
struct Fog {
    glm::vec3 color{0};        // Linear in-scattered radiance, same units as material emission.
    float density = 0;         // Extinction in 1/m at the reference height, [0,10]. Zero disables.
    float heightFalloff = 0;   // 1/m in [0,10]. Zero is uniform.
    float referenceHeight = 0; // m
    float start = 0;           // Fog-free distance from the eye in m.
    float maxOpacity = 1;      // [0,1]
};

// Brightness and centre of a set of sprites, for driving a host light.
struct Glow {
    glm::vec3 position{0};
    float intensity = 0; // Mean alpha-weighted luminance per slot in [0,1].
};

struct View {
    glm::vec3 eye{0}, forward{0, 0, -1}, up{0, 1, 0};
    bool parallel = false; // Orthographic. Sprites face the view axis and distance is measured along it.
    [[nodiscard]] static View from(const Perspective& camera) {
        return {camera.eye, camera.forward, camera.up, camera.orthographic()};
    }
};

// Per-write drawing controls. nearFade fades sprites closer than this many
// metres to the eye. Sprites below minAlpha after fading are skipped.
struct Shade {
    const Fog* fog = nullptr;
    float nearFade = 0;
    float minAlpha = 1.f / 512;
};

struct Written {
    std::uint32_t quads = 0;   // Written this call.
    std::uint32_t dropped = 0; // Visible sprites beyond capacity, farthest first.
    std::uint32_t faded = 0;   // Skipped below minAlpha or with zero size.
};

// One reserved draw. The node must have an identity world transform.
struct Layer {
    std::uint32_t node = 0;
    std::uint32_t material = 0;
    std::uint32_t capacity = 0; // Quads, [1,262144].
    bool castsShadow = false;
};

namespace detail {
using fx::detail::finite;

[[noreturn]] inline void fail(const char* message) {
    throw std::invalid_argument(message);
}
inline void require(bool ok, const char* message) {
    if (!ok)
        fail(message);
}
// NaN compares false and is rejected.
[[nodiscard]] inline bool within(float v, float lo, float hi) noexcept {
    return v >= lo && v <= hi;
}
[[nodiscard]] inline bool within(glm::vec3 v, float lo, float hi) noexcept {
    return within(v.x, lo, hi) && within(v.y, lo, hi) && within(v.z, lo, hi);
}
[[nodiscard]] inline bool unitColor(glm::vec4 c) noexcept {
    return within(c.x, 0, 1) && within(c.y, 0, 1) && within(c.z, 0, 1) && within(c.w, 0, 1);
}
[[nodiscard]] inline float smooth(float e0, float e1, float x) noexcept {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
[[nodiscard]] inline float h01(std::uint64_t seed, std::uint64_t id, std::uint32_t channel) noexcept {
    return fx::detail::hash01(seed, id, channel);
}

inline void validateTime(double seconds) {
    require(seconds >= 0 && seconds <= maxSeconds, "weather.seconds must be in [0,1000000000]");
}
inline void validateAtlas(const Atlas& a) {
    require(finite(a.uvMin) && finite(a.uvMax) && std::abs(a.uvMin.x) <= 1e4f &&
                std::abs(a.uvMin.y) <= 1e4f && std::abs(a.uvMax.x) <= 1e4f && std::abs(a.uvMax.y) <= 1e4f,
            "weather.atlas UVs must be finite in [-10000,10000]");
    require(a.columns >= 1 && a.columns <= maxAtlasCells && a.rows >= 1 && a.rows <= maxAtlasCells,
            "weather.atlas columns and rows must be in [1,64]");
}
inline void validateFade(const Fade& f) {
    require(within(f.in, 0, 1) && within(f.out, 0, 1) && f.in + f.out <= 1.f && within(f.edge, 0, 1),
            "weather.fade in and out must be nonnegative with in + out <= 1, edge in [0,1]");
}
inline void validateLifetime(float lo, float hi) {
    require(within(lo, .01f, 3600) && within(hi, lo, 3600),
            "weather.lifetime must be ordered in [0.01,3600] s");
}
inline void validateFacing(Facing f, float streakSeconds, float spin) {
    require(f == Facing::camera || f == Facing::streak, "weather.facing must be camera or streak");
    require(within(streakSeconds, 0, 10), "weather.streakSeconds must be in [0,10]");
    require(within(spin, 0, 100), "weather.spin must be in [0,100] rad/s");
}

[[nodiscard]] inline glm::vec4 cell(const Atlas& a, std::uint32_t frame) noexcept {
    const glm::vec2 grid(float(a.columns), float(a.rows));
    const glm::vec2 step = (a.uvMax - a.uvMin) / grid;
    const glm::vec2 at(float(frame % a.columns), float(frame / a.columns));
    const glm::vec2 lo = a.uvMin + step * at;
    return {lo, lo + step};
}

[[nodiscard]] inline float lifeFade(const Fade& f, float u) noexcept {
    float a = 1;
    if (f.in > 0)
        a *= std::clamp(u / f.in, 0.f, 1.f);
    if (f.out > 0)
        a *= std::clamp((1.f - u) / f.out, 0.f, 1.f);
    return a;
}

// Each slot repeats with its own lifetime and phase. The cycle index makes
// every respawn independent. Slots occupy the low 20 bits of the key.
struct Cycle {
    std::uint64_t key;
    float age, lifetime, u;
};
[[nodiscard]] inline Cycle cycle(std::uint64_t seed, std::uint32_t slot, float lo, float hi,
                                 double seconds) noexcept {
    const float lifetime = fx::detail::hashRange(seed, slot, 1, lo, hi);
    const double period = lifetime;
    const double s = seconds + h01(seed, slot, 2) * period;
    const double n = std::floor(s / period);
    const double age = std::clamp(s - n * period, 0.0, period);
    const auto u = static_cast<float>(std::min(age / period, 1.0 - 1e-7));
    return {(static_cast<std::uint64_t>(n) << 20) | slot, static_cast<float>(age), lifetime, u};
}

// Unit vectors perpendicular to a unit axis.
[[nodiscard]] inline std::pair<glm::vec3, glm::vec3> across(glm::vec3 axis) noexcept {
    const glm::vec3 reference = std::abs(axis.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 e1 = glm::normalize(glm::cross(reference, axis));
    return {e1, glm::cross(axis, e1)};
}

inline void validateShelters(std::span<const Box> shelters) {
    require(shelters.size() <= maxShelters, "weather.shelters supports at most 64 boxes");
    for (const auto& b : shelters)
        require(within(b.minimum, -maxCoordinate, maxCoordinate) &&
                    within(b.maximum, -maxCoordinate, maxCoordinate) &&
                    glm::all(glm::lessThanEqual(b.minimum, b.maximum)),
                "weather.shelter boxes must be finite and ordered within 1000000 m");
}

[[nodiscard]] inline bool sheltered(std::span<const Box> shelters, glm::vec3 p) noexcept {
    for (const auto& b : shelters)
        if (glm::all(glm::greaterThanEqual(p, b.minimum)) && glm::all(glm::lessThanEqual(p, b.maximum)))
            return true;
    return false;
}

// Optical depth integral of the exponential height medium from start to the
// point, evaluated in the log domain so neither altitude extreme overflows.
[[nodiscard]] inline float transmittance(float density, float falloff, float reference, float start,
                                         float maxOpacity, glm::vec3 eye, glm::vec3 point) noexcept {
    if (!(density > 0.f) || !(maxOpacity > 0.f))
        return 1.f;
    const glm::dvec3 d = glm::dvec3(point) - glm::dvec3(eye);
    const double distance = glm::length(d);
    if (!(distance > double(start)) || !std::isfinite(distance))
        return 1.f;
    const glm::dvec3 dir = d / distance;
    const double length = distance - double(start);
    const double k = falloff;
    const double height = double(eye.y) + dir.y * double(start) - double(reference);
    const double x = k * dir.y * length;
    double logShape;
    if (std::abs(x) < 1e-6)
        logShape = -.5 * x;
    else if (x > 0)
        logShape = std::log(-std::expm1(-x)) - std::log(x);
    else
        logShape = -x + std::log(-std::expm1(x)) - std::log(-x);
    const double logDepth = std::log(double(density)) + std::log(length) - k * height + logShape;
    const double t = std::exp(-std::exp(std::min(logDepth, 700.0)));
    return static_cast<float>(std::max(t, 1.0 - double(maxOpacity)));
}

inline void validateView(const View& view, glm::vec3& forward) {
    require(within(view.eye, -maxCoordinate, maxCoordinate) && finite(view.forward) && finite(view.up),
            "weather.view requires a finite eye within 1000000 m and finite directions");
    const float f2 = glm::dot(view.forward, view.forward), u2 = glm::dot(view.up, view.up);
    require(f2 > 1e-12f && u2 > 1e-12f && std::isfinite(f2) && std::isfinite(u2),
            "weather.view forward and up must be nonzero");
    forward = view.forward * glm::inversesqrt(f2);
}

inline void validateSprite(const Sprite& s) {
    require(within(s.position, -2 * maxCoordinate, 2 * maxCoordinate) && within(s.velocity, -1e4f, 1e4f) &&
                within(s.size.x, 0, 1e4f) && within(s.size.y, 0, 1e4f) && std::isfinite(s.rotation) &&
                finite(s.color) && finite(s.uv) && std::isfinite(s.heat) &&
                (s.facing == Facing::camera || s.facing == Facing::streak),
            "weather.sprite requires finite position, velocity, colour and UVs with size in [0,10000] m");
}
} // namespace detail

// ---------------------------------------------------------------------------
// Fog

inline void validate(const Fog& fog) {
    using namespace detail;
    require(within(fog.color, 0, 65504), "weather.fog.color must be in [0,65504]");
    require(within(fog.density, 0, 10), "weather.fog.density must be in [0,10] 1/m");
    require(within(fog.heightFalloff, 0, 10), "weather.fog.heightFalloff must be in [0,10] 1/m");
    require(within(fog.referenceHeight, -maxCoordinate, maxCoordinate),
            "weather.fog.referenceHeight must be in [-1000000,1000000] m");
    require(within(fog.start, 0, maxCoordinate), "weather.fog.start must be in [0,1000000] m");
    require(within(fog.maxOpacity, 0, 1), "weather.fog.maxOpacity must be in [0,1]");
}

// Fraction of radiance from point that reaches eye, in [1 - maxOpacity, 1].
[[nodiscard]] inline float transmittance(const Fog& fog, glm::vec3 eye, glm::vec3 point) {
    validate(fog);
    detail::require(detail::finite(eye) && detail::finite(point), "weather.fog requires finite positions");
    return detail::transmittance(fog.density, fog.heightFalloff, fog.referenceHeight, fog.start,
                                 fog.maxOpacity, eye, point);
}

// radiance * T + color * (1 - T).
[[nodiscard]] inline glm::vec3 apply(const Fog& fog, glm::vec3 eye, glm::vec3 point, glm::vec3 radiance) {
    const float t = transmittance(fog, eye, point);
    return radiance * t + fog.color * (1.f - t);
}

// Constant block for an optional full-screen pass over the scene depth. Each
// matrix column is one float4, matching Transform in types.slang.
struct alignas(16) FogConstants {
    glm::mat4 inverseViewProjection{1};
    glm::vec4 eyeStart{0};     // xyz eye, w start
    glm::vec4 colorOpacity{0}; // rgb in-scatter, w maxOpacity
    glm::vec4 medium{0};       // density, heightFalloff, referenceHeight, enabled
};
static_assert(sizeof(FogConstants) == 112 && offsetof(FogConstants, eyeStart) == 64 &&
              offsetof(FogConstants, medium) == 96);

// Pass a null fog to disable the pass without rebinding it.
[[nodiscard]] inline FogConstants constants(const Fog* fog, const FrameView& view) {
    FogConstants c;
    c.inverseViewProjection = view.inverseVP;
    c.eyeStart = glm::vec4(glm::vec3(view.eyeTime), 0);
    if (!fog)
        return c;
    validate(*fog);
    c.eyeStart.w = fog->start;
    c.colorOpacity = glm::vec4(fog->color, fog->maxOpacity);
    c.medium = {fog->density, fog->heightFalloff, fog->referenceHeight, fog->density > 0 ? 1.f : 0.f};
    return c;
}

// CPU reference of the pass for one pixel. uv has a top-left origin and depth
// is the [0,1] value from the same jittered projection.
[[nodiscard]] inline glm::vec3 resolve(const FogConstants& c, glm::vec2 uv, float depth, glm::vec3 radiance) {
    if (!(c.medium.w > 0))
        return radiance;
    const glm::vec4 ndc(uv.x * 2 - 1, 1 - uv.y * 2, depth, 1);
    const glm::vec4 h = c.inverseViewProjection * ndc;
    if (!(std::abs(h.w) > 1e-20f))
        return radiance;
    const glm::vec3 point = glm::vec3(h) / h.w;
    if (!detail::finite(point))
        return radiance;
    const float t = detail::transmittance(c.medium.x, c.medium.y, c.medium.z, c.eyeStart.w, c.colorOpacity.w,
                                          glm::vec3(c.eyeStart), point);
    return radiance * t + glm::vec3(c.colorOpacity) * (1.f - t);
}

// ---------------------------------------------------------------------------
// Simulation

inline void validate(const Field& f) {
    using namespace detail;
    require(f.count <= maxSlots, "weather.field.count must be in [0,262144]");
    require(within(f.density, 0, 1), "weather.field.density must be in [0,1]");
    require(within(f.halfExtent, 1e-3f, 1e4f), "weather.field.halfExtent must be in [0.001,10000] m");
    require(within(f.velocity, -1000, 1000) && within(f.velocityJitter, 0, 1000) && within(f.wind, -100, 100),
            "weather.field velocity in [-1000,1000], jitter in [0,1000] and wind in [-100,100] m/s");
    require(within(f.sway, 0, 100) && within(f.swayFrequency, 0, 100),
            "weather.field.sway must be in [0,100] m and swayFrequency in [0,100] Hz");
    validateLifetime(f.minLifetime, f.maxLifetime);
    require(f.size.x > 0 && f.size.y > 0 && f.size.x <= 100 && f.size.y <= 100,
            "weather.field.size must be in (0,100] m");
    require(within(f.sizeVariation, 0, .999f), "weather.field.sizeVariation must be in [0,1)");
    validateFacing(f.facing, f.streakSeconds, f.spin);
    require(unitColor(f.color), "weather.field.color must be in [0,1]");
    require(within(f.brightnessVariation, 0, 1), "weather.field.brightnessVariation must be in [0,1]");
    validateFade(f.fade);
    validateAtlas(f.atlas);
}

inline void validate(const Plume& p) {
    using namespace detail;
    require(p.count <= maxSlots, "weather.plume.count must be in [0,262144]");
    require(within(p.density, 0, 1), "weather.plume.density must be in [0,1]");
    require(within(p.origin, -maxCoordinate, maxCoordinate), "weather.plume.origin must be within 1000000 m");
    require(finite(p.axis) && std::abs(glm::length(p.axis) - 1.f) <= 1e-3f,
            "weather.plume.axis must be unit length");
    require(within(p.radius, 0, 100), "weather.plume.radius must be in [0,100] m");
    require(within(p.minSpeed, -1000, 1000) && within(p.maxSpeed, p.minSpeed, 1000),
            "weather.plume speeds must be ordered in [-1000,1000] m/s");
    require(within(p.spread, 0, 1000) && within(p.taper, -100, 100),
            "weather.plume.spread must be in [0,1000] m/s and taper in [-100,100] 1/s");
    require(within(p.buoyancy, -1000, 1000) && within(p.drag, 0, 1000) && within(p.wind, -100, 100),
            "weather.plume buoyancy in [-1000,1000] m/s^2, drag in [0,1000] 1/s, wind in [-100,100] m/s");
    require(within(p.turbulence, 0, 100) && within(p.turbulenceFrequency, 0, 100),
            "weather.plume.turbulence must be in [0,100] m and its frequency in [0,100] Hz");
    validateLifetime(p.minLifetime, p.maxLifetime);
    if (p.count)
        require(p.keyCount >= 1, "weather.plume requires at least one key");
    require(p.keyCount <= maxKeys, "weather.plume.keyCount must be in [0,8]");
    for (std::uint32_t i = 0; i < p.keyCount; ++i) {
        const auto& k = p.keys[i];
        require(within(k.at, 0, 1) && (i == 0 || k.at > p.keys[i - 1].at),
                "weather.plume.keys must have strictly increasing at in [0,1]");
        require(unitColor(k.color) && within(k.size, 0, 100),
                "weather.plume.keys need colour in [0,1] and size in [0,100] m");
    }
    require(within(p.sizeVariation, 0, .999f), "weather.plume.sizeVariation must be in [0,1)");
    require(within(p.flicker, 0, 1) && within(p.flickerFrequency, 0, 100),
            "weather.plume.flicker must be in [0,1] and its frequency in [0,100] Hz");
    validateFacing(p.facing, p.streakSeconds, p.spin);
    validateFade(p.fade);
    validateAtlas(p.atlas);
}

// Append the live sprites of a field at an absolute time. The wrapping box is
// centred on anchor. Returns the number appended. On failure out is unchanged.
inline std::uint32_t evaluate(const Field& f, double seconds, glm::vec3 anchor, std::vector<Sprite>& out,
                              std::span<const Box> shelters = {}) {
    using namespace detail;
    validate(f);
    validateTime(seconds);
    require(within(anchor, -maxCoordinate, maxCoordinate), "weather.anchor must be within 1000000 m");
    validateShelters(shelters);
    if (!f.count || !(f.density > 0))
        return 0;

    const auto before = out.size();
    try {
        out.reserve(before + f.count);
        const glm::vec3 mean = f.velocity + f.wind;
        const float mean2 = glm::dot(mean, mean);
        const glm::vec3 fall = mean2 > 1e-12f ? mean * glm::inversesqrt(mean2) : glm::vec3(0, -1, 0);
        const auto [e1, e2] = across(fall);
        const glm::dvec3 half(f.halfExtent), span = half * 2.0, centre(anchor);
        const std::uint32_t frames = f.atlas.columns * f.atlas.rows;
        const float omega = 2 * std::numbers::pi_v<float> * f.swayFrequency;
        constexpr float tau = 2 * std::numbers::pi_v<float>;

        for (std::uint32_t slot = 0; slot < f.count; ++slot) {
            if (h01(f.seed, slot, 0) >= f.density)
                continue;
            const auto c = cycle(f.seed, slot, f.minLifetime, f.maxLifetime, seconds);
            const auto h = [&](std::uint32_t channel) { return h01(f.seed, c.key, channel); };

            const glm::dvec3 p0{(2 * h(10) - 1) * half.x, (2 * h(11) - 1) * half.y, (2 * h(12) - 1) * half.z};
            const glm::vec3 v =
                mean + glm::vec3(2 * h(13) - 1, 2 * h(14) - 1, 2 * h(15) - 1) * f.velocityJitter;
            const float phase = tau * h(16);
            const float amplitude = f.sway * (.5f + .5f * h(17));
            const float angle = omega * c.age + phase;
            const glm::vec3 drift = amplitude * (e1 * (std::sin(angle) - std::sin(phase)) +
                                                 e2 * (std::cos(angle) - std::cos(phase)));
            const glm::vec3 driftVelocity = amplitude * omega * (e1 * std::cos(angle) - e2 * std::sin(angle));

            // Wrap world motion into the box. A moving anchor never drags particles.
            glm::dvec3 d = p0 + glm::dvec3(v) * double(c.age) + glm::dvec3(drift) - centre;
            d -= span * glm::floor((d + half) / span);
            const glm::vec3 position = anchor + glm::vec3(d);
            if (!shelters.empty() && sheltered(shelters, position))
                continue;

            float alpha = f.color.a * lifeFade(f.fade, c.u);
            if (f.fade.edge > 0) {
                const glm::dvec3 inside = 1.0 - glm::abs(d) / half;
                const float margin = static_cast<float>(std::min({inside.x, inside.y, inside.z}));
                alpha *= smooth(0, f.fade.edge, margin);
            }
            if (!(alpha > 0))
                continue;

            Sprite s;
            s.position = position;
            s.velocity = v + driftVelocity;
            s.size = f.size * (1 + f.sizeVariation * (2 * h(18) - 1));
            if (f.facing == Facing::streak)
                s.size.y = std::max(s.size.y, glm::length(s.velocity) * f.streakSeconds);
            else
                s.rotation = tau * h(19) + f.spin * (2 * h(20) - 1) * c.age;
            s.color = glm::vec4(glm::vec3(f.color) * (1 - f.brightnessVariation * h(21)), alpha);
            s.uv = cell(f.atlas, std::min(frames - 1, static_cast<std::uint32_t>(h(22) * float(frames))));
            s.facing = f.facing;
            out.push_back(s);
        }
    } catch (...) {
        out.resize(before);
        throw;
    }
    return static_cast<std::uint32_t>(out.size() - before);
}

namespace detail {
struct Look {
    glm::vec4 color;
    float size;
};
[[nodiscard]] inline Look sampleKeys(const Plume& p, float u) noexcept {
    const auto* k = p.keys.data();
    const auto n = p.keyCount;
    if (u <= k[0].at)
        return {k[0].color, k[0].size};
    for (std::uint32_t i = 1; i < n; ++i)
        if (u <= k[i].at) {
            const float t = (u - k[i - 1].at) / (k[i].at - k[i - 1].at);
            return {glm::mix(k[i - 1].color, k[i].color, t), glm::mix(k[i - 1].size, k[i].size, t)};
        }
    return {k[n - 1].color, k[n - 1].size};
}
} // namespace detail

// Append the live sprites of a plume at an absolute time. Returns the number
// appended. On failure out is unchanged.
inline std::uint32_t evaluate(const Plume& p, double seconds, std::vector<Sprite>& out) {
    using namespace detail;
    validate(p);
    validateTime(seconds);
    if (!p.count || !(p.density > 0))
        return 0;

    const auto before = out.size();
    try {
        out.reserve(before + p.count);
        const glm::vec3 axis = glm::normalize(p.axis);
        const auto [e1, e2] = across(axis);
        const glm::vec3 lift = axis * p.buoyancy;
        const std::uint32_t frames = p.atlas.columns * p.atlas.rows;
        constexpr float tau = 2 * std::numbers::pi_v<float>;
        const glm::vec3 terminal = p.drag > 0 ? p.wind + lift / p.drag : glm::vec3(0);

        for (std::uint32_t slot = 0; slot < p.count; ++slot) {
            if (h01(p.seed, slot, 0) >= p.density)
                continue;
            const auto c = cycle(p.seed, slot, p.minLifetime, p.maxLifetime, seconds);
            const auto h = [&](std::uint32_t channel) { return h01(p.seed, c.key, channel); };

            const float r = p.radius * std::sqrt(h(10)), a = tau * h(11);
            const glm::vec3 offset = (e1 * std::cos(a) + e2 * std::sin(a)) * r;
            const float b = tau * h(13), lateral = p.spread * std::sqrt(h(14));
            const glm::vec3 v0 = axis * glm::mix(p.minSpeed, p.maxSpeed, h(12)) +
                                 (e1 * std::cos(b) + e2 * std::sin(b)) * lateral - offset * p.taper;

            // Closed form of dv/dt = lift + drag * (wind - v).
            const float t = c.age;
            glm::vec3 position, velocity;
            if (p.drag > 0) {
                const float decay = static_cast<float>(-std::expm1(-double(p.drag) * t));
                position = p.origin + offset + terminal * t + (v0 - terminal) * (decay / p.drag);
                velocity = terminal + (v0 - terminal) * (1 - decay);
            } else {
                position = p.origin + offset + v0 * t + lift * (.5f * t * t);
                velocity = v0 + lift * t;
            }
            if (p.turbulence > 0) {
                const float w = tau * p.turbulenceFrequency;
                const float amplitude = p.turbulence * c.u;
                const float q1 = w * t + tau * h(15), q2 = w * t + tau * h(16);
                position += amplitude * (e1 * std::sin(q1) + e2 * std::cos(q2));
                velocity += amplitude * w * (e1 * std::cos(q1) - e2 * std::sin(q2)) +
                            (p.turbulence / c.lifetime) * (e1 * std::sin(q1) + e2 * std::cos(q2));
            }

            const auto look = sampleKeys(p, c.u);
            const float alpha = look.color.a * lifeFade(p.fade, c.u);
            const float size = look.size * (1 + p.sizeVariation * (2 * h(17) - 1));
            if (!(alpha > 0) || !(size > 0))
                continue;
            float bright = 1;
            if (p.flicker > 0)
                bright -= p.flicker * (.5f + .5f * std::sin(tau * (p.flickerFrequency * t + h(18))));

            Sprite s;
            s.position = position;
            s.velocity = velocity;
            s.size = {size, size};
            if (p.facing == Facing::streak)
                s.size.y = std::max(size, glm::length(velocity) * p.streakSeconds);
            else
                s.rotation = tau * h(19) + p.spin * (2 * h(20) - 1) * t;
            s.color = glm::vec4(glm::vec3(look.color) * bright, alpha);
            const auto frame = p.flipbook ? static_cast<std::uint32_t>(c.u * float(frames))
                                          : static_cast<std::uint32_t>(h(21) * float(frames));
            s.uv = cell(p.atlas, std::min(frames - 1, frame));
            s.facing = p.facing;
            s.heat = 1 - c.u;
            out.push_back(s);
        }
    } catch (...) {
        out.resize(before);
        throw;
    }
    return static_cast<std::uint32_t>(out.size() - before);
}

// Alpha-weighted luminance centre and mean per slot. Pass the slot count of
// the evaluated spec so intensity follows density as well as fading.
[[nodiscard]] inline Glow glow(std::span<const Sprite> sprites, std::uint32_t slots) {
    detail::require(slots <= maxSlots, "weather.glow slots must be in [0,262144]");
    double sum = 0;
    glm::dvec3 centre{0};
    for (const auto& s : sprites) {
        detail::validateSprite(s);
        const glm::vec4 c = glm::clamp(s.color, glm::vec4(0), glm::vec4(1));
        const double w = double(c.a) * (.2126 * c.r + .7152 * c.g + .0722 * c.b);
        sum += w;
        centre += glm::dvec3(s.position) * w;
    }
    Glow g;
    if (sum > 0) {
        g.position = glm::vec3(centre / sum);
        g.intensity = slots ? static_cast<float>(std::min(1.0, sum / slots)) : 0.f;
    }
    return g;
}

// ---------------------------------------------------------------------------
// Drawing

// Fixed quad ranges at the scene tail, one draw per layer. Attach before
// constructing a Renderer or device. Each write updates vertices and bounds
// in place and publish advances scene.deform.revision once per frame.
class Stage {
    struct Item {
        float depth, alpha;
        std::uint32_t index;
    };
    struct Slot {
        Layer layer;
        std::uint32_t draw = 0, firstVertex = 0, firstIndex = 0, used = 0;
        std::uint32_t touched = 0; // Leading quads changed since the last publish.
        float brightness = 1;
        bool enabled = true;
        Written last{};
    };
    std::vector<Slot> slots_;
    std::vector<Item> order_;
    std::uint32_t firstDraw_ = 0, firstVertex_ = 0, endVertex_ = 0;

    static Vertex rest(glm::vec3 p) noexcept { return {p, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {0, 0, 0, 0}}; }

    static bool identity(const glm::mat4& m) noexcept {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!(std::abs(m[c][r] - (c == r ? 1.f : 0.f)) <= 1e-6f))
                    return false;
        return true;
    }

    Slot& slot(std::size_t layer) {
        detail::require(layer < slots_.size(), "weather.stage layer index is out of range");
        return slots_[layer];
    }
    const Slot& slot(std::size_t layer) const {
        detail::require(layer < slots_.size(), "weather.stage layer index is out of range");
        return slots_[layer];
    }

    // Collapse [from, used) to zero-area quads with zero alpha.
    static void collapse(Scene& scene, Slot& s, std::uint32_t from, glm::vec3 at) {
        for (std::uint32_t q = from; q < s.used; ++q)
            for (std::uint32_t k = 0; k < 4; ++k)
                scene.vertices[std::size_t(s.firstVertex) + 4 * q + k] = rest(at);
        s.touched = std::max({s.touched, s.used, from});
        s.used = from;
    }

    static void release(Scene& scene, Slot& s, glm::vec3 at) {
        if (!s.used)
            return;
        collapse(scene, s, 0, at);
        auto& d = scene.draws[s.draw];
        d.minimum = d.maximum = at;
    }

  public:
    Stage() = default;
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
    Stage(Stage&&) noexcept = default;
    Stage& operator=(Stage&&) noexcept = default;

    // Append one draw per layer and fixed quad indices. If the scene has no
    // deformation range the stage starts one. Otherwise the new draws join the
    // existing tail. On failure the scene is unchanged.
    [[nodiscard]] static Stage attach(Scene& scene, std::span<const Layer> layers) {
        using detail::require;
        require(!layers.empty() && layers.size() <= maxLayers, "weather.stage requires 1 to 64 layers");
        std::uint64_t quads = 0;
        for (const auto& l : layers) {
            require(l.capacity >= 1 && l.capacity <= maxSlots,
                    "weather.layer.capacity must be in [1,262144] quads");
            require(l.node < scene.nodes.size(), "weather.layer.node is out of range");
            require(l.material < scene.materials.size(), "weather.layer.material is out of range");
            require(identity(scene.nodes[l.node].world),
                    "weather.layer.node needs an identity world transform, call scene.updateWorld first");
            quads += l.capacity;
        }
        const auto& deform = scene.deform;
        const bool unused = deform.firstDraw == UINT32_MAX && deform.firstVertex == UINT32_MAX;
        require(unused ||
                    (deform.firstDraw < scene.draws.size() && deform.firstVertex < scene.vertices.size()),
                "weather.stage requires an unused or valid deformation range");
        const std::uint64_t limit = INT32_MAX;
        require(scene.vertices.size() + quads * 4 <= limit && scene.indices.size() + quads * 6 <= limit &&
                    scene.draws.size() + layers.size() <= 65536,
                "weather.stage would exceed scene vertex, index or draw limits");

        Stage stage;
        stage.slots_.reserve(layers.size());
        const auto v0 = scene.vertices.size(), i0 = scene.indices.size(), d0 = scene.draws.size();
        const auto oldDraw = deform.firstDraw, oldVertex = deform.firstVertex;
        try {
            scene.vertices.reserve(v0 + quads * 4);
            scene.indices.reserve(i0 + quads * 6);
            scene.draws.reserve(d0 + layers.size());
            for (const auto& l : layers) {
                Slot s;
                s.layer = l;
                s.draw = static_cast<std::uint32_t>(scene.draws.size());
                s.firstVertex = static_cast<std::uint32_t>(scene.vertices.size());
                s.firstIndex = static_cast<std::uint32_t>(scene.indices.size());
                for (std::uint32_t q = 0; q < l.capacity; ++q) {
                    const auto base = s.firstVertex + 4 * q;
                    for (std::uint32_t k = 0; k < 4; ++k)
                        scene.vertices.push_back(rest(glm::vec3(0)));
                    for (std::uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                        scene.indices.push_back(base + k);
                }
                scene.draws.push_back(
                    {l.node, l.material, s.firstIndex, l.capacity * 6, glm::vec3(0), glm::vec3(0)});
                stage.slots_.push_back(s);
            }
            if (unused) {
                scene.deform.firstDraw = static_cast<std::uint32_t>(d0);
                scene.deform.firstVertex = static_cast<std::uint32_t>(v0);
            }
        } catch (...) {
            scene.vertices.resize(v0);
            scene.indices.resize(i0);
            scene.draws.resize(d0);
            scene.deform.firstDraw = oldDraw;
            scene.deform.firstVertex = oldVertex;
            throw;
        }
        stage.firstDraw_ = static_cast<std::uint32_t>(d0);
        stage.firstVertex_ = static_cast<std::uint32_t>(v0);
        stage.endVertex_ = static_cast<std::uint32_t>(scene.vertices.size());
        return stage;
    }

    [[nodiscard]] std::size_t size() const noexcept { return slots_.size(); }
    [[nodiscard]] std::uint32_t draw(std::size_t layer) const { return slot(layer).draw; }
    [[nodiscard]] std::uint32_t firstVertex(std::size_t layer) const { return slot(layer).firstVertex; }
    [[nodiscard]] std::uint32_t capacity(std::size_t layer) const { return slot(layer).layer.capacity; }
    [[nodiscard]] std::uint32_t used(std::size_t layer) const { return slot(layer).used; }
    [[nodiscard]] Written last(std::size_t layer) const { return slot(layer).last; }
    [[nodiscard]] bool enabled(std::size_t layer) const { return slot(layer).enabled; }
    [[nodiscard]] float brightness(std::size_t layer) const { return slot(layer).brightness; }
    [[nodiscard]] bool owns(unsigned drawId) const noexcept {
        return !slots_.empty() && drawId >= firstDraw_ && drawId - firstDraw_ < slots_.size();
    }
    // Sort scratch retained between frames. It grows only with the sprite count.
    [[nodiscard]] std::size_t scratchBytes() const noexcept { return order_.capacity() * sizeof(Item); }

    // Throws std::logic_error when the scene no longer has the attached topology.
    void verify(const Scene& scene) const {
        if (slots_.empty())
            throw std::logic_error("weather.stage is empty, call Stage::attach first");
        const bool tail = scene.deform.firstDraw <= firstDraw_ && scene.deform.firstVertex <= firstVertex_;
        if (!tail || scene.draws.size() < std::size_t(firstDraw_) + slots_.size() ||
            scene.vertices.size() < endVertex_)
            throw std::logic_error(
                "weather.stage no longer matches the scene, attach again after rebuilding");
        for (const auto& s : slots_) {
            const auto& d = scene.draws[s.draw];
            if (d.node != s.layer.node || d.material != s.layer.material || d.firstIndex != s.firstIndex ||
                d.indexCount != s.layer.capacity * 6 ||
                scene.indices.size() < std::size_t(s.firstIndex) + 6 ||
                scene.indices[s.firstIndex] != s.firstVertex)
                throw std::logic_error(
                    "weather.stage no longer matches the scene, attach again after rebuilding");
        }
    }

    // Disabling collapses the layer at once so no path keeps stale quads.
    void enable(Scene& scene, std::size_t layer, bool on) {
        auto& s = slot(layer);
        verify(scene);
        s.enabled = on;
        if (!on) {
            const auto& d = scene.draws[s.draw];
            release(scene, s, (d.minimum + d.maximum) * .5f);
            s.last = {};
        }
    }

    // Linear multiplier on the material base colour, e.g. for HDR flames or a flicker light.
    void setBrightness(std::size_t layer, float value) {
        detail::require(detail::within(value, 0, 65504), "weather.stage brightness must be in [0,65504]");
        slot(layer).brightness = value;
    }

    // Replace a layer's quads with the given sprites, sorted back to front.
    // Beyond capacity the nearest sprites are kept. On failure nothing changes.
    Written write(Scene& scene, std::size_t layer, std::span<const Sprite> sprites, const View& view,
                  const Shade& shade = {}) {
        using namespace detail;
        auto& s = slot(layer);
        verify(scene);
        glm::vec3 forward;
        validateView(view, forward);
        require(within(shade.nearFade, 0, 1e4f) && within(shade.minAlpha, 0, 1),
                "weather.shade nearFade must be in [0,10000] m and minAlpha in [0,1]");
        if (shade.fog)
            validate(*shade.fog);
        require(sprites.size() < std::size_t(UINT32_MAX), "weather.stage received too many sprites");
        for (const auto& sprite : sprites)
            validateSprite(sprite);
        if (!s.enabled) {
            release(scene, s, view.eye);
            s.last = {};
            return {};
        }

        Written result;
        order_.clear();
        order_.reserve(sprites.size());
        for (std::uint32_t i = 0; i < sprites.size(); ++i) {
            const auto& sp = sprites[i];
            const float depth = glm::dot(sp.position - view.eye, forward);
            const glm::vec3 origin = view.parallel ? sp.position - forward * depth : view.eye;
            float alpha = std::clamp(sp.color.a, 0.f, 1.f);
            if (shade.fog)
                alpha *=
                    transmittance(shade.fog->density, shade.fog->heightFalloff, shade.fog->referenceHeight,
                                  shade.fog->start, shade.fog->maxOpacity, origin, sp.position);
            if (shade.nearFade > 0)
                alpha *= smooth(0, shade.nearFade, glm::distance(origin, sp.position));
            if (!(alpha > 0) || alpha < shade.minAlpha || !(sp.size.x > 0 && sp.size.y > 0)) {
                ++result.faded;
                continue;
            }
            order_.push_back({depth, alpha, i});
        }
        const auto nearer = [](const Item& a, const Item& b) {
            return a.depth != b.depth ? a.depth < b.depth : a.index < b.index;
        };
        if (order_.size() > s.layer.capacity) {
            std::nth_element(order_.begin(), order_.begin() + s.layer.capacity, order_.end(), nearer);
            result.dropped = static_cast<std::uint32_t>(order_.size() - s.layer.capacity);
            order_.resize(s.layer.capacity);
        }
        std::sort(order_.begin(), order_.end(), [&](const Item& a, const Item& b) { return nearer(b, a); });

        const Billboard parallel = Billboard::facing(-forward, view.up);
        glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
        auto* out = scene.vertices.data() + s.firstVertex;
        std::uint32_t q = 0;
        for (const auto& item : order_) {
            const auto& sp = sprites[item.index];
            const glm::vec3 toEye = view.parallel ? -forward : view.eye - sp.position;
            Billboard basis = glm::dot(toEye, toEye) > 1e-12f ? Billboard::facing(toEye, view.up) : parallel;
            glm::vec3 centre = sp.position;
            glm::vec2 half = sp.size * .5f;
            bool aligned = false;
            if (sp.facing == Facing::streak) {
                const float speed2 = glm::dot(sp.velocity, sp.velocity);
                if (speed2 > 1e-12f) {
                    const glm::vec3 axis = sp.velocity * glm::inversesqrt(speed2);
                    if (const auto b = Billboard::axial(axis, toEye)) {
                        basis = *b;
                        centre -= axis * half.y; // The head leads and the tail trails.
                        aligned = true;
                    }
                }
                if (!aligned)
                    half.y = half.x; // Seen end-on, draw the cross-section.
            }
            glm::vec3 r = basis.right, u = basis.up;
            if (!aligned && sp.rotation != 0) {
                const float c = std::cos(sp.rotation), sn = std::sin(sp.rotation);
                r = basis.right * c + basis.up * sn;
                u = -basis.right * sn + basis.up * c;
            }
            const glm::vec2 uvMin(sp.uv.x, sp.uv.y), uvMax(sp.uv.z, sp.uv.w);
            const glm::vec4 tangent = fx::detail::computeTangent(basis.normal, r, u, uvMin, uvMax);
            const glm::vec4 color(glm::clamp(glm::vec3(sp.color), glm::vec3(0), glm::vec3(1)), item.alpha);
            const glm::vec3 hx = r * half.x, hy = u * half.y;
            const std::array<glm::vec3, 4> corners{centre - hx - hy, centre + hx - hy, centre + hx + hy,
                                                   centre - hx + hy};
            const std::array<glm::vec2, 4> uvs{uvMin, glm::vec2(uvMax.x, uvMin.y), uvMax,
                                               glm::vec2(uvMin.x, uvMax.y)};
            for (std::uint32_t k = 0; k < 4; ++k) {
                out[4 * q + k] = {corners[k], basis.normal, uvs[k], tangent, color};
                lo = glm::min(lo, corners[k]);
                hi = glm::max(hi, corners[k]);
            }
            ++q;
        }
        result.quads = q;
        const glm::vec3 at = q ? (lo + hi) * .5f : view.eye;
        collapse(scene, s, q, at);
        auto& d = scene.draws[s.draw];
        d.minimum = q ? lo : at;
        d.maximum = q ? hi : at;
        s.last = result;
        return result;
    }

    // Advance scene.deform.revision once if any layer changed since the last
    // call and record the touched vertices, so a device can skip the rest.
    bool publish(Scene& scene) {
        verify(scene);
        if (std::ranges::none_of(slots_, [](const Slot& s) { return s.touched > 0; }))
            return false;
        ++scene.deform.revision;
        for (auto& s : slots_)
            if (s.touched) {
                (void)scene.deform.record(s.firstVertex, s.touched * 4);
                s.touched = 0;
            }
        return true;
    }

    // Hide disabled or empty layers, apply brightness and the shadow choice.
    void configure(unsigned drawId, DrawStyle& style) const {
        if (!owns(drawId))
            return;
        const auto& s = slots_[drawId - firstDraw_];
        style.visible = style.visible && s.enabled && s.used > 0;
        style.castsShadow = style.castsShadow && s.layer.castsShadow;
        style.castsShadowMap = style.castsShadowMap && s.layer.castsShadow;
        style.base = glm::vec4(glm::vec3(style.base) * s.brightness, style.base.a);
    }
};

// ---------------------------------------------------------------------------
// Scene policy

enum class FogSample : std::uint8_t {
    center,  // Fog each draw at the centre of its world bounds.
    nearest, // Fog at the point of the bounds nearest the eye. Large nearby surfaces stay clear.
};

// Compose fog and stage visibility with a host ScenePolicy. Per draw, base
// colour is scaled by the transmittance T and emission becomes
// emission * T + fog.color * (1 - T). Stage draws skip this and receive fog
// per sprite in Stage::write. Host policy methods must be const as in
// ScenePolicy. Use Policy<Host&> to borrow a policy or call non-const methods.
template <class Inner = ScenePolicy> class Policy {
    const Scene* scene_;
    Inner inner_;
    const Fog* fog_;
    const Stage* stage_;
    FogSample sample_;
    mutable glm::vec3 eye_{0}; // Set by begin, which ScenePolicy declares const.
    mutable unsigned lastId_ = UINT32_MAX;
    mutable glm::mat4 world_{1}; // Owned, so copies and by-value hosts never dangle.

  public:
    explicit Policy(const Scene& scene, const Fog* fog = nullptr, const Stage* stage = nullptr,
                    FogSample sample = FogSample::center)
        requires std::is_default_constructible_v<Inner>
        : Policy(scene, Inner{}, fog, stage, sample) {}

    Policy(const Scene& scene, Inner inner, const Fog* fog, const Stage* stage,
           FogSample sample = FogSample::center)
        : scene_(&scene), inner_(static_cast<Inner&&>(inner)), fog_(fog), stage_(stage), sample_(sample) {
        if (fog_)
            validate(*fog_);
        detail::require(sample == FogSample::center || sample == FogSample::nearest,
                        "weather.policy sample must be center or nearest");
    }

    void begin(const FrameView& view, const Frustum& frustum) const {
        inner_.begin(view, frustum);
        eye_ = glm::vec3(view.eyeTime);
        lastId_ = UINT32_MAX;
    }

    // Host references pass through and are copied only when per-draw fog needs
    // them. A host returning by value is cached here, and that reference stays
    // valid until the next world call on this policy or its destruction.
    const glm::mat4& world(const Scene& scene, unsigned id) const {
        using Result = decltype(inner_.world(scene, id));
        if constexpr (std::is_lvalue_reference_v<Result> &&
                      std::is_same_v<std::remove_cvref_t<Result>, glm::mat4>) {
            const glm::mat4& w = inner_.world(scene, id);
            lastId_ = UINT32_MAX;
            if (fog_ && fog_->density > 0 && !(stage_ && stage_->owns(id))) {
                world_ = w;
                lastId_ = id;
            }
            return w;
        } else {
            world_ = inner_.world(scene, id);
            lastId_ = id;
            return world_;
        }
    }

    // Present only when the host policy has it, so per-draw motion resets
    // such as a game::World respawn survive wrapping.
    [[nodiscard]] std::uint64_t history(const Scene& scene, unsigned id) const
        requires requires(const Inner& policy) {
            { policy.history(scene, id) } -> std::convertible_to<std::uint64_t>;
        }
    {
        return inner_.history(scene, id);
    }

    void configure(unsigned id, const Material& material, DrawStyle& style) const {
        inner_.configure(id, material, style);
        if (stage_ && stage_->owns(id)) {
            stage_->configure(id, style);
            return;
        }
        if (!fog_ || !(fog_->density > 0) || id >= scene_->draws.size())
            return;
        const auto& d = scene_->draws[id];
        const glm::mat4& w = lastId_ == id ? world_ : scene_->nodes[d.node].world;
        const auto b = worldBounds(d.minimum, d.maximum, w);
        const glm::vec3 point =
            sample_ == FogSample::nearest ? glm::clamp(eye_, b.center - b.half, b.center + b.half) : b.center;
        if (!detail::finite(point))
            return;
        const float t = detail::transmittance(fog_->density, fog_->heightFalloff, fog_->referenceHeight,
                                              fog_->start, fog_->maxOpacity, eye_, point);
        style.base = glm::vec4(glm::vec3(style.base) * t, style.base.a);
        style.emissive = style.emissive * t + fog_->color * (1.f - t);
    }
};

} // namespace raysynapse::render::weather
