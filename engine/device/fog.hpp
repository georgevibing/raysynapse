#pragma once
// Volumetric fog for gpu::Pipeline: the medium a host describes, the froxel grid that lights it
// and the constants both devices upload. Header-only and GPU-free, so the portable tests check
// the same depth distribution and integration the shaders use. See docs/fog.md.
#include "../materials/environment.hpp"
#include "../render/camera.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace engine::gpu {
enum class FogShape : std::uint32_t { box, sphere };

// A local patch of fog added to the global medium, such as mist over a pond or dust in a shaft.
struct FogVolume {
    FogShape shape = FogShape::box;
    glm::vec3 center{0};  // World position in metres.
    glm::vec3 size{1};    // Half extents of a box in metres. A sphere uses x as its radius.
    float extinction = 0; // Added extinction per metre inside, in 1/m.
    float falloff = 0;    // Metres inward from the boundary over which it fades in. Zero is a hard edge.
    bool operator==(const FogVolume&) const = default;
};

inline constexpr unsigned maxFogVolumes = 8;

// A participating medium lit by the sun, the local lights and the ambient light. Extinction is
// absorption plus scattering per metre: light crossing d metres keeps exp(-extinction * d).
// The default medium is empty, which turns the fog off.
struct Fog {
    float extinction = 0;      // 1/m everywhere in the grid.
    glm::vec3 albedo{1};       // Share of extinction that scatters, per channel, 0 to 1.
    float anisotropy = 0;      // Henyey-Greenstein g. Positive scatters forward, toward the light's direction.
    float layerExtinction = 0; // 1/m of a height layer at layerHeight. Thins by e every layerFalloff above it.
    float layerHeight = 0;     // World Y in metres where the layer has layerExtinction. Constant below.
    float layerFalloff = 10;   // Metres per e-fold of the layer above layerHeight.
    float distance = 64;       // Metres of view depth the grid covers. Beyond it the fog holds its last value.
    float ambientScale = 1;    // Scales the ambient the fog scatters: Lighting::ambient plus the environment's
                               // mean. Lower it indoors, where walls hide the sky the environment describes.
    std::array<FogVolume, maxFogVolumes> volumes{};
    unsigned volumeCount = 0; // Volumes in use, from the start of the array.
    bool operator==(const Fog&) const = default;
    [[nodiscard]] bool enabled() const { return extinction > 0 || layerExtinction > 0 || volumeCount > 0; }
};

