// SPDX-License-Identifier: MIT
// The Night Meridian, an original Art Deco sleeper express for Night Shift.
// Metres, Y up. Parts are authored as the platform sees them, facing +Z with
// the locomotive on the left. Kit::bake turns the finished train by half a
// turn, so its modelled side faces -Z and the nose points along +X.
//
// The wheels are plain turned discs baked into the body. The caller moves the
// whole train through the root, so separate wheel spin would not be visible.
#pragma once

#include "props.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shift::express {
namespace render = raysynapse::render;
using props::at;
using props::pi;
using props::scaled;
using props::turnX;
using props::turnY;
using props::turnZ;

// One draw per finish for the complete train.
enum Finish : std::size_t {
    crimson,
    ivory,
    brass,
    gilt,
    chassis,
    roof,
    panel,
    glow,
    velvet,
    shade,
    walnut,
    headlight,
    bellows,
    tailRed,
    finishCount
};

// The platform side is in shadow, so each finish carries a little emission.
[[nodiscard]] inline render::Material material(Finish f) {
    const auto make = [](const char* name, glm::vec3 rgb, float roughness, float metallic,
                         glm::vec3 emissive) {
        return props::finish(std::string("Night Meridian ") + name, rgb, roughness, metallic, emissive);
    };
    switch (f) {
    case crimson: {
        auto m = make("crimson lacquer", {.5f, .025f, .035f}, .2f, .1f, {.055f, .0035f, .005f});
        m.coat = .6f;
        return m;
    }
    case ivory:
        return make("ivory pinstripe", {.8f, .7f, .5f}, .3f, 0, {.09f, .075f, .045f});
    case brass:
        return make("brass", {.76f, .44f, .14f}, .27f, .75f, {.1f, .052f, .014f});
    case gilt:
        return make("gilt lettering", {.95f, .7f, .3f}, .3f, .35f, {.5f, .32f, .1f});
    case chassis:
        return make("undercarriage", {.05f, .055f, .062f}, .5f, .4f, {.009f, .01f, .012f});
    case roof:
        return make("dark steel", {.11f, .13f, .155f}, .34f, .5f, {.013f, .016f, .021f});
    case panel:
        return make("lit compartment", {.6f, .34f, .14f}, .6f, 0, {.85f, .4f, .115f});
    case glow:
        return make("lamp", {1, .75f, .4f}, .4f, 0, {4.2f, 2.1f, .7f});
    case velvet:
        return make("velvet curtain", {.42f, .035f, .045f}, .85f, 0, {.2f, .022f, .018f});
    case shade:
        return make("window blind", {.85f, .68f, .42f}, .8f, 0, {1.15f, .66f, .25f});
    case walnut:
        return make("walnut", {.16f, .07f, .03f}, .45f, 0, {.05f, .022f, .008f});
    case headlight:
        return make("headlamp", {1, .95f, .82f}, .2f, 0, {9, 7.6f, 5.2f});
    case bellows:
        return make("vestibule bellows", {.085f, .07f, .068f}, .8f, 0, {.02f, .015f, .014f});
    case tailRed:
        return make("tail lamp", {.8f, .04f, .02f}, .3f, 0, {3.4f, .12f, .05f});
    case finishCount:
        break;
    }
    throw std::invalid_argument("Unknown Night Meridian finish");
}

// Merges by finish. Vectors keep their geometric growth here, unlike repeated
// props::Shape::add calls, which reserve the exact index count every time.
class Kit {
    std::array<render::Geometry, finishCount> parts;

  public:
    void push(Finish f, const render::Geometry& g) {
        auto& part = parts[f];
        const auto base = static_cast<std::uint32_t>(part.vertices.size());
        part.vertices.insert(part.vertices.end(), g.vertices.begin(), g.vertices.end());
        for (auto i : g.indices)
            part.indices.push_back(base + i);
    }
    void add(Finish f, render::Geometry g, const glm::mat4& placement = glm::mat4(1)) {
        props::transform(g, placement);
        push(f, g);
    }
    void box(Finish f, glm::vec3 centre, glm::vec3 size) {
        push(f, [&] {
            auto g = render::box(size.x, size.y, size.z);
            for (auto& v : g.vertices)
                v.position += centre;
            return g;
        }());
    }

    [[nodiscard]] props::NodeId bake(props::Builder& b, const std::string& name) {
        const auto root = b.group(glm::mat4(1), {}, name);
        for (std::size_t i = 0; i < finishCount; ++i) {
            auto g = std::exchange(parts[i], {});
            if (g.indices.empty())
                continue;
            // An exact half turn about Y. It preserves winding and handedness.
            for (auto& v : g.vertices) {
                v.position = {-v.position.x, v.position.y, -v.position.z};
                v.normal = {-v.normal.x, v.normal.y, -v.normal.z};
                v.tangent = {-v.tangent.x, v.tangent.y, -v.tangent.z, v.tangent.w};
            }
            const auto finish = b.material(material(static_cast<Finish>(i)));
            b.mesh(std::move(g), finish, glm::mat4(1), root, name);
        }
        return root;
    }
};

// A smooth patch. Columns run right and rows run up when seen from outside.
template <class Point>
[[nodiscard]] render::Geometry lattice(unsigned columns, unsigned rows, const Point& point) {
    render::Geometry g;
    g.vertices.reserve(std::size_t{columns + 1} * (rows + 1));
    g.indices.reserve(std::size_t{6} * columns * rows);
    for (unsigned j = 0; j <= rows; ++j)
        for (unsigned i = 0; i <= columns; ++i)
            render::primitive::vertex(g, point(i, j), {0, 0, 1},
                                      {float(i) / float(columns), 1 - float(j) / float(rows)}, {1, 0, 0});
    for (unsigned j = 0; j < rows; ++j)
        for (unsigned i = 0; i < columns; ++i) {
            const unsigned a = j * (columns + 1) + i, d = a + columns + 1;
            for (unsigned index : {a, a + 1, d + 1, a, d + 1, d})
                g.indices.push_back(index);
        }
    render::recomputeFrames(g);
    return g;
}

