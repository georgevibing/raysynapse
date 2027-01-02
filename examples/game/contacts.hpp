// SPDX-License-Identifier: MIT
// Contact shadows for Night Shift. Soft dark films ground the props, columns
// and furniture, and faint warm films suggest light below the pendants. They
// are authored overlays and do not react to lights or to moved objects.
//
// Build them with the other props, before Builder::finish().
//
//     auto c = shift::contacts::build(b);
//     const auto range = render::appendStatic(hall, b.finish());
//     for (auto* node : {&c.left, &c.right, &c.body, &c.scenery})
//         *node += range.firstNode;
//
// Keep scenery at identity. Place the other three flat on the ground under a
// figure that faces +Z in its own frame, with ground = at(feet) * turnY(yaw).
//
//     left   ground * at({contacts::bootSide, contacts::actorHeight, contacts::bootAhead})
//     right  ground * at({-contacts::bootSide, contacts::actorHeight, contacts::bootAhead})
//     body   ground * at({0, contacts::actorHeight, 0})
//
// A bad patch or a full builder throws std::invalid_argument. The builder may
// then hold part of the set, so start again with a new one and skip this call
// to run without overlays.
//
// Films blend after display encoding. An alpha of 0.5 halves the displayed
// value, which is much darker than half the light, so keep alphas moderate.
#pragma once

#include "props.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace shift::contacts {
namespace render = raysynapse::render;

// Metres. The floor tiles end at y = 0, the brass tracks at .003 and the route
// emblem lies at .003. Static films clear all three and stay below the actors.
inline constexpr float floorHeight = .0045f, actorHeight = .006f;
// The counter top is at 1.108. The paper slips on it start at 1.110.
inline constexpr float counterHeight = 1.1095f;

// Boot centres in the clerk's frame, from props::avatar.
inline constexpr float bootSide = .088f, bootAhead = .037f;

// Half extents and peak opacity of the three moving shadows.
inline constexpr glm::vec2 bootRadii{.085f, .15f}, bodyRadii{.44f, .38f};
inline constexpr float bootOpacity = .7f, bodyOpacity = .42f;

// Where the counter props stand, as (x, z) and yaw. These repeat
// shift::layout, which is declared after this header is included.
inline constexpr glm::vec2 tally{.70f, .60f}, lever{.36f, .60f}, monitor{1.09f, .47f}, signal{-.27f, .55f};
inline constexpr float leverYaw = -.10f, monitorYaw = -.34f;

// Films are cut at these (x, z) limits, so none hangs over the counter edge or
// runs through the skirting.
struct Area {
    glm::vec2 minimum, maximum;
};
inline constexpr Area floorArea{{-6.8f, .066f}, {6.8f, 5.55f}}, counterArea{{-2.13f, .3f}, {2.13f, .86f}};

// A level film with full opacity over its core and a smooth falloff across the
// feather. A zero core gives an oval. The colour is linear with alpha in w.
struct Patch {
    glm::vec2 centre{0}, core{0}, feather{.1f}; // Half extents along local X and Z.
    float yaw = 0;                              // Same direction as props::turnY.
    glm::vec4 color{0, 0, 0, .5f};
};

namespace detail {
// Fraction of the texture's half width where the falloff reaches zero. The
// clear border is one texel wide in the smallest, 8 texel mip.
inline constexpr float reach = .75f;

struct Point {
    glm::vec2 position, uv;
};

// Keep the part of a convex polygon where side * (position - limit) >= 0.
// Cuts run from the inside out, so neighbours that share an edge still meet.
[[nodiscard]] inline std::vector<Point> cut(const std::vector<Point>& polygon, int axis, float limit,
                                            float side) {
    std::vector<Point> kept;
    kept.reserve(polygon.size() + 1);
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto& a = polygon[i];
        const auto& b = polygon[(i + 1) % polygon.size()];
        const float da = side * (a.position[axis] - limit), db = side * (b.position[axis] - limit);
        if (da >= 0)
            kept.push_back(a);
        if ((da >= 0) == (db >= 0))
            continue;
        const auto& inner = da >= 0 ? a : b;
        const auto& outer = da >= 0 ? b : a;
        const float di = std::max(da, db), t = di / (di - std::min(da, db));
        Point p{glm::mix(inner.position, outer.position, t), glm::mix(inner.uv, outer.uv, t)};
        p.position[axis] = limit;
        kept.push_back(p);
    }
    return kept;
}

inline void validate(const Patch& p, const Area& area, float height) {
    bool valid = std::isfinite(p.yaw) && std::isfinite(height);
    for (int i = 0; i < 2; ++i)
        valid = valid && std::isfinite(p.centre[i]) && std::isfinite(p.core[i]) && p.core[i] >= 0 &&
                std::isfinite(p.feather[i]) && p.feather[i] > 0 && std::isfinite(area.minimum[i]) &&
                std::isfinite(area.maximum[i]) && area.minimum[i] < area.maximum[i];
    for (int i = 0; i < 4; ++i)
        valid = valid && p.color[i] >= 0 && p.color[i] <= 1;
    if (!valid)
        throw std::invalid_argument("Contact patch needs finite extents, a positive feather, a nonempty area "
                                    "and a colour in [0, 1]");
}
} // namespace detail