namespace detail {
// Slices follow d(w) = k((1 + D/k)^w - 1) with k = D / fogPivot: about 0.11 D / slices thick at
// the eye and 3.5 D / slices at the far end, between a linear and an exponential spacing.
inline constexpr double fogPivot = 32;

inline double fogSliceDepth(double w, double range) {
    const double k = range / fogPivot;
    return k * std::expm1(w * std::log1p(fogPivot));
}
inline double fogSliceCoordinate(double depth, double range) {
    const double k = range / fogPivot;
    return std::log1p(std::max(0., depth) / k) / std::log1p(fogPivot);
}

inline void validateFogGrid(unsigned tile, unsigned slices) {
    if (tile == 0)
        return;
    if (tile < 4 || tile > 64)
        throw std::invalid_argument("Quality::fogTile must be 0 (no fog) or 4 to 64 pixels");
    if (slices < 8 || slices > 256)
        throw std::invalid_argument("Quality::fogSlices must be 8 to 256");
}

inline void validateFog(const Fog& fog) {
    const auto finite = [](float v) { return std::isfinite(v); };
    const auto coefficient = [&](float v) { return finite(v) && v >= 0 && v <= 10; };
    if (!coefficient(fog.extinction))
        throw std::invalid_argument("Fog::extinction must be 0 to 10 per metre");
    for (int c = 0; c < 3; ++c)
        if (!(fog.albedo[c] >= 0 && fog.albedo[c] <= 1))
            throw std::invalid_argument("Fog::albedo must be 0 to 1 in each channel");
    if (!(std::abs(fog.anisotropy) <= .95f))
        throw std::invalid_argument("Fog::anisotropy must be -0.95 to 0.95");
    if (!coefficient(fog.layerExtinction))
        throw std::invalid_argument("Fog::layerExtinction must be 0 to 10 per metre");
    if (!finite(fog.layerHeight) || std::abs(fog.layerHeight) > 1e6f)
        throw std::invalid_argument("Fog::layerHeight must be finite metres within 1e6");
    if (!(fog.layerFalloff >= .01f && fog.layerFalloff <= 1e5f))
        throw std::invalid_argument("Fog::layerFalloff must be 0.01 to 100000 metres");
    if (!(fog.distance >= 1 && fog.distance <= 4096))
        throw std::invalid_argument("Fog::distance must be 1 to 4096 metres");
    if (!(fog.ambientScale >= 0 && fog.ambientScale <= 16))
        throw std::invalid_argument("Fog::ambientScale must be 0 to 16");
    if (fog.volumeCount > maxFogVolumes)
        throw std::invalid_argument("Fog::volumeCount must be at most 8");
    for (unsigned i = 0; i < fog.volumeCount; ++i) {
        const auto& v = fog.volumes[i];
        const auto name = "Fog::volumes[" + std::to_string(i) + "]";
        if (v.shape != FogShape::box && v.shape != FogShape::sphere)
            throw std::invalid_argument(name + ".shape must be box or sphere");
        if (!finite(v.center.x) || !finite(v.center.y) || !finite(v.center.z) || glm::length(v.center) > 1e6f)
            throw std::invalid_argument(name + ".center must be finite metres within 1e6");
        const int axes = v.shape == FogShape::sphere ? 1 : 3;
        for (int a = 0; a < axes; ++a)
            if (!(v.size[a] > 0 && v.size[a] <= 1e5f))
                throw std::invalid_argument(name + ".size must be above 0 and at most 100000 metres");
        if (!coefficient(v.extinction))
            throw std::invalid_argument(name + ".extinction must be 0 to 10 per metre");
        if (!(v.falloff >= 0 && v.falloff <= 1e5f))
            throw std::invalid_argument(name + ".falloff must be 0 to 100000 metres");
    }
}

// Extinction per metre at a world point. Mirrors fogExtinction in fog.slang.
inline double fogExtinction(const Fog& fog, glm::dvec3 p) {
    double sum = fog.extinction;
    if (fog.layerExtinction > 0)
        sum += fog.layerExtinction * std::exp(-std::max(0., p.y - double(fog.layerHeight)) / fog.layerFalloff);
    for (unsigned i = 0; i < fog.volumeCount; ++i) {
        const auto& v = fog.volumes[i];
        const auto d = glm::abs(p - glm::dvec3(v.center));
        const double inside = v.shape == FogShape::sphere
                                  ? double(v.size.x) - glm::length(p - glm::dvec3(v.center))
                                  : std::min({double(v.size.x) - d.x, double(v.size.y) - d.y, double(v.size.z) - d.z});
        if (inside <= 0)
            continue;
        sum += v.extinction * (v.falloff > 0 ? std::min(1., inside / v.falloff) : 1.);
    }
    return sum;
}

// What the weather puts into the air, per metre. Constants of weather-air.slang, filled in by weather.hpp. All zero is
// dry and clear.
struct alignas(16) WeatherAirFrame {
    glm::vec4 layer{0}; // Extinction of the fog, y of its top, 1 / the metres over which it thins, extinction of haze.
    glm::vec4 fall{0};  // Extinction of rain and of snow, then the metres from the eye between which it takes over from the streaks.
    glm::vec4 dust{0};  // Share that dust scatters, extinction.
    glm::vec4 more{0};  // y of the ground of haze and dust, 1 / their height, y from which it rains or snows, metres along the view before which the froxels hold all of this.
    bool operator==(const WeatherAirFrame&) const = default;
};
static_assert(sizeof(WeatherAirFrame) == 64);

// Constants of the fog passes for one view and frame. 576 bytes, as fog.slang lays them out.
struct alignas(16) FogFrame {
    glm::vec4 grid;       // Froxels across, down and deep, then the tile in pixels.
    glm::vec4 depth;      // Pivot k, 1 / log(1 + D/k), D in metres, 1 for an orthographic view.
    glm::vec4 screen;     // View width and height in pixels, their inverses.
    glm::vec4 medium;     // Extinction, layer extinction, layer height, 1 / layer falloff.
    glm::vec4 albedo;     // Albedo, anisotropy.
    glm::vec4 eye;        // Camera position, unused.
    glm::vec4 forward;    // Unit forward, unused.
    glm::vec4 right;      // Right times the half extent: at unit depth, or in metres when orthographic.
    glm::vec4 up;         // Up times the half extent.
    glm::vec4 previousEye, previousForward, previousRight, previousUp; // w of previousEye: 1 if valid.
    glm::vec4 temporal;   // Jitter in froxels xyz, weight of the history.
    glm::vec4 ambient;    // Lighting::ambient plus the environment mean, in radiance, then the ratio of this gain to the history's.
    glm::vec4 shapes;     // Volume count, bit mask of spheres, frame index, AirTable::bits.
    std::array<glm::vec4, 2 * maxFogVolumes> volumes; // Centre and extinction, size and falloff.
    WeatherAirFrame weather; // Read where its last value is above zero.
};
static_assert(sizeof(FogFrame) == 576);

// Froxel counts for a view of width x height pixels.
inline glm::uvec3 fogGrid(unsigned width, unsigned height, unsigned tile, unsigned slices) {
    return {width / tile + (width % tile != 0), height / tile + (height % tile != 0), slices};
}

// One 16-step Halton (2, 3, 5) sequence. Each froxel adds its own fixed rotation in the shader.
inline glm::vec3 fogJitter(std::uint64_t frame) {
    const auto halton = [](std::uint64_t i, unsigned base) {
        double f = 1, r = 0;
        for (; i > 0; i /= base) {
            f /= base;
            r += f * double(i % base);
        }
        return float(r);
    };
    const auto i = frame % 16 + 1;
    return {halton(i, 2), halton(i, 3), halton(i, 5)};
}

struct FogBasis {
    glm::vec3 eye, forward, right, up;
    bool orthographic;
};
inline FogBasis fogBasis(const render::Perspective& camera) {
    const auto pose = camera.view();
    const auto extent = camera.halfExtent();
    return {camera.eye,
            {-pose[0][2], -pose[1][2], -pose[2][2]},
            glm::vec3(pose[0][0], pose[1][0], pose[2][0]) * extent.x,
            glm::vec3(pose[0][1], pose[1][1], pose[2][1]) * extent.y,
            camera.orthographic()};
}

// History weight of a reprojected froxel. The rest comes from this frame's jittered sample.
inline constexpr float fogHistory = .9f;

inline FogFrame fogFrame(const Fog& fog, glm::uvec3 grid, unsigned tile, glm::uvec2 screen,
                         const render::Perspective& camera, const FogBasis* previous, glm::vec3 ambient,
                         float exposureRatio, std::uint64_t frame, std::uint32_t air = 0) {
    FogFrame f{};
    const double range = fog.distance, k = range / fogPivot;
    const auto basis = fogBasis(camera);
    f.grid = {float(grid.x), float(grid.y), float(grid.z), float(tile)};
    f.depth = {float(k), float(1 / std::log1p(fogPivot)), float(range), basis.orthographic ? 1.f : 0.f};
    f.screen = {float(screen.x), float(screen.y), 1.f / float(screen.x), 1.f / float(screen.y)};
    f.medium = {fog.extinction, fog.layerExtinction, fog.layerHeight, 1 / fog.layerFalloff};
    f.albedo = {fog.albedo, fog.anisotropy};
    f.eye = {basis.eye, 0};
    f.forward = {basis.forward, 0};
    f.right = {basis.right, 0};
    f.up = {basis.up, 0};
    if (previous && previous->orthographic == basis.orthographic) {
        f.previousEye = {previous->eye, 1};
        f.previousForward = {previous->forward, 0};
        f.previousRight = {previous->right, 0};
        f.previousUp = {previous->up, 0};
    }
    f.temporal = {fogJitter(frame), f.previousEye.w > 0 ? fogHistory : 0.f};
    f.ambient = {ambient * fog.ambientScale, exposureRatio};
    unsigned spheres = 0;
    for (unsigned i = 0; i < fog.volumeCount; ++i) {
        const auto& v = fog.volumes[i];
        spheres |= v.shape == FogShape::sphere ? 1u << i : 0u;
        f.volumes[2 * i] = {v.center, v.extinction};
        f.volumes[2 * i + 1] = {v.size, v.falloff};
    }
    f.shapes = {float(fog.volumeCount), float(spheres), float(frame % 65536), float(air)};
    return f;
}

// Froxels reproject by world position. Moving the shadow centre keeps history.
// Shared reconstruction also propagates colour resets through Packet::effectCut.
enum FogCut : unsigned {
    fogKept = 0,
    fogHost = 1,     // Packet::effectCut, including a view restart or change of exposure mode.
    fogSize = 2,     // The view's size in pixels changed.
    fogJump = 4,     // The eye moved more than fogJumpShare of Fog::distance, or turned more than 45 degrees.
    fogSettings = 8, // Any Fog field changed.
    fogExposure = 16 // The pre-exposure gain changed by more than fogExposureStep in one frame.
};
inline constexpr float fogJumpShare = 1.f / 16, fogTurnCosine = .7071f, fogExposureStep = 2;

// What the fog remembers of the last frame it drew for a view.
struct FogMemory {
    bool valid = false;
    glm::uvec2 size{0};
    FogBasis basis{};
    Fog fog{};
    float gain = 0;
};
inline unsigned fogCut(const FogMemory& last, bool host, glm::uvec2 size, const FogBasis& basis, const Fog& fog,
                       float gain) {
    if (!last.valid)
        return fogHost;
    unsigned cut = host ? fogHost : fogKept;
    if (last.size != size)
        cut |= fogSize;
    if (glm::length(basis.eye - last.basis.eye) > fogJumpShare * fog.distance ||
        glm::dot(basis.forward, last.basis.forward) < fogTurnCosine || basis.orthographic != last.basis.orthographic)
        cut |= fogJump;
    if (!(fog == last.fog))
        cut |= fogSettings;
    if (!(gain > 0 && last.gain > 0 && gain <= fogExposureStep * last.gain && last.gain <= fogExposureStep * gain))
        cut |= fogExposure;
    return cut;
}

// Words the scene shaders read first in the integrated volume, as fog.slang lays them out.
inline constexpr unsigned fogHeaderWords = 16;

// What Quality::openSky puts behind the froxels of that volume, AIR_ in fog.slang. Every program of the camera reads
// the volume already, so a new part needs no binding. A part that is missing costs one test of a bit.
enum class AirPart : unsigned {
    clear,   // The air between the camera and a surface, for one view.
    clouds,  // What clouds leave of the sun around the camera.
    shelter, // Heights of what keeps rain and snow away from the ground around the camera.
    ground,  // How wet the ground is, its puddles and its snow.
    weather  // Rain, snow, dust and a layer of fog in the air beyond the froxels.
};
inline constexpr std::size_t airParts = 8; // Room in the header.
// Where the parts lie in the volume of a view, in elements of 8 bytes.
struct AirTable {
    std::array<std::uint32_t, airParts> at{}; // 0 for a part that is missing.
    std::uint32_t bits = 0;                   // Of the first word of the header, without that of the froxels.
    std::uint64_t bytes = 0;                  // Of the whole volume with its header.
    bool operator==(const AirTable&) const = default;
};
// `froxels` and `parts` in bytes, 0 for none.
inline AirTable airTable(std::uint64_t froxels, const std::array<std::uint64_t, airParts>& parts) {
    AirTable t;
    std::uint64_t at = fogHeaderWords / 2 + (froxels + 7) / 8;
    for (std::size_t i = 0; i < airParts; ++i) {
        if (!parts[i])
            continue;
        t.at[i] = std::uint32_t(at);
        t.bits |= 2u << i;
        at += (parts[i] + 7) / 8;
    }
    t.bytes = 8 * at;
    return t;
}
// What the volume starts with before any pass writes froxels.
inline std::array<std::uint32_t, fogHeaderWords> airHeader(const AirTable& table) {
    std::array<std::uint32_t, fogHeaderWords> words{table.bits};
    std::ranges::copy(table.at, words.begin() + fogHeaderWords - airParts);
    return words;
}

// The mean radiance of an environment over the whole sphere, from its irradiance tile. The mean
// of irradiance / pi over all normals equals the mean radiance, so the fog scatters the sky as
// a uniform ambient. Weighted by each octahedral texel's solid angle. Computed once at setup.
inline glm::vec3 environmentMean(const materials::Environment& e) {
    const auto s = materials::ibl::tileSize(e.width, e.height);
    if (e.rgba16f.size() < std::size_t(e.width) * e.height * 4)
        throw std::invalid_argument("Quality::environment has fewer texels than its size");
    const auto direction = [](glm::vec2 uv) {
        const glm::vec2 p = uv * 2.f - 1.f;
        glm::vec3 n(p, 1 - std::abs(p.x) - std::abs(p.y));
        if (n.z < 0)
            n = glm::vec3((1.f - glm::abs(glm::vec2(n.y, n.x))) * glm::vec2(n.x >= 0 ? 1.f : -1.f, n.y >= 0 ? 1.f : -1.f), n.z);
        return glm::normalize(n);
    };
    const unsigned inner = s - 2; // One texel of margin on each side.
    const float step = 1.f / float(inner);
    glm::dvec3 sum(0);
    double weights = 0;
    for (unsigned y = 0; y < inner; ++y)
        for (unsigned x = 0; x < inner; ++x) {
            const glm::vec2 uv((float(x) + .5f) * step, (float(y) + .5f) * step);
            const glm::vec3 du = direction(uv + glm::vec2(step * .5f, 0)) - direction(uv - glm::vec2(step * .5f, 0));
            const glm::vec3 dv = direction(uv + glm::vec2(0, step * .5f)) - direction(uv - glm::vec2(0, step * .5f));
            const double w = glm::length(glm::cross(du, dv));
            const auto at = materials::ibl::channel(s, 10, x + 1, y + 1);
            sum += w * glm::dvec3(glm::unpackHalf1x16(e.rgba16f[at]), glm::unpackHalf1x16(e.rgba16f[at + 1]),
                                  glm::unpackHalf1x16(e.rgba16f[at + 2]));
            weights += w;
        }
    return weights > 0 ? glm::vec3(sum / weights) : glm::vec3(0);
}
// Irradiance over pi from the environment as a mean and one slope for each axis.
inline std::array<glm::vec3, 4> environmentLobes(const materials::Environment& e) {
    const auto s = materials::ibl::tileSize(e.width, e.height);
    if (e.rgba16f.size() < std::size_t(e.width) * e.height * 4)
        throw std::invalid_argument("Quality::environment has fewer texels than its size");
    std::array<glm::vec3, 4> sum{};
    float weights = 0;
    for (unsigned y = 1; y + 1 < s; ++y)
        for (unsigned x = 1; x + 1 < s; ++x) {
            const glm::vec2 p = (glm::vec2(x, y) - .5f) * 2.f / float(s - 2) - 1.f;
            glm::vec3 d(p.x, 1 - std::abs(p.x) - std::abs(p.y), p.y);
            if (d.y < 0)
                d = {(1 - std::abs(p.y)) * (p.x < 0 ? -1.f : 1.f), d.y, (1 - std::abs(p.x)) * (p.y < 0 ? -1.f : 1.f)};
            const float w = 1 / std::pow(glm::dot(d, d), 1.5f); // The octahedron's solid angle.
            d = glm::normalize(d);
            const auto at = materials::ibl::channel(s, 10, x, y);
            const auto light = w * glm::vec3(glm::unpackHalf1x16(e.rgba16f[at]), glm::unpackHalf1x16(e.rgba16f[at + 1]),
                                             glm::unpackHalf1x16(e.rgba16f[at + 2]));
            sum[0] += light;
            for (int k = 0; k < 3; ++k)
                sum[k + 1] += 3 * d[k] * light;
            weights += w;
        }
    for (auto& v : sum)
        v /= weights;
    return sum;
}
// Bytes of one view's volume: an RGBA16F value per froxel.
inline std::uint64_t fogVolumeBytes(glm::uvec3 grid) {
    return std::uint64_t(grid.x) * grid.y * grid.z * 8;
}
// The last binding also carries the scene header. Test by division before multiplying by
// the number of columns so even an invalid extent cannot wrap the requested byte count.
inline void validateFogStorage(glm::uvec3 grid, std::uint64_t limit) {
    constexpr std::uint64_t header = fogHeaderWords * sizeof(std::uint32_t);
    if (!grid.z || limit < header || std::uint64_t(grid.x) * grid.y > (limit - header) / (8ull * grid.z))
        throw std::invalid_argument("Quality::fogTile and Quality::fogSlices exceed the WebGPU storage buffer "
                                    "limit of " + std::to_string(limit) +
                                    " bytes for this view. Increase fogTile or reduce fogSlices.");
}
} // namespace detail
} // namespace engine::gpu