template <class Point> void skin(Kit& k, Finish f, unsigned columns, unsigned rows, const Point& point) {
    k.push(f, lattice(columns, rows, [&](unsigned i, unsigned j) {
               return point(float(i) / float(columns), float(j) / float(rows));
           }));
}

// Shared carriage section. p runs from the platform side sill at 0 to the
// eaves at 1, over the roof to the far eaves at 2 and down to the sill at 3.
inline constexpr float sill = .14f, eaves = 2.36f, side = 1.1f, crown = .54f;
inline constexpr float belt = .98f, header = 2.1f;

[[nodiscard]] constexpr float along(float y) {
    return (y - sill) / (eaves - sill);
}
[[nodiscard]] inline glm::vec2 rim(float p) { // z, y
    const auto wall = [](float y) {
        const float tuck = (std::max)(0.f, (.5f - y) / .36f);
        return side - .08f * tuck * tuck;
    };
    if (p <= 1) {
        const float y = glm::mix(sill, eaves, p);
        return {wall(y), y};
    }
    if (p < 2) {
        const float a = pi * (p - 1);
        return {side * std::cos(a), eaves + crown * std::sin(a)};
    }
    const float y = glm::mix(eaves, sill, p - 2);
    return {-wall(y), y};
}
[[nodiscard]] inline glm::vec3 hull(float x, float p, float offset = 0) {
    constexpr float e = .004f;
    const auto r = rim(p);
    const auto t = glm::normalize(rim((std::min)(p + e, 3.f)) - rim((std::max)(p - e, 0.f)));
    return {x, r.y - offset * t.x, r.x + offset * t.y};
}

// The bullet nose tapers the same section. turn is 0 where it meets the
// straight body and noseTip at the headlamp.
inline constexpr float noseStart = -11.2f, noseLength = 2.668f, noseTip = .95f * pi / 2;

[[nodiscard]] inline glm::vec3 nose(float turn, float p, float offset = 0) {
    constexpr float e = .004f;
    const auto sample = [](float t, float q) {
        t = std::clamp(t, 0.f, noseTip);
        const auto r = rim(std::clamp(q, 0.f, 3.f));
        const float s = std::pow(std::cos(t), .8f);
        return glm::vec3(noseStart - noseLength * std::sin(t), sill + (r.y - sill) * (.42f + .58f * s),
                         r.x * s);
    };
    const auto point = sample(turn, p);
    if (offset == 0)
        return point;
    const auto u = sample(turn - e, p) - sample(turn + e, p), v = sample(turn, p + e) - sample(turn, p - e);
    return point + offset * glm::normalize(glm::cross(u, v));
}

// Closes a section with a flat end. facing is -1 toward the locomotive and 1
// toward the tail.
template <class Point> void cap(Kit& k, Finish f, float facing, const Point& point) {
    constexpr unsigned steps = 24;
    render::Geometry g;
    const auto vertex = [&](glm::vec3 p) {
        render::primitive::vertex(g, p, {facing, 0, 0}, {p.z, -p.y}, {0, 0, -facing});
    };
    vertex(.5f * (point(.5f) + point(2.5f)));
    for (unsigned i = 0; i <= steps; ++i)
        vertex(point(3 * float(i) / float(steps)));
    for (unsigned i = 0; i <= steps; ++i) {
        const unsigned a = 1 + i, c = 1 + (i + 1) % (steps + 1);
        g.indices.push_back(0);
        g.indices.push_back(facing < 0 ? a : c);
        g.indices.push_back(facing < 0 ? c : a);
    }
    k.push(f, g);
}

// Horizontal trim on the straight wall. proud is its projection.
inline void rail(Kit& k, Finish f, float x0, float x1, float y, float height, float proud) {
    k.box(f, {.5f * (x0 + x1), y, side + .5f * proud - .01f}, {x1 - x0, height, proud + .02f});
}
// The same line continued around the nose.
inline void whisker(Kit& k, Finish f, float turn0, float turn1, float y, float height, float proud) {
    skin(k, f, 14, 1, [&](float u, float v) {
        return nose(glm::mix(turn1, turn0, u), along(y + height * (v - .5f)), proud);
    });
}

// Openings. The corner radii are separate so windows can have arched heads.
struct Opening {
    float x, y0, y1, width, top, bottom;
};
inline constexpr unsigned topSteps = 7, bottomSteps = 3;

// Counterclockwise from the middle of the lower edge. The last point repeats
// the first. grow moves the outline outward.
[[nodiscard]] inline std::vector<glm::vec2> contour(const Opening& o, float grow = 0) {
    const float half = .5f * o.width, limit = .96f * (std::min)(half, .5f * (o.y1 - o.y0));
    const float top = (std::min)(o.top, limit), bottom = (std::min)(o.bottom, limit);
    std::vector<glm::vec2> points;
    points.reserve(2 * (topSteps + bottomSteps) + 6);
    points.push_back({o.x, o.y0 - grow});
    const auto corner = [&](float hand, float y, float radius, float from, unsigned steps) {
        const glm::vec2 centre(o.x + hand * (half - radius), y);
        for (unsigned i = 0; i <= steps; ++i) {
            const float a = from + .5f * pi * float(i) / float(steps);
            points.push_back(centre + (radius + grow) * glm::vec2(std::cos(a), std::sin(a)));
        }
    };
    corner(1, o.y0 + bottom, bottom, -.5f * pi, bottomSteps);
    corner(1, o.y1 - top, top, 0, topSteps);
    corner(-1, o.y1 - top, top, .5f * pi, topSteps);
    corner(-1, o.y0 + bottom, bottom, pi, bottomSteps);
    points.push_back(points.front());
    return points;
}