// White texels with a radial alpha. The falloff is flat at the centre and at
// the rim, so neither a light pool nor a shadow shows a point or an outline.
[[nodiscard]] inline render::Texture falloff() {
    unsigned size = 128;
    render::Texture t{"Night Shift contact falloff", size, size, 0, render::Format::srgb8, {}};
    std::vector<float> alpha(std::size_t{size} * size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const auto p = ((glm::vec2(float(x), float(y)) + .5f) / float(size) * 2.f - 1.f) / detail::reach;
            const float a = std::max(0.f, 1 - glm::dot(p, p));
            alpha[std::size_t{y} * size + x] = a * a;
        }
    for (;;) {
        ++t.levels;
        for (std::size_t i = 0; i < std::size_t{size} * size; ++i) {
            t.bytes.insert(t.bytes.end(), 3, std::uint8_t{255});
            t.bytes.push_back(static_cast<std::uint8_t>(alpha[i] * 255 + .5f));
        }
        if (size == 8) // A smaller mip would lose the clear border.
            return t;
        const unsigned next = size / 2;
        for (unsigned y = 0; y < next; ++y)
            for (unsigned x = 0; x < next; ++x) {
                const std::size_t i = 2 * (std::size_t{y} * size + x);
                alpha[std::size_t{y} * next + x] =
                    .25f * (alpha[i] + alpha[i + 1] + alpha[i + size] + alpha[i + size + 1]);
            }
        size = next;
    }
}

// Unlit, so the colour is exact under every light. Blending also keeps it out
// of the depth buffer and the shadow casters. Only the upper side is drawn.
[[nodiscard]] inline render::Material film(std::string name, glm::vec4 color) {
    auto m = props::finish(std::move(name), glm::vec3(color), 1);
    m.base.a = color.a;
    m.blend = true;
    m.unlit = true;
    return m;
}

// Append one film at the given height, cut to the area. At most nine cells. A
// patch wholly outside the area adds nothing.
inline void lay(render::Geometry& out, const Patch& patch, const Area& area, float height) {
    detail::validate(patch, area, height);
    const float c = std::cos(patch.yaw), s = std::sin(patch.yaw);
    const glm::vec2 right{c, -s}, ahead{s, c};
    const auto stops = [](float core, float feather) {
        return std::array{-core - feather, -core, core, core + feather};
    };
    const auto xs = stops(patch.core.x, patch.feather.x), zs = stops(patch.core.y, patch.feather.y);
    constexpr std::array uv{.5f - .5f * detail::reach, .5f, .5f, .5f + .5f * detail::reach};
    const auto corner = [&](std::size_t i, std::size_t j) {
        return detail::Point{patch.centre + xs[i] * right + zs[j] * ahead, {uv[i], uv[j]}};
    };
    for (std::size_t j = 0; j < 3; ++j)
        for (std::size_t i = 0; i < 3; ++i) {
            if (!(xs[i + 1] > xs[i] && zs[j + 1] > zs[j]))
                continue; // The core has no size along this axis.
            std::vector<detail::Point> cell{corner(i, j), corner(i, j + 1), corner(i + 1, j + 1),
                                            corner(i + 1, j)};
            for (int axis = 0; axis < 2; ++axis) {
                cell = detail::cut(cell, axis, area.minimum[axis], 1);
                cell = detail::cut(cell, axis, area.maximum[axis], -1);
            }
            if (cell.size() < 3)
                continue;
            const auto first = static_cast<std::uint32_t>(out.vertices.size());
            for (const auto& p : cell)
                out.vertices.push_back({{p.position.x, height, p.position.y},
                                        {0, 1, 0},
                                        p.uv,
                                        {right.x, 0, right.y, -1},
                                        patch.color});
            for (std::uint32_t k = 2; k < static_cast<std::uint32_t>(cell.size()); ++k)
                out.indices.insert(out.indices.end(), {first, first + k - 1, first + k});
        }
}

