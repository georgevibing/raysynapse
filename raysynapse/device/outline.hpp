#pragma once
// Outlines around selected draws for gpu::Pipeline: the styles that a host sets, the constants that
// every backend uploads and the region of the image that they cover. Header-only and GPU-free, so
// the portable tests check the same numbers the programs use. See docs/outlines.md.
#include "../render/camera.hpp"
#include "../render/renderer.hpp"
#include "../render/visibility.hpp"
#include "ranges.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::gpu {

// Style of the draws that select it with render::DrawStyle::outline. Colours are straight RGBA in display
// values, as on the Hud. Light, exposure and bloom do not affect them, and an alpha of zero disables a
// part.
struct Outline {
    glm::vec4 line{0};       // Around the visible parts of the draws.
    glm::vec4 hiddenLine{0}; // Around the occluded parts.
    glm::vec4 fill{0};       // Over the visible parts of the draws.
    glm::vec4 hiddenFill{0}; // Over the silhouette of the occluded parts.
    float width = 2;         // Of the line, in output pixels. 0.5 to 254. The cost grows with the widest line of a view.
    bool operator==(const Outline&) const = default;
    [[nodiscard]] bool shows() const noexcept {
        return line.a > 0 || hiddenLine.a > 0 || fill.a > 0 || hiddenFill.a > 0;
    }
};
constexpr std::size_t maxOutlines = render::OUTLINES;

// What the last frame of a view outlined.
struct OutlineState {
    unsigned draws = 0;             // Draws that were rendered again for their outline.
    glm::uvec4 area{0};             // Region processed, in pixels: left, top, width and height.
    unsigned samples = 0;           // Quality::outlineSamples, 0 without the feature.
    bool operator==(const OutlineState&) const = default;
};

namespace detail {

// One draw with an outline. In the order of the outlines, so that a later one wins where two
// overlap.
struct Outlined {
    unsigned draw = 0, outline = 0;
    float padding = 0; // DrawStyle::padding.
};

// psSpread stores the distance to the shape in eight bits. outlineReach adds one pixel to the widest line.
inline constexpr float widestOutline = 254;
inline void validateOutlines(std::span<const Outline> outlines, float margin) {
    const auto field = [](std::size_t i, const char* part) { return "Effects::outlines[" + std::to_string(i) + "]." + part; };
    for (std::size_t i = 0; i < outlines.size(); ++i) {
        const auto& o = outlines[i];
        for (const auto& [part, colour] : {std::pair{"line", o.line}, std::pair{"hiddenLine", o.hiddenLine},
                                           std::pair{"fill", o.fill}, std::pair{"hiddenFill", o.hiddenFill}})
            for (int k = 0; k < 4; ++k)
                if (!(colour[k] >= 0 && colour[k] <= 1)) // Also rejects NaN. The name is built for an error alone.
                    requireRange(field(i, part) + "." + "rgba"[k], colour[k], 0, 1);
        if (!(o.width >= .5f && o.width <= widestOutline))
            requireRange(field(i, "width"), o.width, .5, widestOutline, " pixels");
    }
    requireRange("Effects::outlineMargin", margin, 0, 1000, " metres");
}

// View-projection matrix without the temporal jitter. `jitter` is FrameView::jitter.
[[nodiscard]] inline glm::mat4 steadyView(glm::mat4 view, glm::vec2 jitter) {
    for (int i = 0; i < 4; ++i) {
        view[i].x -= 2 * jitter.x * view[i].w;
        view[i].y += 2 * jitter.y * view[i].w;
    }
    return view;
}

// The pixels that the marked draws and their lines can cover: left, top, width and height. Zero when
// none is in view. bounds holds world boxes, view the matrix of steadyView.
[[nodiscard]] inline glm::uvec4 outlineArea(const glm::mat4& view, std::span<const render::Bounds> bounds,
                                            glm::uvec2 size, float reach) {
    glm::vec2 low(1e30f), high(-1e30f);
    for (const auto& box : bounds) {
        bool before = false, behind = false;
        glm::vec2 from(1e30f), to(-1e30f);
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 side(corner & 1 ? 1 : -1, corner & 2 ? 1 : -1, corner & 4 ? 1 : -1);
            const auto clip = view * glm::vec4(box.center + box.half * side, 1);
            if (!(clip.w > 1e-4f)) {
                behind = true;
                continue;
            }
            before = true;
            const auto at = (glm::vec2(clip.x, -clip.y) / clip.w * .5f + .5f) * glm::vec2(size);
            from = glm::min(from, at), to = glm::max(to, at);
        }
        if (!before)
            continue;
        if (behind) // It crosses the camera plane, so its projected corners do not bound it.
            from = glm::vec2(0), to = glm::vec2(size);
        low = glm::min(low, from), high = glm::max(high, to);
    }
    const float room = std::ceil(reach) + 1;
    low = glm::max(glm::floor(low) - room, glm::vec2(0));
    high = glm::min(glm::ceil(high) + room, glm::vec2(size));
    if (!(high.x > low.x && high.y > low.y))
        return glm::uvec4(0);
    return {glm::uvec2(low), glm::uvec2(high - low)};
}

