#pragma once
// Outlines around chosen draws for gpu::Pipeline: the looks a host sets, the constants both devices
// upload and the part of the picture they work on. Header-only and GPU-free, so the portable tests
// check the same numbers the programs use. See docs/outlines.md.
#include "../render/camera.hpp"
#include "../render/renderer.hpp"
#include "../render/visibility.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu {

// How the draws look that name it in render::DrawStyle::outline. Colours are straight RGBA in display
// values, as on the Hud. No light, exposure or bloom changes them, and an alpha of zero leaves a part out.
struct Outline {
    glm::vec4 line{0};       // Around the draws, where they are in sight.
    glm::vec4 hiddenLine{0}; // Around them, where something stands in front.
    glm::vec4 fill{0};       // Over the draws, where they are in sight.
    glm::vec4 hiddenFill{0}; // Over the shape they would have, where something stands in front.
    float width = 2;         // Of the line, in pixels of the output. 0.5 to 16.
    bool operator==(const Outline&) const = default;
    [[nodiscard]] bool shows() const noexcept {
        return line.a > 0 || hiddenLine.a > 0 || fill.a > 0 || hiddenFill.a > 0;
    }
};
constexpr std::size_t maxOutlines = render::OUTLINES;

// What the last frame of a view outlined.
struct OutlineState {
    unsigned draws = 0;             // Drawn once more for their outline.
    glm::uvec4 area{0};             // The pixels it worked on: left, top, width and height.
    unsigned samples = 0;           // Quality::outlineSamples, 0 without the feature.
    bool operator==(const OutlineState&) const = default;
};

namespace detail {

// One draw with an outline, in the order of the outlines, so that a later one wins where two meet.
struct Outlined {
    unsigned draw = 0, outline = 0;
    float padding = 0; // DrawStyle::padding.
};

inline void validateOutlines(std::span<const Outline> outlines, float margin) {
    const auto colour = [](glm::vec4 c) {
        return glm::all(glm::greaterThanEqual(c, glm::vec4(0))) && glm::all(glm::lessThanEqual(c, glm::vec4(1)));
    };
    for (const auto& o : outlines)
        if (!colour(o.line) || !colour(o.hiddenLine) || !colour(o.fill) || !colour(o.hiddenFill) ||
            !(o.width >= .5f && o.width <= 16))
            throw std::invalid_argument("Effects::outlines needs colours from 0 to 1 and a width from 0.5 to 16 pixels");
    if (!(margin >= 0 && margin <= 1000))
        throw std::invalid_argument("Effects::outlineMargin must be from 0 to 1000 metres");
}

// The matrix of a view without the shift of its temporal sampling. `jitter` is FrameView::jitter.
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
        if (behind) // It reaches past the eye, so its corners do not bound it.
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
// One view's outlines, ready for a device. Empty without a draw in the area.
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
// Bytes of the images behind an area of this size: depth and stencil at each sample, and two small ones.
[[nodiscard]] constexpr std::uint64_t outlineBytes(glm::uvec2 image, unsigned samples, unsigned depthBytes = 4) {
    return std::uint64_t(image.x) * image.y * (depthBytes * samples + 2 + 4);
}

// Sides of the images that hold an area. They grow in steps, so that a figure that comes closer does
// not ask for new ones in every frame. `size` is the view and `largest` the largest of all views, for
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
} // namespace engine::gpu