// One cell of the window band with a real hole through it.
inline void wall(Kit& k, const Opening& o, float x0, float x1) {
    const auto inner = contour(o);
    render::Geometry g;
    const auto vertex = [&](glm::vec2 p) {
        render::primitive::vertex(g, {p, side}, {0, 0, 1}, {p.x, -p.y}, {1, 0, 0});
    };
    for (auto p : {glm::vec2(x1, belt), glm::vec2(x1, header), glm::vec2(x0, header), glm::vec2(x0, belt)})
        vertex(p);
    for (auto p : inner)
        vertex(p);
    const auto triangle = [&](unsigned a, unsigned b, unsigned c) {
        for (unsigned i : {a, b, c})
            g.indices.push_back(i);
    };
    const auto corner = [](unsigned i) -> unsigned {
        constexpr unsigned first = bottomSteps + 2, second = first + topSteps + 1,
                           third = second + topSteps + 1;
        return i < first ? 0u : i < second ? 1u : i < third ? 2u : 3u;
    };
    const auto count = static_cast<unsigned>(inner.size());
    for (unsigned i = 0; i + 1 < count; ++i) {
        const unsigned p = 4 + i, q = p + 1, c = corner(i), d = corner(i + 1);
        triangle(p, c, q);
        if (c != d)
            triangle(c, d, q);
    }
    triangle(4, 3, 0);
    k.push(crimson, g);
}

// Sweeps a section around an opening. Each point holds the outward growth and
// the height above z. Facets keep hard edges so the metal catches light.
inline void surround(Kit& k, Finish f, const Opening& o, float z, std::span<const glm::vec2> section) {
    for (std::size_t s = 0; s + 1 < section.size(); ++s) {
        const std::array outline{contour(o, section[s].x), contour(o, section[s + 1].x)};
        const auto columns = static_cast<unsigned>(outline[0].size() - 1);
        k.push(f, lattice(columns, 1, [&](unsigned i, unsigned j) {
                   return glm::vec3(outline[j][i], z + section[s + j].y);
               }));
    }
}
inline void windowFrame(Kit& k, const Opening& o) {
    constexpr std::array section{glm::vec2(.045f, -.004f), glm::vec2(.036f, .026f), glm::vec2(.004f, .03f),
                                 glm::vec2(-.014f, .012f), glm::vec2(-.014f, -.11f)};
    surround(k, brass, o, side, section);
}

// Deco capitals drawn as mitred strokes with a low waist. Glyph units are one
// cap height. Unsupported characters throw instead of leaving a silent gap.
using Path = std::vector<glm::vec2>;
inline constexpr float stroke = .055f;

inline void arc(Path& path, glm::vec2 centre, glm::vec2 radii, float from, float to, unsigned steps) {
    for (unsigned i = 0; i <= steps; ++i) {
        const float a = glm::radians(glm::mix(from, to, float(i) / float(steps)));
        path.push_back(centre + radii * glm::vec2(std::cos(a), std::sin(a)));
    }
}

template <class Draw> float letter(char c, const Draw& draw) {
    constexpr float lo = stroke, hi = 1 - stroke, waist = .38f;
    const auto line = [&](float x0, float y0, float x1, float y1) {
        draw(Path{glm::vec2(x0, y0), glm::vec2(x1, y1)});
    };
    const auto bowl = [&] {
        Path p{glm::vec2(0, hi), glm::vec2(.2f, hi)};
        arc(p, {.24f, .5f * (hi + waist)}, glm::vec2(.5f * (hi - waist)), 90, -90, 7);
        p.push_back({0, waist});
        draw(p);
    };
    switch (c) {
    case ' ':
        return .3f;
    case 'A':
        draw(Path{glm::vec2(0, 0), glm::vec2(.35f, .88f), glm::vec2(.7f, 0)});
        line(.12f, .26f, .58f, .26f);
        return .7f;
    case 'D': {
        line(0, 0, 0, 1);
        Path p{glm::vec2(0, hi), glm::vec2(.16f, hi)};
        arc(p, {.2f, .5f}, {.42f, .5f - stroke}, 90, -90, 9);
        p.push_back({0, lo});
        draw(p);
        return .62f;
    }
    case 'E':
        line(0, 0, 0, 1);
        line(0, hi, .46f, hi);
        line(0, waist, .38f, waist);
        line(0, lo, .46f, lo);
        return .46f;
    case 'G': {
        Path p;
        arc(p, {.36f, .5f}, {.36f, .5f - stroke}, 48, 328, 11);
        p.push_back({.665f, .42f});
        p.push_back({.4f, .42f});
        draw(p);
        return .68f;
    }
    case 'H':
        line(0, 0, 0, 1);
        line(.6f, 0, .6f, 1);
        line(0, waist, .6f, waist);
        return .6f;
    case 'I':
        line(0, 0, 0, 1);
        return 0;
    case 'L':
        line(0, 0, 0, 1);
        line(0, lo, .42f, lo);
        return .42f;
    case 'M':
        line(0, 0, 0, 1);
        line(.8f, 0, .8f, 1);
        draw(Path{glm::vec2(.02f, .96f), glm::vec2(.4f, .2f), glm::vec2(.78f, .96f)});
        return .8f;
    case 'N':
        line(0, 0, 0, 1);
        line(.62f, 0, .62f, 1);
        line(.02f, .96f, .6f, .04f);
        return .62f;
    case 'P':
    case 'R':
        line(0, 0, 0, 1);
        bowl();
        if (c == 'R')
            line(.24f, waist, .5f, 0);
        return .52f;
    case 'S': {
        Path p;
        arc(p, {.25f, .7225f}, {.24f, .2225f}, 30, 262, 8);
        arc(p, {.25f, .2775f}, {.24f, .2225f}, 82, -150, 8);
        draw(p);
        return .5f;
    }
    case 'T':
        line(0, hi, .56f, hi);
        line(.28f, 0, .28f, 1);
        return .56f;
    case 'X':
        line(0, 0, .56f, 1);
        line(0, 1, .56f, 0);
        return .56f;
    default:
        throw std::invalid_argument(std::string("The Night Meridian lettering has no drawing for ") + c);
    }
}

