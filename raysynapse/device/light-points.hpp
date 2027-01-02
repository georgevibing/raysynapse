#pragma once
// Light points: low-frequency lighting evaluated once in each block of 4x4 pixels, and a second time
// where the block contains another surface. The camera pass interpolates the points around a pixel.
// Probe light and ambient occlusion use them. Header-only and GPU-free, for every backend and the
// portable tests. See shaders/points.slang and shaders/light-points.slang.
#include "ambient-occlusion.hpp"
#include "material-route.hpp"
#include <span>

namespace raysynapse::gpu {
// Scene-derived diffuse lighting, independent of the legacy full ray camera. automatic stays on the
// shared path. enhanced opts into experimental inline queries. probes lights the scene and its
// characters from a world-space probe field around the camera, including sky visibility, traced in
// compute.
enum class DiffuseLight { off, low, shared, automatic, enhanced, probes };
// The probe field and its update schedule are shared. Only the ray traversal changes.
enum class ProbeTracing { software, preferHardware };
enum class DiffuseTechnique { off, surface, rayTraced, probes, hardwareProbes };

// Where a view evaluates low-frequency lighting: DiffuseLight::probes and
// Effects::ambientOcclusion. Pipeline::lightPoints reports what drew.
enum class LightPoints {
    automatic,  // At light points where the view can hold them, else at every pixel.
    everyPixel, // At every pixel, to compare or to measure.
};
// What the last view read at light points. False for a term that is off or was read at every pixel, and for probes
// while the program that reads light points is still compiling.
struct LightPointState {
    bool probes = false, occlusion = false;
    // The traced pass sampled the rectangular emitter separately from the other bounce light.
    bool panel = false;
    bool operator==(const LightPointState&) const = default;
};

namespace detail {
inline constexpr unsigned pointBlock = 4, pointWords = 13, pointLayers = 2; // points.slang, pointStride.

// Missing depth must keep the fallback as geometry comes and goes.
// A host program being compiled can cover that surface on the next frame.
enum class PointDepthSupport { ready, pending, missing };

class PointDepthCoverage {
    bool partial[2]{}; // Window and render targets have separate histories.

  public:
    // Whether light points can be placed on the camera depth of these draws. `thin`: the scene draws strips of
    // Scene::thin, which this depth omits. `cut`: which draws are alpha-tested. A host surface that reads the
    // scene colour or transmits light draws after the opaque scene, so no point waits for its depth. `support`:
    // whether a program writes the depth of a material, given whether the draw is cut.
    template<class Cut, class Support>
    bool complete(bool target, bool thin, std::span<const unsigned> draws, const render::Scene& scene,
                  const LobeRoute& route, std::span<const std::uint8_t> seeing, Cut cut, Support support) {
        partial[target] |= thin;
        if (partial[target])
            return false;
        bool ready = true;
        for (auto id : draws) {
            const auto& material = scene.materials[scene.draws[id].material];
            if (material.shader >= 0 && (seesBehind(seeing, material.shader) || transmissive(material, route)))
                continue;
            const PointDepthSupport state = support(material, bool(cut(id)));
            if (state == PointDepthSupport::missing) {
                partial[target] = true;
                return false;
            }
            ready &= state == PointDepthSupport::ready;
        }
        return ready;
    }
};

struct LightPointSelection {
    LightPointState selected{};
    bool traced = false;
    glm::uvec2 groups{};
    std::uint64_t bytes = 0;
};

struct PointLayout {
    unsigned across = 0, down = 0;
    [[nodiscard]] unsigned words() const { return across * down * pointWords * pointLayers; }
    [[nodiscard]] std::uint64_t bytes() const { return std::uint64_t(words()) * 4; }
    bool operator==(const PointLayout&) const = default;
};
constexpr PointLayout pointLayout(unsigned width, unsigned height) {
    return {(width + pointBlock - 1) / pointBlock, (height + pointBlock - 1) / pointBlock};
}
// Whether rays start at light points in a view of this size. In a smaller view the points are too far
// apart for sharp contact occlusion, and a ray at every pixel costs no more than the points of a large
// view.
constexpr bool pointsCarryRays(unsigned width, unsigned height) {
    return std::uint64_t(width) * height > 640 * 360;
}
// Directions, and steps on each side of one, per point. One frame has less error than the per-pixel
// tier of the same name with its history. See docs/progress.md.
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
} // namespace raysynapse::gpu