// Draw only `area` of the picture, over a whole viewport of its size. The depth becomes near / distance
// through a perspective lens, and runs from one at the near plane to zero at the far one through a
// parallel lens. Greater is nearer in both.
[[nodiscard]] inline glm::mat4 outlineMatrix(glm::mat4 view, const render::Perspective& lens, glm::uvec2 size,
                                             glm::uvec4 area) {
    const auto scale = glm::vec2(size) / glm::vec2(area.z, area.w);
    const glm::vec2 shift(scale.x - 2 * float(area.x) / float(area.z) - 1, 1 - scale.y + 2 * float(area.y) / float(area.w));
    for (int i = 0; i < 4; ++i) {
        view[i].x = view[i].x * scale.x + view[i].w * shift.x;
        view[i].y = view[i].y * scale.y + view[i].w * shift.y;
        view[i].z = lens.orthographic() ? view[i].w - view[i].z : i == 3 ? lens.nearClip : 0;
    }
    return view;
}

// The constants of shaders/outline.slang.
struct OutlineFrame {
    glm::vec4 depth{0}; // The distance at depth d is x / d, or y + z * d where x is zero. See outlineDepth.
    glm::vec4 place{0}; // xy the left top of the area, zw its size.
    glm::vec4 other{0}; // x the widest line, y the margin in metres, z display white in an HDR window or zero.
    std::array<glm::vec4, 4 * maxOutlines> looks{};
    std::array<glm::vec4, 2> widths{};
};
static_assert(sizeof(OutlineFrame) == (3 + 4 * maxOutlines + 2) * 16);

[[nodiscard]] inline glm::vec4 outlineDepth(const render::Perspective& lens) {
    return lens.orthographic() ? glm::vec4(0, lens.farClip, lens.nearClip - lens.farClip, 0)
                               : glm::vec4(lens.nearClip, 0, 0, 0);
}
// Of the outlines that a frame uses. Whole pixels to search on each side.
[[nodiscard]] inline float outlineReach(std::span<const Outline> outlines, std::span<const Outlined> marked) {
    float widest = 0;
    for (const auto& mark : marked)
        if (const auto& o = outlines[mark.outline - 1]; o.line.a > 0 || o.hiddenLine.a > 0)
            widest = std::max(widest, o.width);
    return widest > 0 ? std::ceil(widest + .5f) : 0;
}
[[nodiscard]] inline OutlineFrame outlineFrame(std::span<const Outline> outlines, float margin,
                                               const render::Perspective& lens, glm::uvec4 area, float reach,
                                               float hdrWhite) {
    OutlineFrame frame{.depth = outlineDepth(lens), .place = area, .other = {reach, margin, hdrWhite, 0}};
    for (std::size_t i = 0; i < std::min(outlines.size(), maxOutlines); ++i) {
        const auto& o = outlines[i];
        frame.looks[4 * i] = o.line;
        frame.looks[4 * i + 1] = o.hiddenLine;
        frame.looks[4 * i + 2] = o.fill;
        frame.looks[4 * i + 3] = o.hiddenFill;
        frame.widths[i / 4][int(i % 4)] = o.width;
    }
    return frame;
}
// Outline work of one view, ready for a device. Empty without a draw in the area.
struct OutlineWork {
    glm::mat4 matrix{1};  // Of the marked draws, over the area alone.
    glm::uvec4 area{0};
    OutlineFrame frame{}; // other.z is left to the device.
    std::vector<unsigned> draws; // By their outline.
    struct Run {
        unsigned outline, first, count;
    };
    std::vector<Run> runs;
    [[nodiscard]] bool active() const noexcept { return !draws.empty(); }
    void clear() {
        area = glm::uvec4(0);
        draws.clear();
        runs.clear();
    }
};
// Bytes of the images for an area of this size: depth and stencil at each sample, and two small ones.
[[nodiscard]] constexpr std::uint64_t outlineBytes(glm::uvec2 image, unsigned samples, unsigned depthBytes = 4) {
    return std::uint64_t(image.x) * image.y * (depthBytes * samples + 2 + 4);
}

// Dimensions of the images that hold an area. They grow in steps, so that an approaching object does
// not reallocate them in every frame. `size` is the view and `largest` the largest of all views, for
// images that several views share.
[[nodiscard]] inline glm::uvec2 outlineImage(glm::uvec2 have, glm::uvec4 area, glm::uvec2 size,
                                             glm::uvec2 largest = glm::uvec2(0)) {
    const auto side = [](unsigned now, unsigned need, unsigned most, unsigned any) {
        if (now >= need && now <= std::max(most, any))
            return now;
        unsigned step = 128;
        while (step < need)
            step += step / 2;
        return std::max(need, std::min(step, most));
    };
    return {side(have.x, area.z, size.x, largest.x), side(have.y, area.w, size.y, largest.y)};
}
} // namespace detail
} // namespace raysynapse::gpu