// Centred raised lettering. Returns its width.
inline float letters(Kit& k, Finish f, std::string_view text, glm::vec3 baseline, float height,
                     float tracking = .3f, float depth = .016f) {
    if (text.empty())
        return 0;
    float width = -tracking;
    for (char c : text)
        width += letter(c, [](const Path&) {}) + tracking;
    render::Geometry g;
    float pen = -.5f * width;
    const auto draw = [&](const Path& path) {
        const auto left = [&](std::size_t i) { // Unit left normal of segment i.
            const auto d = glm::normalize(path[i + 1] - path[i]);
            return glm::vec2(-d.y, d.x);
        };
        const auto segments = path.size() - 1;
        const auto corner = [&](std::size_t i, float hand, float z) {
            const auto a = left(i ? i - 1 : 0), b = left((std::min)(i, segments - 1));
            const auto m = glm::normalize(a + b);
            const float miter = (std::min)(2.5f, 1 / (std::max)(glm::dot(m, b), .1f));
            const auto p = path[i] + hand * stroke * miter * m;
            return baseline + glm::vec3(height * (pen + p.x), height * p.y, z);
        };
        const auto quad = [&](const std::array<glm::vec3, 4>& p, glm::vec3 normal, glm::vec3 tangent) {
            const auto first = static_cast<std::uint32_t>(g.vertices.size());
            for (const auto& q : p)
                render::primitive::vertex(g, q, normal, {q.x, -q.y}, tangent);
            for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                g.indices.push_back(first + i);
        };
        for (std::size_t i = 0; i < segments; ++i) {
            const glm::vec3 n(left(i), 0), d(n.y, -n.x, 0);
            const auto l0 = corner(i, 1, depth), l1 = corner(i + 1, 1, depth);
            const auto r0 = corner(i, -1, depth), r1 = corner(i + 1, -1, depth);
            const glm::vec3 back(0, 0, -depth);
            quad({r0, r1, l1, l0}, {0, 0, 1}, {1, 0, 0});
            quad({l0, l1, l1 + back, l0 + back}, n, d);
            quad({r0 + back, r1 + back, r1, r0}, -n, d);
        }
    };
    for (char c : text)
        pen += letter(c, draw) + tracking;
    k.push(f, g);
    return width * height;
}

// The line's emblem, a crescent moon and star inside a rayed meridian ring.
inline void roundel(Kit& k, const glm::mat4& placement, float r) {
    k.add(roof, render::cylinder(r, r, .024f, 28), placement * at({0, 0, .012f}) * turnX(pi / 2));
    k.add(brass, render::torus(.95f * r, .07f * r, 28, 4), placement * at({0, 0, .024f}));
    k.add(brass, render::torus(.62f * r, .022f * r, 24, 3), placement * at({0, 0, .025f}));
    for (unsigned i = 0; i < 16; ++i) {
        const float size = i % 4 == 0 ? .05f : .028f;
        k.add(gilt, render::box(.2f * r, size * r, .008f),
              placement * turnZ(pi * float(i) / 8) * at({.77f * r, 0, .026f}));
    }

    render::Geometry g;
    const auto vertex = [&](glm::vec2 p) {
        render::primitive::vertex(g, {p, .031f}, {0, 0, 1}, {p.x, -p.y}, {1, 0, 0});
    };
    const auto triangle = [&](unsigned a, unsigned b, unsigned c) {
        for (unsigned i : {a, b, c})
            g.indices.push_back(i);
    };
    // Both arcs meet at the horns. The inner circle passes through -.35 a.
    constexpr unsigned steps = 20;
    const float a = .5f * r, horn = glm::radians(50.f);
    const glm::vec2 tip(a * std::cos(horn), a * std::sin(horn));
    const float cx = .8775f * a * a / (2 * tip.x + .7f * a), inner = cx + .35f * a;
    const float start = std::atan2(tip.y, tip.x - cx);
    for (unsigned i = 0; i <= steps; ++i) {
        const float t = float(i) / float(steps);
        const float u = glm::mix(horn, 2 * pi - horn, t), v = glm::mix(start, 2 * pi - start, t);
        vertex(a * glm::vec2(std::cos(u), std::sin(u)));
        vertex(glm::vec2(cx, 0) + inner * glm::vec2(std::cos(v), std::sin(v)));
    }
    for (unsigned i = 0; i < steps; ++i) {
        const unsigned o = 2 * i;
        if (i + 1 < steps)
            triangle(o, o + 2, o + 3);
        if (i > 0)
            triangle(o, o + 3, o + 1);
    }
    const auto centre = static_cast<unsigned>(g.vertices.size());
    const glm::vec2 star(.2f * r, 0);
    vertex(star);
    for (unsigned i = 0; i < 8; ++i) {
        const float angle = pi * float(i) / 4, reach = (i % 2 ? .06f : .21f) * r;
        vertex(star + reach * glm::vec2(std::cos(angle), std::sin(angle)));
    }
    for (unsigned i = 0; i < 8; ++i)
        triangle(centre, centre + 1 + i, centre + 1 + (i + 1) % 8);
    k.add(gilt, std::move(g), placement);
}

