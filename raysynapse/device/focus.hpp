#pragma once
// Layered focus blur of gpu::Pipeline (Quality::focusBlur). Header-only and GPU-free, so the
// portable tests check the sizes and radii used on the devices. See shaders/focus.slang and
// docs/game-optics.md.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace raysynapse::gpu {
// Technique that draws Finish::defocus. compact: 16 samples in the resolve pass, at most 32 pixels wide.
// layered: separate near and far layers after the resolve, with Quality::focusBlur.
enum class FocusTechnique { none, compact, layered };

namespace detail {
// One decision for preparation, recording and the last accepted view report.
[[nodiscard]] inline constexpr FocusTechnique focusTechnique(bool enabled, bool reserved) noexcept {
    return !enabled ? FocusTechnique::none : reserved ? FocusTechnique::layered : FocusTechnique::compact;
}
// Mirrored in shaders/focus.slang. The passes run at half the view resolution.
struct alignas(16) FocusFrame {
    glm::vec4 size; // xy view size, zw layer size, in pixels
    glm::vec4 lens; // x focus distance in metres, y blur radius at infinity, z maximum radius, in pixels. w reach in tiles
};
static_assert(sizeof(FocusFrame) == 32);

inline constexpr unsigned focusLevels = 4; // Each level has half the size of the previous one.
inline constexpr unsigned focusTile = 16;  // Tile side length in layer pixels.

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
    // Tiles covered by the maximum blur radius, plus two for the filtering between tiles.
    const float reach = std::ceil(std::min(defocus > 0 ? limit : 0.f, 128.f) * .5f / float(focusTile)) + 2;
    return {{width, height, s.layer.x, s.layer.y}, {distance, defocus, limit, reach}};
}
// Signed blur radius in view pixels at this depth. Negative in front of the focus distance.
inline float focusRadius(const FocusFrame& frame, float depth) {
    const float ratio = depth > 0 ? frame.lens.x / depth : 0;
    return std::clamp(frame.lens.y * (1 - ratio), -frame.lens.z, frame.lens.z);
}
// Bytes of the images for a view at 8 bytes per pixel: the levels, two layers, two tile grids and the
// silhouette coverage.
inline std::uint64_t focusBytes(unsigned width, unsigned height) {
    const auto s = focusSizes(width, height);
    const auto pixels = [](glm::uvec2 v) { return std::uint64_t(v.x) * v.y; };
    std::uint64_t sum = 3 * pixels(s.layer) + 2 * pixels(s.tiles);
    for (const auto& level : s.levels)
        sum += pixels(level);
    return sum * 8;
}
} // namespace detail
} // namespace raysynapse::gpu
