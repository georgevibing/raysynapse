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
#include "../render/lights.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <span>

namespace engine::gpu {
// Shadows of small things and of what touches, from the depth of the view. They add to the shadow maps
// of the sun and of lamps and never replace them: what the camera cannot see casts none. Photometric
// raster only.
struct ContactShadows {
    bool enabled = false;
    float strength = 1;      // 1 darkens as much as the shadow map, 0 not at all. [0, 1].
    float thickness = .005f; // How thick the march takes a surface to be, as a share of its distance. (0, .1].
    unsigned lamps = 4;      // How many lamps with a shadow map have them too: those that light the view most. [0, 4].
    bool operator==(const ContactShadows&) const = default;
};

namespace detail {
inline void validateContact(const ContactShadows& c) {
    if (!(c.strength >= 0 && c.strength <= 1))
        throw std::invalid_argument("ContactShadows::strength must be in [0, 1]");
    if (!(c.thickness > 0 && c.thickness <= .1f))
        throw std::invalid_argument("ContactShadows::thickness must be in (0, 0.1]");
    if (c.lamps > 4)
        throw std::invalid_argument("ContactShadows::lamps must be at most 4");
}

inline constexpr int contactLine = 64;          // Pixels that share their depths. contact-shadows.slang, LINE.
inline constexpr unsigned contactRow = 256;     // Lines in one row of the dispatch, which has a limit on each side.
inline constexpr double contactFar = 4'000'000; // Pixels. A light farther out is moved in along its direction.
inline constexpr unsigned contactSlots = 4;     // Lamps in the second word of a pixel, 8 bits each.
inline constexpr float contactShell = .25f;     // Metres around a lamp where nothing counts as a caster: its own shade.
inline constexpr float contactDeep = .05f;      // Metres. No surface counts as thicker for a lamp, or ledges far away would shade the walls behind them.

// Constants of shaders/contact-shadows.slang, one block per view and frame.
struct alignas(16) ContactFrame {
    glm::vec4 light;   // Its pixel and depth value. w: 1 where the way leads to that pixel, -1 where it leads away.
    glm::vec4 depth;   // Value of an empty pixel, value at an endless distance, thickness as a share of the
                       // difference to it and, for a parallel view, as a difference of its own.
    glm::uvec4 layout; // First word of the shade in the light words, width, height, number of fans.
    // The picture falls into up to eight fans of lines. First cell across and down, cells across and down.
    std::array<glm::ivec4, 8> fans{};
    // A lamp's slot from 1, or 0 for the sun. Pixels around the lamp where nothing casts. Words for each pixel.
    // contactDeep as depth: times the squared difference to an endless distance.
    glm::vec4 lamp{0, 0, 1, 0};
};
static_assert(sizeof(ContactFrame) == 192);

// A word for each pixel: its shade in the low byte and the depth that has it above. With lamps a second
// word behind those of the whole view has the shades of four, as one to eight ones in a byte of zeros.
constexpr std::uint64_t contactBytes(unsigned width, unsigned height, bool lamps = false) {
    return std::uint64_t(width) * height * (lamps ? 8 : 4);
}

// Lines of the whole view. Each cell has 64 of them.
inline unsigned contactLines(const ContactFrame& f) {
    unsigned lines = 0;
    for (unsigned i = 0; i < f.layout.w; ++i)
        lines += unsigned(contactLine * f.fans[i].z * f.fans[i].w);
    return lines;
}

// The picture falls into four quarters around the light. A quarter that is not square splits along its
// diagonal, because lines run across the longer side. `area` is the first pixel and the end of what they cover.
inline void contactFans(ContactFrame& f, glm::ivec2 light, glm::ivec4 area) {
    constexpr int n = contactLine;
    const std::array bounds{area.x - light.x, light.y - area.w, area.z - light.x, light.y - area.y};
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

// A lamp that has contact shadows in a view.
struct ContactLamp {
    unsigned id = 0;     // In the lamp list of the frame.
    float strength = 0;  // Fades to 0 before another lamp takes its place. [0, 1].
    glm::vec3 position{};
    float radius = 0;    // Of its bulb.
    glm::ivec4 area{};   // The pixels its light can reach: the first and the end.
    float range = 0;     // Where its light ends, or 0.
    glm::vec4 cone{0, 0, 0, -1}; // Its axis, and the cosine of the angle where the light of a spot ends.
};
struct ContactLamps {
    std::array<ContactLamp, contactSlots> lamps{};
    unsigned count = 0;
};
// Whether a lamp has shadow pages. Takes the words of render::shadows::Set.
inline bool contactPages(std::span<const std::uint32_t> pages) {
    return pages.size() > 8 && std::ranges::any_of(pages.subspan(8, std::min<std::size_t>(pages[6], pages.size() - 8)),
                                                   [](std::uint32_t entry) { return entry != 0; });
}
// The lamps that light the view most, of those with shadow pages. `lights` are the words of render::lights::Set.
inline ContactLamps contactLamps(std::span<const std::uint32_t> lights, std::span<const std::uint32_t> pages,
                                 const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height, unsigned most) {
    using namespace render::lights::detail;
    ContactLamps result;
    most = std::min(most, contactSlots);
    if (!most || lights.size() <= HEADER || !contactPages(pages))
        return result;
    const auto count = std::min<std::size_t>({lights[0], pages[6], pages.size() - 8, (lights.size() - HEADER) / LIGHT});
    const glm::mat4 rows = glm::transpose(viewProjection);
    struct Candidate {
        ContactLamp lamp;
        float score = 0;
    };
    // The best ones in order, and one more that says how close the next is.
    std::array<Candidate, contactSlots + 1> best{};
    for (std::size_t id = 0; id < count; ++id) {
        if (!pages[8 + id])
            continue;
        const auto at = [&](std::size_t word) { return std::bit_cast<float>(lights[HEADER + id * LIGHT + word]); };
        Candidate c{{unsigned(id), 1, {at(0), at(1), at(2)}, std::sqrt(at(7)), {0, 0, int(width), int(height)}}};
        const float range = c.lamp.range = std::sqrt(at(3));
        c.lamp.cone = {at(8), at(9), at(10), at(11)};
        // Which share of its light the view can hold: 1 with the lamp inside, 0 where its range ends.
        float share = 1;
        if (range > 0) {
            for (const glm::vec4 side : {rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1], rows[3]}) {
                const float length = glm::length(glm::vec3(side));
                if (length > 0)
                    share = std::min(share, (glm::dot(glm::vec3(side), c.lamp.position) + side.w) / (length * range) + 1);
            }
            // The box around its range, unless a corner is behind the camera.
            glm::vec2 low(1e9f), high(-1e9f);
            bool ahead = true;
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 to(corner & 1 ? range : -range, corner & 2 ? range : -range, corner & 4 ? range : -range);
                const glm::vec4 p = viewProjection * glm::vec4(c.lamp.position + to, 1);
                ahead = ahead && p.w > 1e-3f;
                const glm::vec2 pixel = (glm::vec2(p.x, -p.y) / std::max(p.w, 1e-3f) * .5f + .5f) * glm::vec2(width, height);
                low = glm::min(low, pixel);
                high = glm::max(high, pixel);
            }
            if (ahead) {
                const glm::vec2 size(width, height);
                c.lamp.area = {glm::ivec2(glm::floor(glm::clamp(low, glm::vec2(0), size))), glm::ivec2(glm::ceil(glm::clamp(high, glm::vec2(0), size)))};
            }
        }
        const glm::vec3 apart = c.lamp.position - eye;
        c.score = std::max(0.f, share) * (.2126f * at(4) + .7152f * at(5) + .0722f * at(6)) / (1 + glm::dot(apart, apart));
        if (!(c.score > 0) || c.lamp.area.x >= c.lamp.area.z || c.lamp.area.y >= c.lamp.area.w)
            continue;
        for (std::size_t i = 0; i <= most; ++i)
            if (c.score > best[i].score)
                std::swap(c, best[i]);
    }
    for (unsigned i = 0; i < most && best[i].score > 0; ++i) {
        auto& lamp = result.lamps[result.count] = best[i].lamp;
        lamp.strength = best[most].score > 0 ? glm::clamp(4 * (best[i].score / best[most].score - 1), 0.f, 1.f) : 1;
        result.count += lamp.strength > 0;
    }
    return result;
}

// `light` is the direction to a sun with w = 0, or the place of a lamp with w = 1. viewProjection is the
// jittered matrix the depth was drawn with, reversed or not. `lamp` says the slot and the lamp of a lamp.
inline ContactFrame contactFrame(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height,
                                 bool reverse, unsigned first, glm::vec4 light, const ContactShadows& settings,
                                 unsigned slot = 0, const ContactLamp& lamp = {}, bool lamps = false) {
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
    if (slot && parallel)
        f.depth.w = std::min(f.depth.w, contactDeep / std::abs(key));
    f.layout = {first, width, height, 0};
    contactFans(f, glm::ivec2(int(f.light.x + .5f), int(f.light.y + .5f)),
                slot ? lamp.area : glm::ivec4(0, 0, int(width), int(height)));
    f.lamp.z = lamps ? 2.f : 1.f;
    if (slot) {
        // How many pixels a metre takes at the lamp.
        const glm::dvec3 up(viewProjection[0][1], viewProjection[1][1], viewProjection[2][1]);
        const double metre = .5 * height * glm::length(up) / std::max(w, 1e-3);
        f.lamp = {float(slot), w > 0 ? float(metre * (contactShell + lamp.radius)) : 0.f, 2, parallel ? 0.f : contactDeep * std::abs(key)};
    }
    return f;
}
// Constants::contact. Floats keep the first word exactly up to 64 MiB of light words.
inline glm::vec4 contactShade(const ContactShadows& settings, unsigned first, unsigned width, unsigned height, bool sun, bool lamps) {
    return {float(first), float(width), sun ? settings.strength : 0, lamps ? float(height) : 0};
}
// Everything the pass draws for a view: the sun first, then its lamps.
struct ContactPlan {
    std::array<ContactFrame, 1 + contactSlots> frames{};
    unsigned count = 0;
    // Whether the first of them is the sun, which writes the depth of every pixel beside its shade. If a lamp comes
    // first, the pass that clears does. Without any, frames[0] still says what to clear.
    bool sun = false;
};
inline ContactPlan contactPlan(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height, bool reverse,
                               unsigned first, glm::vec3 toSun, bool sun, const ContactLamps& chosen, bool lamps,
                               const ContactShadows& settings) {
    ContactPlan plan{.sun = sun};
    plan.frames[0].layout = {first, width, height, 0};
    plan.frames[0].lamp.z = lamps ? 2.f : 1.f;
    if (sun)
        plan.frames[plan.count++] = contactFrame(viewProjection, eye, width, height, reverse, first, {toSun, 0}, settings, 0, {}, lamps);
    for (unsigned i = 0; i < chosen.count; ++i)
        plan.frames[plan.count++] = contactFrame(viewProjection, eye, width, height, reverse, first,
                                                 {chosen.lamps[i].position, 1}, settings, i + 1, chosen.lamps[i], lamps);
    return plan;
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