// A pleated curtain from its fixed edge to its free edge, gathered by a tie.
inline void curtain(Kit& k, float fixed, float free, float y0, float y1, float gather) {
    skin(k, velvet, 12, 3, [&](float u, float v) {
        const float d = (v - .3f) / .24f, edge = glm::mix(fixed, free, 1 - gather * std::exp(-d * d));
        const float x = glm::mix((std::min)(fixed, edge), (std::max)(fixed, edge), u);
        return glm::vec3(x, glm::mix(y0, y1, v), .945f + .018f * std::sin(6 * pi * u));
    });
}

inline void blind(Kit& k, float x, float width, float y0, float y1) {
    k.add(shade, render::plane(width, y1 - y0), at({x, .5f * (y0 + y1), .975f}));
    k.box(walnut, {x, y0 + .07f, .978f}, {width, .012f, .004f});
    k.box(brass, {x, y0, .978f}, {width, .022f, .016f});
    k.add(brass, render::sphere(.016f, 8, 4), at({x, y0 - .045f, .978f}));
}

inline void tableLamp(Kit& k, float x) {
    k.box(walnut, {x, 1.1f, .72f}, {.5f, .03f, .34f});
    k.box(ivory, {x, 1.12f, .72f}, {.44f, .012f, .345f});
    k.add(brass, render::cylinder(.012f, .03f, .17f, 8), at({x, 1.21f, .74f}));
    k.add(glow, render::cylinder(.055f, .115f, .13f, 12), at({x, 1.35f, .74f}));
}

// A traveller in a brimmed hat, seen as a dark shape against the lit wall.
inline void passenger(Kit& k, float x) {
    k.add(walnut, render::sphere(1, 10, 6), at({x, 1.16f, .5f}) * scaled({.2f, .3f, .13f}));
    k.add(walnut, render::sphere(.085f, 10, 6), at({x, 1.54f, .52f}) * scaled({.9f, 1.15f, 1}));
    k.add(walnut, render::cylinder(.15f, .15f, .014f, 14), at({x, 1.605f, .52f}) * turnZ(.08f));
    k.add(walnut, render::cylinder(.075f, .09f, .09f, 12), at({x, 1.65f, .52f}) * turnZ(.08f));
}

// The lit rooms behind a run of openings.
inline void rooms(Kit& k, float x0, float x1) {
    const float x = .5f * (x0 + x1), length = x1 - x0;
    k.add(panel, render::plane(length, header - belt + .02f), at({x, .5f * (belt + header), .15f}));
    k.add(panel, render::plane(length, .94f), at({x, header, .62f}) * turnX(pi / 2));
    k.add(walnut, render::plane(length, .94f), at({x, belt + .01f, .62f}) * turnX(-pi / 2));
    k.box(walnut, {x, 1.12f, .17f}, {length, .28f, .03f});
    k.box(brass, {x, 1.27f, .18f}, {length, .022f, .04f});
    k.box(brass, {x, 1.94f, .26f}, {length, .018f, .16f});
}
inline void partition(Kit& k, float x) {
    k.box(walnut, {x, .5f * (belt + header), .56f}, {.045f, header - belt, .78f});
}
inline void ceilingLamp(Kit& k, float x) {
    k.add(brass, render::cylinder(.1f, .07f, .03f, 8), at({x, 2.08f, .5f}));
    k.add(glow, render::sphere(1, 8, 4), at({x, 2.03f, .5f}) * scaled({.085f, .06f, .085f}));
}

// Stepped brass reeds and an ivory lozenge on the pier between two windows.
inline void reeds(Kit& k, float x) {
    for (int i = -1; i <= 1; ++i) {
        const float height = i == 0 ? .96f : .8f;
        k.box(brass, {x + .05f * float(i), 1.04f + .5f * height, side + .004f}, {.016f, height, .028f});
    }
    k.add(ivory, render::octahedron(1), at({x, 1.5f, side + .016f}) * scaled({.05f, .1f, .02f}));
}

// A passenger door with a porthole head, handrails, lamp and steps.
inline void door(Kit& k, float x0, float x1) {
    const float x = .5f * (x0 + x1);
    const Opening window{x, 1.2f, 1.98f, .4f, .2f, .06f};
    const Opening leaf{x, .36f, 2.06f, .72f, .16f, .05f};
    wall(k, window, x0, x1);
    windowFrame(k, window);
    constexpr std::array section{glm::vec2(.018f, -.03f), glm::vec2(.013f, .014f), glm::vec2(-.013f, .014f),
                                 glm::vec2(-.018f, -.03f)};
    surround(k, brass, leaf, side, section);
    curtain(k, x - .24f, x + .06f, 1.1f, 2.06f, .5f);
    ceilingLamp(k, x);
    for (float hand : {-1.f, 1.f}) {
        const float rx = x + .43f * hand;
        k.add(brass, render::cylinder(.013f, .013f, 1.02f, 8), at({rx, 1.2f, 1.145f}));
        for (float y : {.74f, 1.66f})
            k.box(brass, {rx, y, 1.12f}, {.022f, .022f, .05f});
    }
    k.box(brass, {x + .26f, 1.06f, side + .012f}, {.05f, .13f, .02f});
    k.box(brass, {x + .23f, 1.08f, side + .04f}, {.12f, .022f, .02f});
    // The lamp hangs under the header beside the arched leaf.
    k.box(brass, {x - .43f, 1.97f, side + .012f}, {.06f, .09f, .03f});
    k.add(glow, render::sphere(.038f, 10, 6), at({x - .43f, 1.9f, 1.12f}));
    k.box(chassis, {x, .07f, .97f}, {.66f, .03f, .3f});
    k.box(chassis, {x, -.15f, 1.f}, {.66f, .03f, .28f});
    for (float hand : {-1.f, 1.f})
        k.box(chassis, {x + .32f * hand, -.02f, .98f}, {.025f, .3f, .24f});
    k.box(brass, {x, -.135f, 1.135f}, {.66f, .018f, .016f});
}

