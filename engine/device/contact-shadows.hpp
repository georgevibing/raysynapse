#pragma once
// Contact shadows: the fine shadows that a shadow map is too coarse for, found in the depth of the
// view. From each pixel a march toward the light looks for surfaces in front of its way. Header-only
// and GPU-free, for both devices and the portable tests. See shaders/contact-shadows.slang and
// docs/contact-shadows.md.
//
// The way the work is shared out follows "Screen Space Shadows" by Bend Studio (SIGGRAPH 2023),
// Copyright 2023 Sony Interactive Entertainment, Apache License 2.0. All pixels on one line toward the
// light read the same depths, so 64 of them on a line share what they read. See NOTICES.md.
#include "ambient-occlusion.hpp"
#include <array>

namespace engine::gpu {
// Shadows of small things and of what touches, from the depth of the view. They add to the shadow map
// of the sun and never replace it: what the camera cannot see casts none. Photometric raster only.
struct ContactShadows {
    bool enabled = false;
    float strength = 1;      // 1 darkens as much as the shadow map, 0 not at all. [0, 1].
    float thickness = .005f; // How thick the march takes a surface to be, as a share of its distance. (0, .1].
    bool operator==(const ContactShadows&) const = default;
};

namespace detail {
inline void validateContact(const ContactShadows& c) {
    if (!(c.strength >= 0 && c.strength <= 1))
        throw std::invalid_argument("ContactShadows::strength must be in [0, 1]");
    if (!(c.thickness > 0 && c.thickness <= .1f))
        throw std::invalid_argument("ContactShadows::thickness must be in (0, 0.1]");
}

inline constexpr int contactLine = 64;          // Pixels that share their depths. contact-shadows.slang, LINE.
inline constexpr unsigned contactRow = 256;     // Lines in one row of the dispatch, which has a limit on each side.
inline constexpr double contactFar = 4'000'000; // Pixels. A light farther out is moved in along its direction.

// Constants of shaders/contact-shadows.slang, one block per view and frame.
struct alignas(16) ContactFrame {
    glm::vec4 light;   // Its pixel and depth value. w: 1 where the way leads to that pixel, -1 where it leads away.
    glm::vec4 depth;   // Value of an empty pixel, value at an endless distance, thickness as a share of the
                       // difference to it and, for a parallel view, as a difference of its own.
    glm::uvec4 layout; // First word of the shade in the light words, width, height, number of fans.
    // The picture falls into up to eight fans of lines. First cell across and down, cells across and down.
    std::array<glm::ivec4, 8> fans{};
};
static_assert(sizeof(ContactFrame) == 176);

// A word for each pixel: its shade in the low byte and the depth that has it above.
constexpr std::uint64_t contactBytes(unsigned width, unsigned height) { return std::uint64_t(width) * height * 4; }

// Lines of the whole view. Each cell has 64 of them.
inline unsigned contactLines(const ContactFrame& f) {
    unsigned lines = 0;
    for (unsigned i = 0; i < f.layout.w; ++i)
        lines += unsigned(contactLine * f.fans[i].z * f.fans[i].w);
    return lines;
}

// The picture falls into four quarters around the light. A quarter that is not square splits along its
// diagonal, because lines run across the longer side.
inline void contactFans(ContactFrame& f, glm::ivec2 light, glm::ivec2 size) {
    constexpr int n = contactLine;
    const std::array bounds{-light.x, light.y - size.y, size.x - light.x, light.y};
    unsigned count = 0;
    for (int q = 0; q < 4; ++q) {
        const bool right = q & 1, up = q & 2, tall = q == 0 || q == 3;
        const int left = std::max(0, right ? bounds[0] : -bounds[2]) / n, low = std::max(0, up ? bounds[1] : -bounds[3]) / n;
        const int across = std::max(0, (right ? bounds[2] : -bounds[0]) + n * (tall ? 1 : 2) - 1) / n - left;
        const int down = std::max(0, (up ? bounds[3] : -bounds[1]) + n * (tall ? 2 : 1) - 1) / n - low;
        if (across <= 0 || down <= 0)
            continue;
        glm::ivec4 whole{(right ? left : -(left + across)) + (q >= 2), (up ? -(low + down) : low) + (right ? 1 : 0), across, down};
        // How far the longer side reaches past the diagonal.
        int past = q == 0 ? bounds[0] - bounds[1] : q == 1 ? bounds[2] + bounds[1] : q == 2 ? -bounds[0] - bounds[3] : bounds[3] - bounds[2];
        past = (past + n - 1) / n;
        if (past > 0) {
            glm::ivec4 rest = whole;
            if (tall) {
                rest.w = std::min(whole.w, past);
                whole.w -= rest.w;
                (q == 0 ? rest.y : whole.y) += q == 0 ? whole.w : rest.w;
                rest.x -= q == 0;
                ++rest.z;
            } else {
                rest.z = std::min(whole.z, past);
                whole.z -= rest.z;
                (q == 1 ? rest.x : whole.x) += q == 1 ? whole.z : rest.z;
                rest.y -= q == 2;
                ++rest.w;
            }
            if (rest.z > 0 && rest.w > 0)
                f.fans[count++] = rest;
        }
        if (whole.z > 0 && whole.w > 0)
            f.fans[count++] = whole;
    }
    f.layout.w = count;
}

// `light` is the direction to a sun with w = 0, or the place of a lamp with w = 1. viewProjection is the
// jittered matrix the depth was drawn with, reversed or not.
inline ContactFrame contactFrame(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height,
                                 bool reverse, unsigned first, glm::vec4 light, const ContactShadows& settings) {
    const auto view = occlusionFrame(viewProjection, eye, {}, width, height, {}, false, false, 0, reverse);
    const glm::dvec4 at = glm::dmat4(viewProjection) * glm::dvec4(light);
    // A light beside the camera, or a sun in a parallel view, projects to no pixel. A far one in the same
    // direction stands for it.
    const double nearest = .5 * std::max(std::abs(at.x) * width, std::abs(at.y) * height) / contactFar;
    const double w = at.w < 0 ? std::min(at.w, -std::max(nearest, 1e-30)) : std::max(at.w, std::max(nearest, 1e-30));
    ContactFrame f;
    f.light = {float((at.x / w * .5 + .5) * width), float((.5 - at.y / w * .5) * height), float(at.z / w), w > 0 ? 1.f : -1.f};
    const float key = view.depth.x;
    const bool parallel = view.forward.w > 0;
    f.depth = {view.depth.z, parallel ? 0.f : -view.depth.y / key, parallel ? 0.f : settings.thickness,
               parallel ? settings.thickness * float(height) / (view.up.w * std::abs(key)) : 0.f};
    f.layout = {first, width, height, 0};
    contactFans(f, glm::ivec2(int(f.light.x + .5f), int(f.light.y + .5f)), glm::ivec2(width, height));
    return f;
}
// Constants::contact. Floats keep the first word exactly up to 64 MiB of light words.
inline glm::vec4 contactShade(const ContactShadows& settings, unsigned first, unsigned width) {
    return {float(first), float(width), settings.strength, 0};
}

// The pixels of one line, from the far end toward the light where the way leads there. The twin of
// contact-shadows.slang for the tests.
struct ContactLine {
    glm::dvec2 from, to; // Pixel centres. `to` is one line on.
    double distance;     // From the light at `from`, along the longer side.
    [[nodiscard]] glm::dvec2 at(double k) const { return from + (to - from) * (k / contactLine); }
};
inline ContactLine contactLineAt(const ContactFrame& f, unsigned index) {
    unsigned fan = 0;
    while (fan + 1 < f.layout.w && index >= unsigned(contactLine * f.fans[fan].z * f.fans[fan].w))
        index -= unsigned(contactLine * f.fans[fan].z * f.fans[fan].w), ++fan;
    const auto& cells = f.fans[fan];
    const int step = int(index % contactLine), cell = int(index / contactLine);
    glm::ivec2 xy = (glm::ivec2(cells) + glm::ivec2(cell % cells.z, cell / cells.z)) * contactLine;
    const glm::ivec2 side(glm::sign(glm::vec2(xy)));
    const bool level = std::abs(xy.x + side.y) < std::abs(xy.y - side.x);
    xy += (level ? glm::ivec2(side.y, 0) : glm::ivec2(0, -side.x)) * step;
    const glm::dvec2 light(f.light), centre = glm::floor(light) + .5, rest = light - centre, start(xy);
    const bool wide = std::abs(start.x) > std::abs(start.y);
    const double major = wide ? start.x : start.y, off = (major > 0 ? -1 : 1) * (wide ? rest.x : rest.y), length = std::abs(major);
    const glm::dvec2 from = start + centre;
    return {from, glm::mix(light, from, (length - contactLine + off) / (length + off)), length + off};
}
} // namespace detail
} // namespace engine::gpu
