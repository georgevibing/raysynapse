#pragma once
// Layered focus blur of gpu::Pipeline (Quality::focusBlur). Header-only and GPU-free, so the
// portable tests check the sizes and radii that the devices use. See shaders/focus.slang and
// docs/game-optics.md.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine::gpu {
// Who draws Finish::defocus. compact: 16 samples while the frame is resolved, at most 32 pixels wide.
// layered: near and far layers of their own after it, with Quality::focusBlur.
enum class FocusTechnique { none, compact, layered };

namespace detail {
// Mirrored in shaders/focus.slang. The passes work in half the pixels of the view.
struct alignas(16) FocusFrame {
    glm::vec4 size; // xy the view, zw the layers, in pixels
    glm::vec4 lens; // x sharp distance in metres, y radius at an endless distance, z largest radius, in pixels. w reach in tiles
};
static_assert(sizeof(FocusFrame) == 32);

inline constexpr unsigned focusLevels = 4; // Each half the size of the one before.
inline constexpr unsigned focusTile = 16;  // Pixels of a layer along the side of a tile.

struct FocusSizes {
    glm::uvec2 layer{0}, tiles{0};
    glm::uvec2 levels[focusLevels]{};
};
inline FocusSizes focusSizes(unsigned width, unsigned height) {
    FocusSizes s;
    s.layer = (glm::uvec2(width, height) + 1u) / 2u;
    s.tiles = (s.layer + focusTile - 1u) / focusTile;
    s.levels[0] = s.layer;
    for (unsigned i = 1; i < focusLevels; ++i)
        s.levels[i] = (s.levels[i - 1] + 1u) / 2u;
    return s;
}
inline FocusFrame focusFrame(unsigned width, unsigned height, float distance, float defocus, float limit) {
    const auto s = focusSizes(width, height);
    // A tile looks as far as the widest blur can come from, and two more for the filtering between tiles.
    const float reach = std::ceil(std::min(defocus > 0 ? limit : 0.f, 128.f) * .5f / float(focusTile)) + 2;
    return {{width, height, s.layer.x, s.layer.y}, {distance, defocus, limit, reach}};
}
// Radius in pixels of the view for a surface at this depth: below zero in front of the sharp distance.
inline float focusRadius(const FocusFrame& frame, float depth) {
    const float ratio = depth > 0 ? frame.lens.x / depth : 0;
    return std::clamp(frame.lens.y * (1 - ratio), -frame.lens.z, frame.lens.z);
}
// Bytes of the images for a view: the levels, two layers and two grids of tiles, and the shares at
// silhouettes, 8 bytes a pixel.
inline std::uint64_t focusBytes(unsigned width, unsigned height) {
    const auto s = focusSizes(width, height);
    const auto pixels = [](glm::uvec2 v) { return std::uint64_t(v.x) * v.y; };
    std::uint64_t sum = 3 * pixels(s.layer) + 2 * pixels(s.tiles);
    for (const auto& level : s.levels)
        sum += pixels(level);
    return sum * 8;
}
} // namespace detail
} // namespace engine::gpu