// A wheel tread is .34 m in radius, so it rests on the rail at y = -.38.
inline constexpr float railTop = -.38f, wheelRadius = .34f, axleHeight = railTop + wheelRadius;

inline void bogie(Kit& k, float centre, std::span<const float> axles) {
    float reach = 0;
    for (float offset : axles) {
        reach = (std::max)(reach, std::abs(offset));
        const float x = centre + offset;
        // Segment counts are multiples of four, which puts a vertex on the rail.
        k.add(chassis, render::cylinder(wheelRadius, wheelRadius, .1f, 24),
              at({x, axleHeight, .72f}) * turnX(pi / 2));
        k.add(roof, render::torus(.285f, .02f, 20, 4), at({x, axleHeight, .77f}));
        k.add(brass, render::cylinder(.06f, .085f, .05f, 12), at({x, axleHeight, .79f}) * turnX(pi / 2));
        k.add(chassis, render::cylinder(wheelRadius, wheelRadius, .1f, 16),
              at({x, axleHeight, -.72f}) * turnX(pi / 2));
        k.add(chassis, render::cylinder(.06f, .06f, 1.4f, 8), at({x, axleHeight, 0}) * turnX(pi / 2));
        k.box(roof, {x, axleHeight, .88f}, {.2f, .2f, .12f});
        k.add(brass, render::cylinder(.055f, .07f, .03f, 12), at({x, axleHeight, .95f}) * turnX(pi / 2));
        for (unsigned i = 0; i < 2; ++i)
            k.add(roof, render::torus(.055f, .013f, 8, 3),
                  at({x, .085f + .032f * float(i), .88f}) * turnX(pi / 2));
    }
    const float length = 2 * reach + .5f;
    k.box(chassis, {centre, .06f, .86f}, {length, .05f, .1f});
    k.box(chassis, {centre, -.1f, .86f}, {2 * reach, .07f, .06f});
    k.box(chassis, {centre, 0, 0}, {.34f, .2f, 1.6f});
    for (float hand : {-1.f, 1.f})
        k.box(chassis, {centre + hand * .5f * (length - .05f), -.02f, .84f}, {.05f, .16f, .12f});
}

inline void tank(Kit& k, float x, float length) {
    k.add(chassis, render::capsule(.15f, length, 14, 3), at({x, -.06f, .74f}) * turnZ(pi / 2));
    for (float hand : {-1.f, 1.f})
        k.add(brass, render::torus(.152f, .012f, 16, 4),
              at({x + .32f * length * hand, -.06f, .74f}) * turnY(pi / 2));
}
inline void batteryBox(Kit& k, float x) {
    k.box(chassis, {x, -.04f, .78f}, {.9f, .28f, .36f});
    for (float dx : {-.225f, .225f}) {
        k.box(roof, {x + dx, -.04f, .965f}, {.4f, .22f, .016f});
        k.box(brass, {x + dx, .02f, .98f}, {.08f, .025f, .02f});
    }
}

// Everything the locomotive and the coaches share along the straight body.
inline void shell(Kit& k, float x0, float x1) {
    const float x = .5f * (x0 + x1), length = x1 - x0;
    const auto strip = [&](Finish f, unsigned rows, float p0, float p1) {
        skin(k, f, 1, rows, [&](float u, float v) { return hull(glm::mix(x0, x1, u), glm::mix(p0, p1, v)); });
    };
    strip(crimson, 8, 0, along(belt));
    strip(crimson, 1, along(header), 1);
    strip(roof, 16, 1, 2);
    strip(crimson, 4, 2, 3);
    k.box(chassis, {x, .13f, 0}, {length - .02f, .05f, 1.98f});

    // The belt and header mouldings also cover the seams of the window cells.
    rail(k, brass, x0, x1, belt, .05f, .035f);
    rail(k, brass, x0, x1, header, .035f, .03f);
    rail(k, brass, x0, x1, eaves, .04f, .05f);
    rail(k, ivory, x0, x1, .85f, .04f, .012f);
    rail(k, ivory, x0, x1, .79f, .016f, .012f);
    rail(k, ivory, x0, x1, .52f, .022f, .012f);

    const auto ribs = static_cast<unsigned>(length / 1.4f);
    for (unsigned i = 1; i < ribs; ++i) {
        const float rx = glm::mix(x0, x1, float(i) / float(ribs));
        skin(k, roof, 1, 14, [&](float u, float v) { return hull(rx + .06f * (u - .5f), 1 + v, .014f); });
    }
    for (float t : {.22f, .5f, .78f}) {
        const float vx = glm::mix(x0, x1, t);
        k.add(brass, render::cylinder(.03f, .04f, .06f, 8), at({vx, 2.865f, .4f}));
        k.add(roof, render::capsule(.05f, .26f, 8, 2), at({vx, 2.925f, .4f}) * turnZ(pi / 2));
    }
}

// A flat end wall with a brass edge hoop.
inline void endWall(Kit& k, float x, float facing) {
    cap(k, crimson, facing, [&](float p) { return hull(x, p); });
    skin(k, brass, 1, 24,
         [&](float u, float v) { return hull(x - facing * .025f + .05f * (u - .5f), 3 * v, .018f); });
}

inline void nameBoard(Kit& k, float x) {
    const float half = .5f * letters(k, gilt, "NIGHT MERIDIAN", {x, 2.15f, side}, .165f);
    for (float hand : {-1.f, 1.f})
        for (int i = 0; i < 3; ++i) {
            const float length = 1.05f - .28f * float(i), y = 2.295f - .0625f * float(i);
            k.box(gilt, {x + hand * (half + .17f + .5f * length), y, side + .004f}, {length, .014f, .02f});
        }
}

