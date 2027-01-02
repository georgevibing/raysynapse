#pragma once
// Screen-space reflections for gpu::Pipeline: the controls a host sets, the constants every backend
// upload, the per-view source track and a CPU copy of the ray march in shaders/reflections.slang.
// Header-only and GPU-free, so the portable tests check the same march the shaders run against a
// synthetic depth image. See docs/reflections.md.
#include "../render/camera.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <stdexcept>

namespace raysynapse::gpu {

// Steps along each ray and binary refinements of its first crossing. See docs/reflections.md#tiers.
enum class ReflectionQuality : std::uint32_t { low, medium, high };

// Screen-space reflections of the previous frame. Effects::reflections is their strength, 0 to 1;
// these fields shape them. They take effect only on a pipeline built with Quality::screenReflections.
struct ScreenReflections {
    float maxRoughness = .5f; // Surfaces rougher than this keep the environment alone. 0.05 to 1.
    float maxDistance = 20;   // Metres a ray travels before it fades out. 0.1 to 1000.
    // Metres behind a visible surface that still count as a hit, at most. An object that looks narrow in the image
    // counts as deep as it is wide. Lower it where wide things are thin, such as signs and screens. 0.01 to 100.
    float maxThickness = 3;
    float edgeFade = .1f;     // Share of the image width near each edge over which hits fade. 0.01 to 0.5.
    ReflectionQuality quality = ReflectionQuality::medium;
    bool operator==(const ScreenReflections&) const = default;
};

// A rectangle in metres. tangent and cross(normal, tangent) are its two unit axes.
// Only the front side reflects. maxRoughness also respects ScreenReflections.
struct ReflectionPlane {
    glm::vec3 center{0}, normal{0, 1, 0}, tangent{1, 0, 0};
    glm::vec2 halfExtent{1};
    float maxRoughness = .5f;
};

// One request. The state belongs to the last successfully submitted window or target.
enum class ReflectionTechnique : std::uint32_t { automatic, screen, off, planar };
[[nodiscard]] constexpr const char* reflectionName(ReflectionTechnique technique) noexcept {
    switch (technique) {
    case ReflectionTechnique::automatic: return "automatic";
    case ReflectionTechnique::screen: return "screen";
    case ReflectionTechnique::planar: return "planar";
    case ReflectionTechnique::off: return "off";
    }
    return "unknown";
}
struct ReflectionState {
    ReflectionTechnique technique = ReflectionTechnique::off;
    bool probe = false;
    unsigned target = UINT32_MAX;
    unsigned plane = UINT32_MAX; // Index in Quality::reflectionPlanes, or none.
    bool roughFallback = false;  // Wide footprints fade to the local probe or sky.
    bool glassFallback = false;  // Reconstructed panes use local or distant light for their own reflection.
    bool movingMirror = false;   // Co-visible moving solids use the camera's sample density and motion.
    // Visible draws that can receive a reflection. The reflection pass draws them again. See
    // render::DrawStyle::reflects.
    std::uint32_t draws = 0;
    std::uint64_t triangles = 0; // Of these draws.
    // GPU memory that the mirrored camera of this view needs and did not get, in bytes. The screen trace draws instead.
    // Zero with its images in place, and for a view that asks for none.
    std::uint64_t missingMirrorBytes = 0;
};

namespace detail {

inline void validatePlane(const ReflectionPlane& p) {
    const auto unit = [](glm::vec3 v) { return std::abs(glm::dot(v, v) - 1.f) <= 1e-4f; };
    const auto diagonal = glm::length(glm::abs(p.center) + glm::vec3(p.halfExtent, 0));
    if (!std::isfinite(diagonal) || !unit(p.normal) || !unit(p.tangent) ||
        std::abs(glm::dot(p.normal, p.tangent)) > 1e-4f || !(p.halfExtent.x > 0 && p.halfExtent.y > 0) ||
        !(p.maxRoughness >= .05f && p.maxRoughness <= 1))
        throw std::invalid_argument("Quality::reflectionPlanes needs finite rectangles, positive halfExtent, "
                                    "orthogonal unit normal and tangent and maxRoughness 0.05 to 1");
}

inline glm::uvec2 mirrorExtent(unsigned w, unsigned h, ReflectionQuality tier = ReflectionQuality::high) {
    const auto extent = [tier](unsigned n) { return tier == ReflectionQuality::high ? n - n / 4 : n - n / 2; };
    return {extent(w), extent(h)};
}

inline glm::vec4 mirrorEquation(const ReflectionPlane& p) {
    return {p.normal, -glm::dot(p.normal, p.center)};
}

// Reflect points and vectors in world space. A vector's zero w omits the plane offset.
inline glm::mat4 mirrorTransform(const ReflectionPlane& p) {
    return glm::mat4(1) - 2.f * glm::outerProduct(glm::vec4(p.normal, 0), mirrorEquation(p));
}

struct Mirror {
    unsigned index = UINT32_MAX;
    glm::uvec2 size{};
    ReflectionPlane plane;
    glm::mat4 transform{1};
    bool moving = false;
    [[nodiscard]] glm::vec4 equation() const { return mirrorEquation(plane); }
};

// Keep one mirror sample per camera pixel without increasing the reservation.
// Scaled cameras fit directly. For a larger camera, crop only empty margins.
inline glm::mat4 mirrorCrop(glm::uvec2 scene, glm::uvec2 size) {
    const glm::uvec2 gap = scene - size;
    glm::mat4 crop(1);
    crop[0][0] = float(scene.x) / float(size.x);
    crop[1][1] = float(scene.y) / float(size.y);
    crop[3][0] = float(gap.x & 1u) / float(size.x);
    crop[3][1] = -float(gap.y & 1u) / float(size.y);
    return crop;
}

// Require the entire padded box, including its nearest and farthest corners.
inline bool enclosed(const glm::mat4& vp, glm::vec3 center, glm::vec3 half) {
    const auto m = glm::transpose(vp);
    const auto inside = [&](glm::vec4 plane) {
        return glm::dot(plane, glm::vec4(center, 1)) > glm::dot(glm::abs(glm::vec3(plane)), half);
    };
    return inside(m[3] + m[0]) && inside(m[3] - m[0]) && inside(m[3] + m[1]) &&
           inside(m[3] - m[1]) && inside(m[2]) && inside(m[3] - m[2]);
}

struct ReflectionTier {
    unsigned steps, refinements;
};
inline ReflectionTier reflectionTier(ReflectionQuality quality) {
    switch (quality) {
    case ReflectionQuality::low:
        return {16, 4};
    case ReflectionQuality::medium:
        return {32, 5};
    case ReflectionQuality::high:
        return {64, 6};
    }
    throw std::invalid_argument("ScreenReflections::quality must be low, medium or high");
}

inline void validateReflections(float strength, const ScreenReflections& r) {
    const auto within = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
    if (!within(strength, 0, 1))
        throw std::invalid_argument("Effects::reflections must be 0 to 1");
    if (!within(r.maxRoughness, .05f, 1))
        throw std::invalid_argument("ScreenReflections::maxRoughness must be 0.05 to 1");
    if (!within(r.maxDistance, .1f, 1000))
        throw std::invalid_argument("ScreenReflections::maxDistance must be 0.1 to 1000 metres");
    if (!within(r.maxThickness, .01f, 100))
        throw std::invalid_argument("ScreenReflections::maxThickness must be 0.01 to 100 metres");
    if (!within(r.edgeFade, .01f, .5f))
        throw std::invalid_argument("ScreenReflections::edgeFade must be 0.01 to 0.5");
    reflectionTier(r.quality);
}

// Levels of the half-size pyramid below the full-size previous frame. Level k covers 2^(k+1) pixels.
inline constexpr unsigned reflectionLevels = 6;

[[nodiscard]] constexpr unsigned reflectionMipCount(unsigned width, unsigned height) noexcept {
    return std::min<unsigned>(reflectionLevels, std::bit_width((std::max(width, height) + 1) / 2));
}

// One packed tile origin per 8x8 group, the active count and depth requests.
[[nodiscard]] constexpr std::uint64_t reflectionTiles(unsigned width, unsigned height) noexcept {
    return 4 * (2 + std::uint64_t((width + 7) / 8) * ((height + 7) / 8));
}

// Logical storage for one reserved view, even on a frame with zero strength.
// One RGBA16F result and two mip chains for colour and depth bounds.
// Only the first reduction rounds up. Texture mip extents then truncate.
[[nodiscard]] constexpr std::uint64_t reflectionBytes(unsigned width, unsigned height) noexcept {
    const unsigned levels = reflectionMipCount(width, height);
    auto bytes = std::uint64_t(width) * height * 8;
    unsigned w = (width + 1) / 2, h = (height + 1) / 2;
    for (unsigned i = 0; i < levels; ++i) {
        bytes += std::uint64_t(w) * h * 2 * 8;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    return bytes + reflectionTiles(width, height) + 12;
}

inline std::uint64_t mirrorBytes(unsigned w, unsigned h, unsigned samples, bool temporal = false) {
    const auto size = mirrorExtent(w, h);
    const auto pixels = std::uint64_t(size.x) * size.y;
    // Resolve to a pair of single-sample histories before filtering either sample count.
    const auto mips = samples == 1 || temporal ? reflectionBytes(size.x, size.y) - pixels * 8 -
                                                  reflectionTiles(size.x, size.y) - 12 : 0;
    return pixels * (samples * 20 + (temporal ? 16 : 0)) + mips;
}
// Mirrored camera of one view where the driver does not report free memory. See GpuMemory for the other devices.
inline constexpr std::uint64_t mirrorBudget = 128ull << 20;

// The previous frame of one view: where its camera was and how it stored colour. The history it
// describes is rewritten by every resolve. Reject a host cut, a new size, a measurement frame
// or a profile switch. Shared reconstruction also rejects a reset of colour history.
struct ReflectionSource {
    glm::mat4 viewProjection{1}; // Unjittered: the resolved history is defined at pixel centres.
    glm::vec3 eye{0}, forward{0, 0, -1};
    float gain = 1; // Pre-exposure the history was stored at.
    glm::uvec2 size{0};
    bool valid = false;
    unsigned plane = UINT32_MAX;
    glm::uvec2 extent{};
    bool moving = false;

    // Before drawing a frame: whether this frame may read the previous one.
    [[nodiscard]] bool usable(bool cut, glm::uvec2 now) const { return valid && !cut && size == now; }
    // After recording a frame. A measurement frame stores lux, not colour.
    void store(const render::Perspective& camera, float preExposure, glm::uvec2 now, bool measuring, const Mirror& m = {}) {
        plane = m.index;
        extent = m.size;
        moving = m.moving;
        viewProjection = camera.projection() * camera.view();
        eye = camera.eye;
        forward = camera.forward;
        gain = preExposure;
        size = now;
        valid = !measuring && preExposure > 0 && std::isfinite(preExposure);
    }
};

// Per output slot. The march rotates its samples using the number of
// accepted traces since the last cut, independently of camera jitter.
struct ReflectionHistory {
    ReflectionSource source;
    std::uint32_t frame = 0;
};

// Constants of shaders/reflections.slang. 256 bytes, std140 compatible.
struct ReflectionConstants {
    glm::mat4 source{1};   // World to the previous unjittered clip space.
    glm::vec4 eye{0};      // xyz previous eye in metres, w 1 / previous pre-exposure.
    glm::vec4 forward{0};  // xyz previous forward, w frame index for the step dither.
    glm::vec4 limits{0};   // x strength (0 = no source), y max distance m, z largest thickness m, w max roughness.
    glm::vec4 march{0};    // x steps, y refinements, negative while water lies on surfaces, z edge fade,
                           // w pyramid levels.
    glm::vec4 currentEye{0};     // w 1 for an orthographic camera.
    glm::vec4 currentForward{0};
    glm::uvec4 viewport{0}; // xy active scene dimensions, zw output dimensions.
    glm::vec4 plane{}, center{}, tangent{}, bitangent{}, mirror{};
};
static_assert(sizeof(ReflectionConstants) == 256);

inline ReflectionConstants reflectionConstants(const ReflectionSource& source, bool usable, float strength,
                                               const ScreenReflections& r, std::uint32_t frame, glm::uvec4 viewport) {
    ReflectionConstants c;
    const auto tier = reflectionTier(r.quality);
    c.source = source.viewProjection;
    c.eye = {source.eye, source.gain > 0 ? 1 / source.gain : 0};
    c.forward = {source.forward, float(frame % 64)};
    c.limits = {usable ? strength : 0.f, r.maxDistance, r.maxThickness, r.maxRoughness};
    c.march = {float(tier.steps), float(tier.refinements), r.edgeFade, float(reflectionLevels)};
    c.viewport = viewport;
    return c;
}

// On wet ground reflections cover large areas, so they take fewer rays. See reflectTrace.
inline void reflectWet(ReflectionConstants& c) { c.march.y = -c.march.y; }

// Mirrors reflectionMarch in shaders/reflections.slang. depth(x, y) returns the previous frame's
// axial depth in metres at a pixel inside the image, zero for sky. Returns the hit in pixels and
// the share of maxDistance travelled, or a negative distance for a miss.
struct ReflectionHit {
    glm::vec2 pixel{0};
    float travelled = -1; // 0 to 1 of the clipped segment's world length over maxDistance.
    float lengthPixels = 0;
    float confidence = 0; // 1 at the surface, falling to 0 at the thickness behind it.
    [[nodiscard]] bool hit() const { return travelled >= 0; }
};

// Largest distance in metres that a ray at grazing angles has to pass a surface by before it counts as a hit.
// REFLECT_MARGIN in shaders/reflections.slang.
inline constexpr float reflectionMargin = .15f;

// Estimated thickness of the object at pixel p and depth d, for a ray that passes behind it. The depth buffer has only
// its front face. An underestimate lets background light leak below the object, and an overestimate widens its
// occlusion. The search walks left, right, up and down to the edges of the object while the depth is continuous, and
// takes the smaller extent as the thickness. An object that measures .7 metres both ways gets `most`.
// Mirrors reflectDeep in shaders/reflections.slang.
inline float reflectionDepth(glm::vec2 p, float d, glm::uvec2 size, const ReflectionConstants& c, float most,
                             const std::function<float(int, int)>& depth) {
    const glm::vec3 row(c.source[0][1], c.source[1][1], c.source[2][1]);
    // Width in metres of a cell of 2 x 2 pixels.
    const float pitch = 4 * (c.source[3][3] == 1 ? 1.f : d) / std::max(1e-4f, float(size.y) * glm::length(row));
    const glm::ivec2 cell(p * .5f), end((size + 1u) / 2u);
    float narrow = .7f;
    for (int axis = 0; axis < 2; ++axis) {
        float cells = 1;
        for (int side = -1; side <= 1; side += 2) {
            float last = d, reach = 0;
            for (int step = 1; step <= 64; step *= 2) {
                const glm::ivec2 at = cell + (axis == 0 ? glm::ivec2(side * step, 0) : glm::ivec2(0, side * step));
                if (at.x < 0 || at.y < 0 || at.x >= end.x || at.y >= end.y)
                    break;
                float nearest = 1e9f, farthest = 0;
                for (int k = 0; k < 4; ++k)
                    if (const float v = depth(std::min(at.x * 2 + k % 2, int(size.x) - 1), std::min(at.y * 2 + k / 2, int(size.y) - 1)); v > 0)
                        nearest = std::min(nearest, v), farthest = std::max(farthest, v);
                const float slack = .1f + 2 * float(step) * pitch; // Allows for the depth slope of an oblique face.
                if (farthest == 0 || nearest > last + slack || farthest < last - slack)
                    break;
                last = std::clamp(last, nearest, farthest);
                reach = 1.5f * float(step) - .5f; // The edge lies between this distance and twice as far.
            }
            cells += reach;
        }
        narrow = std::min(narrow, cells * pitch);
    }
    const float t = std::clamp((narrow - .2f) / .5f, 0.f, 1.f);
    return std::min(most, narrow + (most - narrow) * t * t * (3 - 2 * t));
}

inline ReflectionHit reflectionMarch(glm::vec3 origin, glm::vec3 direction, const ReflectionConstants& c,
                                     glm::uvec2 size, float dither,
                                     const std::function<float(int, int)>& depth) {
    ReflectionHit none;
    const float wMin = 1e-3f;
    const auto clip = [&](glm::vec3 p) { return c.source * glm::vec4(p, 1); };
    const auto axial = [&](glm::vec3 p) { return glm::dot(p - glm::vec3(c.eye), glm::vec3(c.forward)); };
    float length = c.limits.y;
    glm::vec4 c0 = clip(origin), c1 = clip(origin + direction * length);
    if (!(c0.w > wMin))
        return none;
    if (c1.w < wMin) {
        // Stop at the previous eye plane: beyond it the projection folds over.
        length *= (c0.w - wMin) / (c0.w - c1.w);
        c1 = clip(origin + direction * length);
    }
    const glm::vec2 extent(size);
    const auto screen = [&](glm::vec4 q) { return (glm::vec2(q) / q.w * glm::vec2(.5f, -.5f) + .5f) * extent; };
    const glm::vec2 p0 = screen(c0), p1full = screen(c1);
    // Homogeneous interpolation: 1/w and depth/w are linear across the image, in both projections.
    const float k0 = 1 / c0.w, k1 = 1 / c1.w;
    const float z0 = axial(origin) * k0, z1 = axial(origin + direction * length) * k1;
    const glm::vec2 delta = p1full - p0;
    // Clip the image segment to the image rectangle.
    float sEnd = 1;
    for (int a = 0; a < 2; ++a) {
        if (delta[a] > 0 && p1full[a] > extent[a])
            sEnd = std::min(sEnd, (extent[a] - p0[a]) / delta[a]);
        if (delta[a] < 0 && p1full[a] < 0)
            sEnd = std::min(sEnd, -p0[a] / delta[a]);
    }
    const float pixels = std::max(std::abs(delta.x), std::abs(delta.y)) * sEnd;
    if (!(pixels >= 1) || !(sEnd > 0))
        return none;
    const auto steps = std::min(unsigned(c.march.x), unsigned(std::ceil(pixels))), // At most one step per pixel.
               refinements = unsigned(std::abs(c.march.y));
    // Start a pixel and a half out so the ray leaves the texel it starts in.
    const float s0 = std::min(sEnd, 1.5f / pixels * sEnd);
    const float stride = (sEnd - s0) / float(steps);
    const auto rayDepth = [&](float s) {
        const float k = k0 + (k1 - k0) * s;
        return (z0 + (z1 - z0) * s) / k;
    };
    const auto at = [&](float s) { return p0 + delta * s; };
    const auto scene = [&](float s) {
        const glm::vec2 p = at(s);
        const int x = std::clamp(int(std::floor(p.x)), 0, int(size.x) - 1);
        const int y = std::clamp(int(std::floor(p.y)), 0, int(size.y) - 1);
        return depth(x, y);
    };
    // The stored depth is the jittered sample of a whole texel: it can sit up to about a pixel's
    // worth of depth in front of the surface the ray passes. Near grazing that is about what the
    // ray's own depth changes over a pixel and a half, so the ray must pass the surface by that
    // much, up to a limit that a steep ray still meets.
    const float perPixel = (sEnd - s0) / pixels;
    const float thickness = c.limits.z, most = std::min(.5f * thickness, reflectionMargin);
    const auto margin = [&](float s) {
        return std::min(most, std::abs(rayDepth(std::min(sEnd, s + 1.5f * perPixel)) - rayDepth(s)));
    };
    // A crossing (McGuire and Mara 2014): over the step the ray reaches the surface and is not
    // yet thickness behind it.
    const auto crossing = [&](float sa, float sb) {
        const float d = scene(sb), ra = rayDepth(sa), rb = rayDepth(sb);
        const float bias = d * (1.f / 512);
        return d > 0 && std::min(ra, rb) <= d + thickness + bias && std::max(ra, rb) >= d - bias + margin(sb);
    };
    float previous = s0;
    for (unsigned i = 0; i < steps; ++i) {
        const float s = s0 + stride * (float(i) + dither);
        if (crossing(previous, s)) {
            float lo = previous, hi = s;
            for (unsigned r = 0; r < refinements; ++r) {
                const float mid = .5f * (lo + hi);
                const float d = scene(mid);
                if (d > 0 && rayDepth(mid) >= d - d * (1.f / 512))
                    hi = mid;
                else
                    lo = mid;
            }
            // Exact at the refined sample: outside [surface, surface + bound] the ray passed
            // behind something, so the march goes on. Confidence falls across the window
            // (FidelityFX SSSR), from the grazing margin on: within it the sample is as close as
            // the stored depth can tell.
            const float d = scene(hi), behind = rayDepth(hi) - d, bias = d * (1.f / 512);
            const float from = margin(hi);
            const float bound = d > 0 && behind > from ? reflectionDepth(at(hi), d, size, c, thickness, depth) : thickness;
            if (!(d > 0) || behind < -bias || behind > bound + bias) {
                previous = s;
                continue;
            }
            ReflectionHit result;
            const float t = std::clamp((behind - from) / std::max(1e-6f, bound - from), 0.f, 1.f);
            result.confidence = 1 - t * t * (3 - 2 * t);
            result.pixel = at(hi);
            const float k = k0 + (k1 - k0) * hi;
            // World distance along the clipped segment from the image parameter.
            result.travelled = hi * k1 / k * length / c.limits.y;
            result.lengthPixels = std::max(std::abs(delta.x), std::abs(delta.y)) * hi;
            return result;
        }
        previous = s;
    }
    return none;
}

// Confidence of a hit, 0 to 1, without strength: the image-edge band, the last fifth of the
// distance and the top quarter of the roughness range all fade to the environment.
inline float reflectionFade(glm::vec2 pixel, glm::uvec2 size, float travelled, float roughness,
                            const ReflectionConstants& c) {
    const auto smooth = [](float e0, float e1, float x) {
        const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
        return t * t * (3 - 2 * t);
    };
    const glm::vec2 uv = pixel / glm::vec2(size);
    const float edge = std::min(std::min(uv.x, 1 - uv.x), std::min(uv.y, 1 - uv.y));
    const float band = c.march.z;
    return smooth(0, band, edge) * (1 - smooth(.8f, 1, travelled)) *
           (1 - smooth(.75f * c.limits.w, c.limits.w, roughness));
}

// Pyramid level a hit reads: the radius in pixels of a cone with tangent alpha = roughness squared
// at the hit's image distance. Level 0 is the full image, level k a texel of 2^k pixels.
inline float reflectionLevel(float roughness, float lengthPixels) {
    const float radius = roughness * roughness * lengthPixels;
    return std::clamp(std::log2(std::max(1.f, radius)), 0.f, float(reflectionLevels));
}

// Split-sum weight of the base lobe without an environment table (Karis 2014). Mirrors
// reflectWeight in shaders/reflections.slang: a reflection adds confidence * radiance * this.
inline glm::vec3 reflectionWeight(glm::vec3 f0, float roughness, float nv) {
    const glm::vec4 c0(-1, -.0275f, -.572f, .022f), c1(1, .0425f, 1.04f, -.04f);
    const glm::vec4 r = roughness * c0 + c1;
    const float a004 = std::min(r.x * r.x, std::exp2(-9.28f * nv)) * r.x + r.y;
    const glm::vec2 ab = glm::vec2(-1.04f, 1.04f) * a004 + glm::vec2(r.z, r.w);
    return glm::clamp(f0 * ab.x + ab.y, glm::vec3(0), glm::vec3(1));
}

} // namespace detail
} // namespace raysynapse::gpu
