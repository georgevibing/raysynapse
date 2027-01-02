#pragma once
// Screen-space ambient occlusion for gpu::Pipeline. Header-only and GPU-free, so the
// portable tests check the settings, the constants the devices upload and the kernel
// maths of shaders/ambient-occlusion.slang against a double-precision reference.
// See docs/ambient-occlusion.md.
#include <glm/glm.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <vector>

namespace raysynapse::gpu {
// Directions and steps on each side: low 4 x 9, medium 6 x 10, high 8 x 20 per light point, or
// low 2 x 4, medium 3 x 6, high 4 x 10 per pixel where a view has no light points.
// Traced casts rays through the meshes instead, for contact and lamp shadows in bounce light. It needs
// DiffuseLight::probes and falls back to high without them. Pipeline::occlusionTraced reports the result.
enum class OcclusionQuality { low, medium, high, traced };

// Darkens ambient, environment, probe and bounce light where nearby geometry hides the
// sky. Never darkens the sun, local lights or emission. Photometric raster only.
struct AmbientOcclusion {
    bool enabled = false;
    float radius = .5f;   // World-space radius in metres. Geometry beyond it does not occlude. (0, 16].
    float strength = 1;   // 1 applies the full term, 0 none. [0, 1].
    OcclusionQuality quality = OcclusionQuality::medium;
    bool operator==(const AmbientOcclusion&) const = default;
};

namespace detail {
struct OcclusionTier {
    unsigned slices, steps; // Screen directions per pixel and samples on each side of one.
};
constexpr OcclusionTier occlusionTier(OcclusionQuality quality) {
    return quality == OcclusionQuality::low ? OcclusionTier{2, 4}
           : quality >= OcclusionQuality::high ? OcclusionTier{4, 10}
                                               : OcclusionTier{3, 6};
}
inline void validateOcclusion(const AmbientOcclusion& o) {
    if (!(o.radius > 0 && o.radius <= 16))
        throw std::invalid_argument("AmbientOcclusion::radius must be in (0, 16] metres");
    if (!(o.strength >= 0 && o.strength <= 1))
        throw std::invalid_argument("AmbientOcclusion::strength must be in [0, 1]");
    if (o.quality < OcclusionQuality::low || o.quality > OcclusionQuality::traced)
        throw std::invalid_argument("AmbientOcclusion::quality must be low, medium, high or traced");
}
// The quality this view can draw. Traced needs the mesh trees and the probes.
inline AmbientOcclusion supportedOcclusion(AmbientOcclusion o, bool probes) {
    if (o.quality == OcclusionQuality::traced && !probes)
        o.quality = OcclusionQuality::high;
    return o;
}

// An occluder fades out from 0.9 to 1.1 times the radius, so one crossing the radius does
// not pop. The reference has a hard edge at the radius; the fade is centred on it.
inline constexpr double occlusionFalloff = .2;
// Maximum sample distance from a pixel, as a fraction of the view height.
inline constexpr double occlusionReach = .25;

// Constants of shaders/ambient-occlusion.slang, one block per view and frame.
struct alignas(16) OcclusionFrame {
    glm::mat4 unproject; // (ndc x, ndc y, depth, 1) to the position relative to the eye, homogeneous.
    glm::vec4 forward;   // Camera forward in the world. w is 1 for an orthographic view.
    glm::vec4 right;     // Screen right in the world. w is the radius in metres.
    glm::vec4 up;        // Screen up in the world. w is pixels per metre at unit depth, or per metre if parallel.
    glm::vec4 size;      // Width, height and their reciprocals.
    glm::vec4 temporal;  // Jitter change since the last frame in UV (xy), history usable (z), accumulate (w).
    glm::vec4 control;   // Slices, steps, noise frame, farthest sample in pixels.
    glm::vec4 depth;     // Inverse axial depth (axial if parallel) = x * depth value + y. Clear depth in z. Traced: the
                         // offset of the mesh trees in the light words in w.
    glm::vec4 eye;       // The eye in the world. FILTER copies it into the field's header. Traced at light points:
                         // their first word in the light words in w.
};
static_assert(sizeof(OcclusionFrame) == 192);
// After a view's field of width * height values: the matrix from eye-relative positions to
// the clip space its depth was drawn in (16 floats), the eye (3) and forward (3). The camera
// pass reprojects with it when the renderer reset its motion. ambient-occlusion.slang, FILTER.
inline constexpr unsigned occlusionHeader = 32;
// Scratch words between passes: one per pixel, or three per light point (two points per 4x4 block).
// Keep the capacity on a path change. A new view or size starts with zero.
constexpr std::uint64_t occlusionRaw(unsigned width, unsigned height, bool raysAtPoints, std::uint64_t capacity = 0) {
    const std::uint64_t w = width, h = height;
    return std::max(capacity, raysAtPoints ? 6 * ((w + 3) / 4) * ((h + 3) / 4) : w * h);
}

// viewProjection is the jittered matrix the depth was drawn with, reversed or not.
inline OcclusionFrame occlusionFrame(const glm::mat4& viewProjection, glm::vec3 eye, glm::vec2 jitterChange,
                                     unsigned width, unsigned height, const AmbientOcclusion& settings,
                                     bool history, bool accumulate, unsigned frame, bool reverse = false) {
    const glm::dmat4 vp(viewProjection);
    const auto row = [&](int r) { return glm::dvec3(vp[0][r], vp[1][r], vp[2][r]); };
    const bool parallel = row(3) == glm::dvec3(0);
    const glm::dvec3 forward = glm::normalize(parallel ? row(2) : row(3));
    // The jitter adds a multiple of the forward axis to the first two rows.
    const auto across = [&](int r) { return row(r) - glm::dot(row(r), forward) * forward; };
    const glm::dvec3 right = across(0), up = across(1);
    const glm::dmat4 relative = vp * glm::translate(glm::dmat4(1), glm::dvec3(eye));
    const auto tier = occlusionTier(settings.quality);
    OcclusionFrame f;
    f.unproject = glm::mat4(glm::inverse(relative));
    f.forward = {glm::vec3(forward), parallel ? 1.f : 0.f};
    f.right = {glm::vec3(glm::normalize(right)), settings.radius};
    f.up = {glm::vec3(glm::normalize(up)), float(.5 * height * glm::length(up))};
    f.size = {float(width), float(height), 1.f / float(width), 1.f / float(height)};
    f.temporal = {jitterChange.x, jitterChange.y, history ? 1.f : 0.f, accumulate ? 1.f : 0.f};
    f.control = {float(tier.slices), float(tier.steps), float(frame % 1024), float(occlusionReach * height)};
    // The depth value is affine in the inverse axial depth (in the axial depth if parallel).
    double z[2], key[2];
    for (int i = 0; i < 2; ++i) {
        const double axial = 1. + i;
        const glm::dvec4 clip = relative * glm::dvec4(forward * axial, 1);
        z[i] = clip.z / clip.w;
        key[i] = parallel ? axial : 1 / axial;
    }
    const double scale = (key[1] - key[0]) / (z[1] - z[0]);
    f.depth = {float(scale), float(key[0] - scale * z[0]), reverse ? 0.f : 1.f, 0};
    f.eye = {eye, 0};
    return f;
}

// Camera pose of a view, used to separate a camera cut from ordinary motion.
struct OcclusionCamera {
    glm::vec3 eye{0}, forward{0};
};
inline OcclusionCamera occlusionCamera(const glm::mat4& inverseViewProjection, glm::vec3 eye) {
    const auto at = [&](float z) {
        const glm::vec4 h = inverseViewProjection * glm::vec4(0, 0, z, 1);
        return glm::vec3(h) / h.w;
    };
    return {eye, glm::normalize(at(1) - at(0))};
}
// Per view: whether last frame's field can be applied and its history reused.
struct OcclusionTrack {
    AmbientOcclusion settings{};
    OcclusionCamera camera{};
    unsigned width = 0, height = 0, parity = 0;
    std::uint64_t frames = 0;
    bool valid = false;
};
struct OcclusionStep {
    bool run = false;       // Record the passes this frame.
    bool apply = false;     // The camera pass reads last frame's field.
    bool history = false;   // The filter blends last frame's field. Also rotates the noise.
    bool reproject = false; // The camera pass finds the field through its header, not the motion.
    unsigned read = 0, write = 0;
    unsigned frame = 0; // Frames this view has recorded. Moves the noise of rays.
    OcclusionCamera camera{}; // Of this frame.
    bool current = false; // Trace from a complete depth prepass before the camera draws.
    unsigned cameraField() const { return current ? write : read; }
};
// A cut, a new size, new settings or a camera jump invalidate the old field. Only a complete
// early pass can supply a new one immediately. While the renderer keeps the motion of the
// frame, that motion finds the field at any speed. Packet::effectCut
// follows host cuts, plus any colour-history reset when using shared reconstruction.
// `reset` is the renderer's FrameView::reset: it also follows a change of lens or effects,
// and it sets every motion of the frame to zero. Then the field applies through the camera
// it was drawn with, which holds for still geometry, and nothing blends: each frame shows
// its own spatially filtered field.
inline OcclusionStep occlusionStep(const OcclusionTrack& track, const AmbientOcclusion& settings, unsigned width,
                                   unsigned height, bool cut, bool reset, const OcclusionCamera& camera,
                                   bool accumulate, bool earlyPoints = false) {
    if (!settings.enabled)
        return {};
    // After a reset a camera jump cannot be told apart from a change of lens or effects.
    constexpr float translation = .25f, directionCosine = .94f;
    const bool still = !reset || (glm::length(camera.eye - track.camera.eye) <= translation &&
                                  glm::dot(camera.forward, track.camera.forward) >= directionCosine);
    const bool same = track.valid && track.settings == settings && track.width == width &&
                      track.height == height && !cut && still;
    // At a few rays per pixel the traced term needs temporal accumulation, also in a view without its
    // own history.
    accumulate = accumulate || settings.quality == OcclusionQuality::traced;
    // No motion or history is needed to filter a new field. At light points the
    // complete camera depth already exists, so shade from this field on a cut.
    const bool current = !same && earlyPoints && settings.quality == OcclusionQuality::traced;
    return {true, same, same && accumulate && !reset, same && reset, track.parity, 1 - track.parity,
            unsigned(track.frames % 1024), camera, current};
}
// Call after the passes are recorded.
inline void occlusionRecorded(OcclusionTrack& track, const AmbientOcclusion& settings, unsigned width,
                              unsigned height, const OcclusionStep& step) {
    track = {settings, step.camera, width, height, step.write, track.frames + 1, true};
}
// The camera pass constant: strength when the field applies, plus 4 when traced, 1 to reproject
// through the field's header, field size.
inline glm::vec4 occlusionConstant(const OcclusionStep& step, const AmbientOcclusion& settings, unsigned width,
                                   unsigned height) {
    const float traced = settings.quality == OcclusionQuality::traced ? 4.f : 0.f;
    if (!step.apply && !step.current)
        return glm::vec4(0);
    // With only spatial support, one dark ray can erase a narrow fold. Keep a third
    // of the probe estimate on this draw only. The stored field stays unbiased by this mix.
    const float strength = step.current ? settings.strength * (2.f / 3.f) : settings.strength;
    return {strength + traced, step.reproject || step.current ? 1.f : 0.f, float(width), float(height)};
}

// Jimenez et al. 2016, equation 10: multiple bounces from surfaces of the same albedo.
// It never darkens and is the identity at full visibility.
inline float multiBounce(float visibility, float albedo) {
    const float a = 2.0404f * albedo - .3324f, b = -4.7951f * albedo + .6417f, c = 2.7552f * albedo + .6903f;
    return std::min(1.f, std::max(visibility, ((visibility * a + b) * visibility + c) * visibility));
}

// The view's occlusion field holds 32 bits a pixel: visibility in the top 12 of the low 16,
// frames accumulated in the bottom 4 and the half-precision axial depth in the high 16.
inline std::uint16_t toHalf(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, 4);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = int((bits >> 23) & 0xffu) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7fffffu;
    if (exponent <= 0)
        return std::uint16_t(sign);
    if (exponent >= 31)
        return std::uint16_t(sign | 0x7c00u);
    // Round to nearest even, as f32tof16 does.
    std::uint32_t half = sign | (std::uint32_t(exponent) << 10) | (mantissa >> 13);
    const std::uint32_t rest = mantissa & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (half & 1u)))
        ++half;
    return std::uint16_t(half);
}
inline float fromHalf(std::uint16_t half) {
    const std::uint32_t sign = std::uint32_t(half & 0x8000u) << 16;
    const std::uint32_t exponent = (half >> 10) & 0x1fu, mantissa = half & 0x3ffu;
    std::uint32_t bits;
    if (exponent == 0)
        return (half & 0x8000u ? -1.f : 1.f) * std::ldexp(float(mantissa), -24);
    bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
    if (exponent == 31)
        bits = sign | 0x7f800000u | (mantissa << 13);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
inline std::uint32_t packField(float visibility, unsigned frames, float depth) {
    const auto v = std::uint32_t(std::lround(std::clamp(visibility, 0.f, 1.f) * 4095.f));
    return (v << 4) | std::min(frames, 15u) | (std::uint32_t(toHalf(depth)) << 16);
}
struct Field {
    float visibility;
    unsigned frames;
    float depth;
};
inline Field unpackField(std::uint32_t packed) {
    return {float((packed >> 4) & 0xfffu) / 4095.f, packed & 15u, fromHalf(std::uint16_t(packed >> 16))};
}

// A CPU depth image: the position of the surface seen through each pixel centre,
// relative to the eye, or nothing for the sky. Tests build these analytically.
// Four depths at the corners of a pixel square, in row order, interpolate when their
// inverses lie on one plane (the diagonals agree) and none is more than half as far again
// as another. A step edge along one axis passes the first test, so the second catches it.
// The shader applies the same tests.
inline bool coplanar(const double (&u)[4]) {
    const double residual = std::abs(u[0] + u[3] - u[1] - u[2]);
    const double lo = std::min({u[0], u[1], u[2], u[3]}), hi = std::max({u[0], u[1], u[2], u[3]});
    return hi <= 1.5 * lo && residual <= .01 * (std::abs(u[0] - u[3]) + std::abs(u[1] - u[2])) + 1e-4 * lo;
}

struct OcclusionImage {
    unsigned width = 0, height = 0;
    std::vector<std::optional<glm::dvec3>> positions;
    glm::dvec3 forward{0, 0, -1}, right{1, 0, 0}, up{0, 1, 0};
    double focal = 1; // Pixels per metre at unit depth, or per metre if parallel.
    bool parallel = false;

    [[nodiscard]] const std::optional<glm::dvec3>& at(int x, int y) const {
        x = std::clamp(x, 0, int(width) - 1);
        y = std::clamp(y, 0, int(height) - 1);
        return positions[std::size_t(y) * width + std::size_t(x)];
    }
    [[nodiscard]] double axial(const glm::dvec3& p) const { return glm::dot(p, forward); }
    // Continuous pixel coordinates of a point, top-left origin.
    [[nodiscard]] glm::dvec2 project(const glm::dvec3& p) const {
        const double scale = parallel ? focal : focal / axial(p);
        return {.5 * width + glm::dot(p, right) * scale, .5 * height - glm::dot(p, up) * scale};
    }
    [[nodiscard]] glm::dvec3 view(const glm::dvec3& p) const {
        return parallel ? -forward : glm::normalize(-p);
    }
    // Axial depth of the visible surface at continuous pixel coordinates. Within one plane
    // the inverse depth (or the depth, if parallel) is affine on the screen, so bilinear
    // interpolation is exact there. Where the four pixels around do not lie on one plane,
    // at an edge or a crease, the nearest pixel decides. Off its centre that depth puts the
    // point above or below a grazing surface: see docs/ambient-occlusion.md, limits. Where
    // one of the four is the sky the depth is undefined, as outside the screen: on a grazing floor
    // the nearest depth would lift the point above the floor beside the horizon.
    [[nodiscard]] std::optional<double> surface(glm::dvec2 pixel) const {
        const glm::dvec2 t = pixel - .5, base = glm::floor(t), f = t - base;
        const auto& nearest = at(int(std::floor(pixel.x)), int(std::floor(pixel.y)));
        const auto nearestDepth = [&]() -> std::optional<double> {
            return nearest ? std::optional(axial(*nearest)) : std::nullopt;
        };
        double value[4];
        for (int i = 0; i < 4; ++i) {
            const auto& q = at(int(base.x) + (i & 1), int(base.y) + (i >> 1));
            if (!q)
                return std::nullopt;
            value[i] = parallel ? axial(*q) : 1 / axial(*q);
        }
        if (!coplanar(value))
            return nearestDepth();
        const double v = glm::mix(glm::mix(value[0], value[1], f.x), glm::mix(value[2], value[3], f.x), f.y);
        return parallel ? v : 1 / v;
    }
    // The surface point at continuous pixel coordinates, as the shader reconstructs it.
    [[nodiscard]] std::optional<glm::dvec3> position(glm::dvec2 pixel) const {
        if (!(pixel.x >= 0 && pixel.y >= 0 && pixel.x < width && pixel.y < height))
            return std::nullopt; // Undefined outside the screen.
        const auto depth = surface(pixel);
        if (!depth)
            return std::nullopt;
        const double sx = (pixel.x - .5 * width) / focal, sy = (.5 * height - pixel.y) / focal;
        if (parallel)
            return right * sx + up * sy + forward * *depth;
        return (forward + right * sx + up * sy) * *depth;
    }
};

// The shader's normal: on each axis, the side whose straight-line prediction of the
// centre depth is better, so a crease or a silhouette does not bend it.
inline glm::dvec3 occlusionNormal(const OcclusionImage& image, int x, int y) {
    const auto& c = image.at(x, y);
    if (!c)
        return -image.forward;
    const std::optional<glm::dvec3> none;
    const auto inside = [&](int i, int j) -> const std::optional<glm::dvec3>& {
        return i >= 0 && j >= 0 && i < int(image.width) && j < int(image.height) ? image.at(i, j) : none;
    };
    const auto tangent = [&](int dx, int dy) {
        const auto& n1 = inside(x - dx, y - dy);
        const auto& n2 = inside(x - 2 * dx, y - 2 * dy);
        const auto& p1 = inside(x + dx, y + dy);
        const auto& p2 = inside(x + 2 * dx, y + 2 * dy);
        const double dc = image.axial(*c);
        const auto miss = [&](const auto& a, const auto& b) {
            return a && b ? std::abs(2 * image.axial(*a) - image.axial(*b) - dc) : 1e30;
        };
        const double before = miss(n1, n2), after = miss(p1, p2);
        if (before < after)
            return *c - *n1;
        if (p1)
            return *p1 - *c;
        return n1 ? *c - *n1 : dx ? image.right : -image.up;
    };
    glm::dvec3 n = glm::cross(tangent(1, 0), tangent(0, 1)); // Right then down: faces the viewer.
    n = glm::normalize(n);
    if (glm::dot(n, image.view(*c)) < 0)
        n = -n;
    return n;
}

// The noise the shader uses for pixel (x, y): two numbers in [0, 1). A 4 x 4 pattern that the
// spatial filter averages away, moved each frame when the view accumulates.
inline glm::dvec2 occlusionNoise(int x, int y, unsigned frame, bool accumulate) {
    static constexpr int bayer[16]{0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const int index = bayer[(y & 3) * 4 + (x & 3)];
    double slice = (index + .5) / 16, step = std::fmod(index * .6180339887498949 + .5, 1.);
    if (accumulate) {
        slice = std::fmod(slice + frame * .7548776662466927, 1.);
        step = std::fmod(step + frame * .5698402909980532, 1.);
    }
    return {slice, step};
}

// Visibility of one pixel as the shader computes it before filtering, in [0, 2]: ground-truth ambient
// occlusion (Jimenez et al. 2016), slices of the hemisphere around the view vector with
// horizons from the depth image, integrated in closed form with the cosine weight.
inline double occlusionKernel(const OcclusionImage& image, int x, int y, double radius, unsigned slices,
                              unsigned steps, glm::dvec2 noise, double reach) {
    const auto& centre = image.at(x, y);
    if (!centre)
        return 1;
    const glm::dvec3 p = *centre, v = image.view(p), n = occlusionNormal(image, x, y);
    const double depth = image.axial(p);
    const double pixels = std::min(reach, radius * (image.parallel ? image.focal : image.focal / depth));
    if (pixels < 1)
        return 1;
    const double pi = std::numbers::pi;
    // Slices turn evenly about the view vector, not about the screen normal, so the
    // estimate stays unbiased away from the centre of a wide view.
    const glm::dvec3 e1 = glm::normalize(image.right - glm::dot(image.right, v) * v), e2 = glm::cross(v, e1);
    double total = 0, open = 0;
    for (unsigned slice = 0; slice < slices; ++slice) {
        const double phi = (slice + noise.x) / slices * pi;
        const glm::dvec3 ortho = std::cos(phi) * e1 + std::sin(phi) * e2;
        // The screen direction of the slice at this pixel, y down.
        const double a = image.axial(p), along = glm::dot(ortho, image.forward);
        glm::dvec2 omega = image.parallel
                               ? glm::dvec2(glm::dot(ortho, image.right), -glm::dot(ortho, image.up))
                               : glm::dvec2(a * glm::dot(ortho, image.right) - glm::dot(p, image.right) * along,
                                            -(a * glm::dot(ortho, image.up) - glm::dot(p, image.up) * along));
        omega = glm::normalize(omega);
        const glm::dvec3 axis = glm::normalize(glm::cross(ortho, v));
        const glm::dvec3 projected = n - axis * glm::dot(n, axis);
        const double length = glm::length(projected);
        if (length < 1e-9)
            continue;
        const double cosN = std::clamp(glm::dot(projected, v) / length, -1., 1.);
        const double angle = (glm::dot(ortho, projected) < 0 ? -1 : 1) * std::acos(cosN);
        double horizon[2]{std::cos(angle + pi / 2), std::cos(angle - pi / 2)};
        const double low[2]{horizon[0], horizon[1]};
        for (unsigned step = 0; step < steps; ++step) {
            double s = (step + std::fmod(noise.y + slice * .6180339887498949, 1.)) / steps;
            s += 1.3 / pixels; // Evenly spaced: a crease needs samples out to the radius.
            const glm::dvec2 offset = omega * (s * pixels);
            for (int side = 0; side < 2; ++side) {
                // Off the pixel centres, so every sample lies in the slice. Depth is affine on
                // the screen within a triangle, so the bilinear depth of a plane is exact.
                const auto q = image.position(glm::dvec2(x + .5, y + .5) + (side ? -offset : offset));
                if (!q)
                    continue;
                const glm::dvec3 delta = *q - p;
                const double distance = glm::length(delta);
                const double weight =
                    std::clamp(((1 + occlusionFalloff / 2) * radius - distance) / (occlusionFalloff * radius), 0., 1.);
                const double cosine = std::lerp(low[side], glm::dot(delta / distance, v), weight);
                horizon[side] = std::max(horizon[side], cosine);
            }
        }
        double h0 = -std::acos(std::clamp(horizon[1], -1., 1.));
        double h1 = std::acos(std::clamp(horizon[0], -1., 1.));
        h0 = angle + std::clamp(h0 - angle, -pi / 2, pi / 2);
        h1 = angle + std::clamp(h1 - angle, -pi / 2, pi / 2);
        const double arc0 = (cosN + 2 * h0 * std::sin(angle) - std::cos(2 * h0 - angle)) / 4;
        const double arc1 = (cosN + 2 * h1 * std::sin(angle) - std::cos(2 * h1 - angle)) / 4;
        total += length * (arc0 + arc1);
        // The same slice with nothing above the surface. A slice across a tilted plane exceeds 1,
        // and only the average over every direction is exact. Dividing by the open value makes
        // each pixel exact on a plane, so a filter cut short by an edge or the sky stays unbiased.
        open += length * (cosN + angle * std::sin(angle));
    }
    return open > 0 ? std::clamp(total / open, 0., 2.) : 1;
}

// Double-precision reference: cosine-weighted visibility over the hemisphere around the
// true normal, each direction marched to `radius` against the same depth image. A point
// behind the visible surface is hidden. Points that leave the image are visible.
inline double referenceVisibility(const OcclusionImage& image, int x, int y, glm::dvec3 normal, double radius,
                                  unsigned rings = 48, unsigned marches = 256) {
    const auto& centre = image.at(x, y);
    if (!centre)
        return 1;
    const glm::dvec3 p = *centre;
    const glm::dvec3 t = glm::normalize(std::abs(normal.y) < .9 ? glm::cross(normal, glm::dvec3(0, 1, 0))
                                                                : glm::cross(normal, glm::dvec3(1, 0, 0)));
    const glm::dvec3 b = glm::cross(normal, t);
    const double pi = std::numbers::pi;
    unsigned visible = 0, count = 0;
    for (unsigned i = 0; i < rings; ++i)
        for (unsigned j = 0; j < 4 * rings; ++j) {
            // Equal-area cells of the projected disc: cosine-weighted directions.
            const double u = (i + .5) / rings, w = (j + .5) / (4 * rings);
            const double r = std::sqrt(u), phi = 2 * pi * w;
            const glm::dvec3 d = t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + normal * std::sqrt(1 - u);
            bool hidden = false;
            for (unsigned k = 1; k <= marches && !hidden; ++k) {
                const glm::dvec3 q = p + d * (radius * k / marches);
                const glm::dvec2 pixel = image.project(q);
                if (pixel.x < 0 || pixel.y < 0 || pixel.x >= image.width || pixel.y >= image.height)
                    break;
                const auto surface = image.surface(pixel);
                // A small tolerance keeps the receiving plane itself from hiding its own rays.
                hidden = surface && image.axial(q) > *surface * (1 + 1e-7) + 1e-6;
            }
            visible += !hidden;
            ++count;
        }
    return double(visible) / count;
}
} // namespace detail
} // namespace raysynapse::gpu