inline constexpr unsigned bays = 6;
inline constexpr float doorCell = .98f;

inline void coach(Kit& k, float x0, float x1, std::string_view title, unsigned seed) {
    const float centre = .5f * (x0 + x1), first = x0 + doorCell,
                pitch = (x1 - x0 - 2 * doorCell) / float(bays);
    shell(k, x0, x1);
    endWall(k, x0, -1);
    endWall(k, x1, 1);
    rooms(k, x0 + .03f, x1 - .03f);
    partition(k, x0 + .05f);
    partition(k, x1 - .05f);
    door(k, x0, first);
    door(k, x1 - doorCell, x1);

    for (unsigned i = 0; i <= bays; ++i) {
        const float x = first + pitch * float(i);
        reeds(k, x);
        if (i % 2 == 0)
            partition(k, x);
    }
    for (unsigned i = 0; i < bays; ++i) {
        const float left = first + pitch * float(i), x = left + .5f * pitch;
        const Opening window{x, 1.07f, 2.02f, .8f, .28f, .07f};
        wall(k, window, left, left + pitch);
        windowFrame(k, window);
        const unsigned variant = (i * 2 + seed) % 5;
        // Curtains nearly meet in one room. The others are tied back.
        const float open = variant == 3 ? .025f : .16f, gather = variant == 3 ? .1f : .62f;
        for (float hand : {-1.f, 1.f})
            curtain(k, x + .44f * hand, x + open * hand, 1.02f, 2.07f, gather);
        ceilingLamp(k, x);
        if (variant == 0 || variant == 2)
            tableLamp(k, variant == 2 ? x + .16f : x);
        if (variant == 1 || variant == 2)
            passenger(k, x - .13f);
        if (variant == 1)
            blind(k, x, .86f, 1.74f, 2.07f);
        if (variant == 4)
            blind(k, x, .86f, 1.3f, 2.07f);
        // Framed prints catch the light on the far wall.
        k.box(brass, {x + .2f, 1.58f, .165f}, {.3f, .38f, .02f});
        k.box(walnut, {x + .2f, 1.58f, .175f}, {.25f, .33f, .02f});
        k.box(shade, {x + .2f, 1.53f, .18f}, {.16f, .12f, .02f});
    }

    nameBoard(k, centre);
    roundel(k, at({centre, .71f, side}), .2f);
    for (float hand : {-1.f, 1.f})
        letters(k, gilt, title, {centre + 2.25f * hand, .6f, side}, .11f, .4f, .012f);
    constexpr std::array axles{-.56f, .56f};
    bogie(k, centre - 2.75f, axles);
    bogie(k, centre + 2.75f, axles);
    tank(k, centre - .75f, 1.1f);
    batteryBox(k, centre + .95f);
}

// Pleats between two end walls. Every fold keeps a hard crease.
inline void vestibule(Kit& k, float x0, float x1) {
    constexpr unsigned folds = 10;
    const auto point = [](float x, float p, float scale) {
        const auto r = rim(p);
        return glm::vec3(x, 1.45f + (r.y - 1.45f) * scale, r.x * scale);
    };
    for (unsigned i = 0; i < folds; ++i) {
        const float a = glm::mix(x0, x1, float(i) / folds), c = glm::mix(x0, x1, float(i + 1) / folds);
        const float from = i % 2 ? .94f : .86f, to = i % 2 ? .86f : .94f;
        skin(k, bellows, 1, 24,
             [&](float u, float v) { return point(glm::mix(a, c, u), 3 * v, glm::mix(from, to, u)); });
    }
    k.box(chassis, {.5f * (x0 + x1), -.02f, 0}, {x1 - x0 + .2f, .1f, .24f});
    k.box(brass, {.5f * (x0 + x1), .2f, .99f}, {x1 - x0, .03f, .05f});
}