// Everything that rests on the hall floor and never moves. Positions come from
// examples/night-line/station.py, whose Y axis is this frame's -Z. One draw
// blends its triangles in index order, so light goes first and shade covers it.
[[nodiscard]] inline render::Geometry floorFilms() {
    render::Geometry g;
    const auto add = [&](glm::vec2 centre, glm::vec2 core, glm::vec2 feather, glm::vec4 color) {
        lay(g, {.centre = centre, .core = core, .feather = feather, .color = color}, floorArea, floorHeight);
    };
    const auto shade = [](float alpha) { return glm::vec4(0, 0, 0, alpha); };
    const glm::vec4 warm{1, .62f, .3f, .11f};

    // Light pools. The counter and benches stand below the rear lamps, so their
    // pools sit in front on open floor. All of them stay off the route emblem.
    for (float side : {-1.f, 1.f}) {
        add({1.64f * side, 1.8f}, {0, 0}, {1.f, .9f}, warm);
        add({4.8f * side, 1.85f}, {0, 0}, {1.1f, .95f}, warm);
        add({3.63f * side, 3.5f}, {0, 0}, {1.2f, 1.2f}, warm);
    }

    // Ambient shade along the back wall and under the counter overhang. The
    // counter film ends at z = .84, just short of the emblem at .85.
    for (float side : {-1.f, 1.f})
        add({4.4f * side, floorArea.minimum.y}, {2.1f, 0}, {.3f, .45f}, shade(.3f));
    add({0, 0}, {2.f, .3f}, {.3f, .54f}, shade(.5f));

    // Column bases have a radius of .292.
    for (float side : {-1.f, 1.f})
        for (glm::vec2 p : {glm::vec2(2.42f, .29f), glm::vec2(5.96f, .29f), glm::vec2(3.7026f, 4.47f),
                            glm::vec2(5.96f, 4.47f)})
            add({p.x * side, p.y}, {0, 0}, {.52f, .52f}, shade(.85f));

    // Benches. Broad shade below the seat, then four feet of radius .071.
    for (float side : {-1.f, 1.f}) {
        const glm::vec2 bench{4.155f * side, .911f};
        add(bench, {.95f, .15f}, {.25f, .3f}, shade(.34f));
        for (float x : {-.96f, .96f})
            for (float z : {-.18f, .18f})
                add(bench + glm::vec2(x, z), {0, 0}, {.13f, .13f}, shade(.7f));
    }

    // Two suitcases, .74 by .317 and .655 by .233.
    add({-2.914f, 1.43f}, {.33f, .12f}, {.17f, .17f}, shade(.6f));
    add({-2.67f, 1.889f}, {.29f, .08f}, {.15f, .15f}, shade(.6f));
    return g;
}

// Films on the counter. The key gets none because the player takes it.
[[nodiscard]] inline render::Geometry counterFilms() {
    render::Geometry g;
    const glm::vec4 shade{0, 0, 0, .62f};
    lay(g, {.centre = tally, .core = {.03f, .02f}, .feather = {.09f, .08f}, .color = shade}, counterArea, counterHeight);
    lay(g, {.centre = lever, .core = {.16f, .07f}, .feather = {.10f, .09f}, .yaw = leverYaw, .color = shade},
        counterArea, counterHeight);
    lay(g, {.centre = signal, .core = {.04f, .04f}, .feather = {.11f, .10f}, .color = shade}, counterArea, counterHeight);
    lay(g, {.centre = monitor, .core = {.2f, .13f}, .feather = {.13f, .12f}, .yaw = monitorYaw, .color = shade},
        counterArea, counterHeight);
    return g;
}

// Root node indices in the builder. Rebase them after appendStatic.
struct Set {
    std::uint32_t left{}, right{}, body{}; // Centred at the origin in the XZ plane, facing +Z.
    std::uint32_t scenery{};               // Every static film, already in hall coordinates.

    [[nodiscard]] static Set build(props::Builder& b) {
        const auto map = b.texture(falloff());
        const auto boot =
            b.material(film("Night Shift boot shadow", {0, 0, 0, bootOpacity}), {.albedo = map});
        const auto figure =
            b.material(film("Night Shift body shadow", {0, 0, 0, bodyOpacity}), {.albedo = map});
        // Vertex colours carry the tint and opacity of each static film.
        const auto still = b.material(film("Night Shift contact films", glm::vec4(1)), {.albedo = map});

        const auto oval = [](glm::vec2 radii) {
            render::Geometry g;
            lay(g, {.feather = radii, .color = glm::vec4(1)}, {-2.f * radii, 2.f * radii}, 0);
            return g;
        };
        props::Model sole, shadow;
        sole.parts.emplace_back(b.geometry(oval(bootRadii)), boot);
        shadow.parts.emplace_back(b.geometry(oval(bodyRadii)), figure);

        Set set;
        set.left = sole.place(b, "Night Shift left boot shadow").index();
        set.right = sole.place(b, "Night Shift right boot shadow").index();
        set.body = shadow.place(b, "Night Shift body shadow").index();
        const auto root = b.group(glm::mat4(1), {}, "Night Shift contact films");
        b.mesh(floorFilms(), still, glm::mat4(1), root, "Night Shift floor films");
        b.mesh(counterFilms(), still, glm::mat4(1), root, "Night Shift counter films");
        set.scenery = root.index();
        return set;
    }
};

[[nodiscard]] inline Set build(props::Builder& b) {
    return Set::build(b);
}
} // namespace shift::contacts
