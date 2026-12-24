#pragma once
// Light points: smooth light at one place in each block of 4x4 pixels, and at a second one where the
// block holds another surface. The camera pass mixes the points around a pixel. Probe light and
// ambient occlusion use them. Header-only and GPU-free, for both devices and the portable tests.
// See shaders/points.slang and shaders/light-points.slang.
#include "ambient-occlusion.hpp"

namespace engine::gpu {
// Where a view works out light that changes slowly over a surface: DiffuseLight::probes and
// Effects::ambientOcclusion. Pipeline::lightPoints tells what drew.
enum class LightPoints {
    automatic,  // At light points where the view can hold them, else at every pixel.
    everyPixel, // At every pixel, to compare or to measure.
};
// What the last view read at light points. False for a term that is off or was read at every pixel.
struct LightPointState {
    bool probes = false, occlusion = false;
    bool operator==(const LightPointState&) const = default;
};

namespace detail {
inline constexpr unsigned pointBlock = 4, pointWords = 13, pointLayers = 2; // points.slang, pointStride.

struct PointLayout {
    unsigned across = 0, down = 0;
    [[nodiscard]] unsigned words() const { return across * down * pointWords * pointLayers; }
    [[nodiscard]] std::uint64_t bytes() const { return std::uint64_t(words()) * 4; }
    bool operator==(const PointLayout&) const = default;
};
constexpr PointLayout pointLayout(unsigned width, unsigned height) {
    return {(width + pointBlock - 1) / pointBlock, (height + pointBlock - 1) / pointBlock};
}
// Whether rays start at light points in a view of this size. In a smaller one the points stand too far
// apart for a sharp contact, and a ray at every pixel costs no more than the points of a large view.
constexpr bool pointsCarryRays(unsigned width, unsigned height) {
    return std::uint64_t(width) * height > 640 * 360;
}
// Directions and steps on each side of one, per point. One frame of these comes closer to the truth
// than the tier of the same name does at every pixel with its history. See docs/progress.md.
constexpr OcclusionTier pointTier(OcclusionQuality quality) {
    return quality == OcclusionQuality::low ? OcclusionTier{4, 9}
           : quality >= OcclusionQuality::high ? OcclusionTier{8, 20}
                                               : OcclusionTier{6, 10};
}

// Constants of shaders/light-points.slang, one block per view and frame.
struct alignas(16) PointFrame {
    OcclusionFrame view; // The grid that holds the probes in depth.w, 0 for a view that reads none. No history.
    glm::uvec4 layout;   // First word of the points, blocks across and down, first word of the body shade or 0.
};
static_assert(sizeof(PointFrame) == 208);

// viewProjection is the jittered matrix the depth was drawn with, reversed or not.
inline PointFrame pointFrame(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height,
                             bool reverse, unsigned grid, unsigned first, const AmbientOcclusion& occlusion = {},
                             unsigned bodies = 0) {
    PointFrame f{occlusionFrame(viewProjection, eye, {}, width, height, occlusion, false, false, 0, reverse), {}};
    const auto tier = pointTier(occlusion.quality);
    f.view.control.x = float(tier.slices);
    f.view.control.y = float(tier.steps);
    f.view.depth.w = float(grid);
    const auto blocks = pointLayout(width, height);
    f.layout = {first, blocks.across, blocks.down, bodies};
    return f;
}
// Constants::occlusion for a view whose points hold the occlusion. Floats keep both words exactly.
inline glm::vec4 pointOcclusion(float strength, unsigned first, unsigned width, unsigned height) {
    const auto blocks = pointLayout(width, height);
    return {8 + strength, 0, float(first), float(blocks.across + 8192 * blocks.down)};
}
} // namespace detail
} // namespace engine::gpu