inline void locomotive(Kit& k, float tail) {
    shell(k, noseStart, tail);
    endWall(k, tail, 1);
    rooms(k, noseStart + .03f, tail - .03f);
    partition(k, noseStart + .05f);
    partition(k, tail - .05f);
    door(k, tail - doorCell, tail);

    // Cab, then three engine room portholes.
    const float cabEnd = -9.65f, engineEnd = tail - doorCell, pitch = (engineEnd - cabEnd) / 3;
    const Opening cab{.5f * (noseStart + cabEnd), 1.2f, 2.f, 1.06f, .2f, .1f};
    wall(k, cab, noseStart, cabEnd);
    windowFrame(k, cab);
    passenger(k, cab.x + .12f);
    ceilingLamp(k, cab.x - .2f);
    k.box(walnut, {cab.x - .36f, 1.2f, .7f}, {.3f, .3f, .4f});
    k.add(glow, render::sphere(.03f, 8, 5), at({cab.x - .36f, 1.38f, .84f}));
    for (unsigned i = 0; i < 3; ++i) {
        const float left = cabEnd + pitch * float(i), x = left + .5f * pitch;
        const Opening port{x, 1.22f, 1.86f, .64f, .32f, .32f};
        wall(k, port, left, left + pitch);
        windowFrame(k, port);
        reeds(k, left);
        ceilingLamp(k, x + .1f);
        for (float dx : {-.2f, -.06f, .08f})
            k.add(brass, render::cylinder(.035f, .035f, 1.05f, 8), at({x + dx, 1.52f, .55f}));
        k.add(walnut, render::cylinder(.17f, .17f, .9f, 12), at({x, 1.2f, .7f}) * turnZ(pi / 2));
        k.add(ivory, render::cylinder(.07f, .07f, .03f, 14), at({x + .16f, 1.56f, .62f}) * turnX(pi / 2));
        k.add(brass, render::torus(.07f, .012f, 14, 4), at({x + .16f, 1.56f, .636f}));
    }
    reeds(k, cabEnd + 3 * pitch);

    // The nose keeps the carriage section, so every line runs into it.
    const auto nosePatch = [&](Finish f, unsigned rows, float p0, float p1) {
        skin(k, f, 14, rows, [&](float u, float v) { return nose(noseTip * (1 - u), glm::mix(p0, p1, v)); });
    };
    nosePatch(crimson, 10, 0, 1);
    nosePatch(roof, 12, 1, 2);
    nosePatch(crimson, 5, 2, 3);
    cap(k, crimson, -1, [](float p) { return nose(noseTip, p); });
    whisker(k, brass, 0, noseTip, belt, .05f, .035f);
    whisker(k, brass, 0, noseTip, eaves - .01f, .04f, .03f);
    whisker(k, ivory, 0, noseTip, .85f, .04f, .012f);
    whisker(k, ivory, 0, noseTip, .79f, .016f, .012f);
    whisker(k, ivory, 0, noseTip, .52f, .022f, .012f);
    for (int i = 0; i < 4; ++i)
        whisker(k, brass, .3f + .16f * float(i), noseTip, 1.12f + .085f * float(i), .024f, .02f);

    // Wraparound windscreen in two lit panes with a brass surround.
    const auto glaze = [&](Finish f, float turn0, float turn1, float y0, float y1, float proud) {
        skin(k, f, 6, 3, [&](float u, float v) {
            return nose(glm::mix(turn1, turn0, u), glm::mix(along(y0), along(y1), v), proud);
        });
    };
    glaze(brass, .24f, 1.06f, 1.5f, 2.12f, .014f);
    glaze(panel, .28f, .62f, 1.55f, 2.07f, .026f);
    glaze(panel, .67f, 1.02f, 1.55f, 2.07f, .026f);

    // Dorsal fin, horns and the main headlamp.
    skin(k, brass, 14, 2, [](float u, float v) { return nose(noseTip * (1 - u), 1.47f + .06f * v, .04f); });
    k.box(brass, {.5f * (noseStart + tail), 2.91f, 0}, {tail - noseStart, .06f, .1f});
    for (float z : {.3f, .5f})
        k.add(brass, render::cylinder(.05f, .016f, .34f, 12), at({-10.75f, 2.925f, z}) * turnZ(pi / 2));
    k.add(brass, render::cylinder(.2f, .13f, .22f, 24), at({-13.83f, 1.02f, 0}) * turnZ(pi / 2));
    k.add(brass, render::torus(.185f, .022f, 28, 6), at({-13.94f, 1.02f, 0}) * turnY(pi / 2));
    k.add(headlight, render::sphere(1, 20, 10), at({-13.935f, 1.02f, 0}) * scaled({.055f, .165f, .165f}));
    // A lower lamp sits in a teardrop pod on each flank.
    for (float hand : {1.f, -1.f}) {
        auto p = nose(.95f, along(.68f), .02f);
        p.z *= hand;
        k.add(brass, render::sphere(1, 16, 8), at(p) * scaled({.2f, .105f, .105f}));
        k.add(headlight, render::sphere(1, 14, 7),
              at(p + glm::vec3(-.12f, 0, .02f * hand)) * scaled({.085f, .084f, .084f}));
    }

    // Pilot below the sill, set ahead of the leading wheel.
    const auto pilot = [&](Finish f, float v0, float v1, float proud) {
        skin(k, f, 10, 1, [&](float u, float v) {
            const auto top = nose(glm::mix(noseTip, .63f, u), 0, proud);
            const auto base = glm::vec3(top.x, -.26f, .9f * top.z);
            return glm::mix(base, top, glm::mix(v0, v1, v));
        });
    };
    pilot(chassis, 0, 1, 0);
    pilot(brass, .62f, .7f, .014f);
    pilot(brass, .3f, .38f, .014f);
    k.box(chassis, {-13.85f, -.05f, 0}, {.06f, .4f, .26f});
    k.box(brass, {-13.92f, -.04f, 0}, {.1f, .08f, .1f});

    const float middle = .5f * (cabEnd + tail);
    nameBoard(k, middle);
    roundel(k, at({middle, .71f, side}), .2f);
    letters(k, gilt, "EXPRESS", {-10.3f, .6f, side}, .12f, .4f, .012f);
    constexpr std::array axles{-.8f, 0.f, .8f};
    bogie(k, -11.6f, axles);
    bogie(k, -6.85f, axles);
    tank(k, -9.2f, 1.6f);
}

inline void tailEnd(Kit& k, float x) {
    roundel(k, at({x, 1.6f, 0}) * turnY(pi / 2), .34f);
    for (float z : {-.78f, .78f}) {
        k.add(brass, render::torus(.085f, .016f, 18, 5), at({x + .006f, .74f, z}) * turnY(pi / 2));
        k.add(tailRed, render::sphere(1, 12, 6), at({x, .74f, z}) * scaled({.036f, .08f, .08f}));
    }
}

// Adds the complete train and returns its root node. In the root's frame the
// train spans about x -14 to 14, the rails are at y = -.38, the platform side
// faces -Z and the nose points along +X. Invalid geometry throws
// std::invalid_argument before the builder accepts it.
[[nodiscard]] inline std::uint32_t build(props::Builder& b) {
    Kit k;
    constexpr float coachEnd = 4.52f, gap = .4f, tail = 13.96f;
    locomotive(k, -coachEnd - gap);
    vestibule(k, -coachEnd - gap, -coachEnd);
    coach(k, -coachEnd, coachEnd, "DINER", 0);
    vestibule(k, coachEnd, coachEnd + gap);
    coach(k, coachEnd + gap, tail, "SLEEPER", 3);
    tailEnd(k, tail);
    return k.bake(b, "Night Meridian express").index();
}
} // namespace shift::express
