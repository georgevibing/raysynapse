// SPDX-License-Identifier: MIT
// Tidal Relay art. Every mesh, texture and material is generated here from
// code. CPU only, so the tests can build the same scene without a GPU.
#pragma once

#include "../game/font.hpp"
#include "manta.hpp"
#include "rules.hpp"

#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>

#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace tidal::art {
using namespace engine::render;
using glm::mat4;
using glm::vec3;
using glm::vec4;

inline constexpr float seabed = -.6f;
inline constexpr std::size_t moteCount = 420, fishCount = 40;

// sRGB hex to the linear colours used by materials, vertices and tints.
inline vec3 rgb(std::uint32_t hex) {
    const auto channel = [&](unsigned shift) {
        const float v = float((hex >> shift) & 255u) / 255.f;
        return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    };
    return {channel(16), channel(8), channel(0)};
}
struct Palette {
    vec3 coral = rgb(0xFF6650), orange = rgb(0xFF9A36), cream = rgb(0xFFF0D2), turquoise = rgb(0x1FC9BD),
         deep = rgb(0x0B5866), navy = rgb(0x102C3C), plum = rgb(0x57307F), pink = rgb(0xFF8DA6),
         yellow = rgb(0xFFD25A), rock = rgb(0x4C7480), moss = rgb(0x3FB08F);
};
inline const Palette& palette() {
    static const Palette p;
    return p;
}

struct Dice {
    std::uint32_t state;
    float operator()(float low, float high) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return low + (high - low) * (float(state >> 8) * (1.f / 16777216.f));
    }
};

inline float lattice(int x, int y, int z) {
    auto h = std::uint32_t(x) * 374761393u + std::uint32_t(y) * 668265263u + std::uint32_t(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xFFFFu) / 65535.f;
}
// Value noise in [0, 1]. A positive period wraps x and y for tiling textures.
inline float noise(vec3 p, int period = 0) {
    const auto cell = glm::floor(p);
    auto f = p - cell;
    f = f * f * (3.f - 2.f * f);
    const int x = int(cell.x), y = int(cell.y), z = int(cell.z);
    const auto wrap = [&](int v) { return period > 0 ? ((v % period) + period) % period : v; };
    const auto at = [&](int i, int j, int k) { return lattice(wrap(x + i), wrap(y + j), z + k); };
    const auto row = [&](int j, int k) { return glm::mix(at(0, j, k), at(1, j, k), f.x); };
    return glm::mix(glm::mix(row(0, 0), row(1, 0), f.y), glm::mix(row(0, 1), row(1, 1), f.y), f.z);
}
inline float fbm(vec3 p, int period = 0) {
    float sum = 0, gain = .5333f;
    for (int i = 0; i < 4; ++i) {
        sum += gain * noise(p, period);
        p = p * 2.f + vec3(0, 0, 17.3f);
        period *= 2;
        gain *= .5f;
    }
    return std::clamp(sum, 0.f, 1.f);
}

// Area-weighted normals shared by coincident positions, so displaced shapes
// stay smooth across UV seams and poles. Collapsed pole faces add nothing.
inline void smooth(Geometry& g) {
    using Key = std::tuple<int, int, int>;
    const auto key = [](vec3 p) {
        return Key{int(std::lround(p.x * 4096)), int(std::lround(p.y * 4096)), int(std::lround(p.z * 4096))};
    };
    std::map<Key, vec3> sums;
    for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
        const vec3 a = g.vertices[g.indices[i]].position, b = g.vertices[g.indices[i + 1]].position,
                   c = g.vertices[g.indices[i + 2]].position;
        const auto n = glm::cross(b - a, c - a) * 1000.f;
        for (const auto& p : {a, b, c})
            sums.try_emplace(key(p), vec3(0)).first->second += n;
    }
    for (auto& v : g.vertices) {
        const auto found = sums.find(key(v.position));
        const auto n = found == sums.end() ? vec3(0) : found->second;
        const float size = glm::length(n);
        v.normal = size > 1e-9f ? n / size : vec3(0, 1, 0);
    }
}
// Restores an orthonormal tangent after any normal edit.
inline void orthogonal(Geometry& g) {
    for (auto& v : g.vertices) {
        auto t = vec3(v.tangent) - v.normal * glm::dot(vec3(v.tangent), v.normal);
        if (!(glm::dot(t, t) > 1e-4f)) {
            const auto axis = std::abs(v.normal.x) < .8f ? vec3(1, 0, 0) : vec3(0, 0, 1);
            t = axis - v.normal * glm::dot(axis, v.normal);
        }
        v.tangent = vec4(glm::normalize(t), v.tangent.w < 0 ? -1.f : 1.f);
    }
}

template <class F> Geometry displaced(Geometry g, F&& edit) {
    for (auto& v : g.vertices)
        edit(v);
    smooth(g);
    orthogonal(g);
    return g;
}
inline void append(Geometry& out, const Geometry& part, const mat4& m = mat4(1), vec3 tint = vec3(1)) {
    const auto base = std::uint32_t(out.vertices.size());
    const auto turn = glm::transpose(glm::inverse(glm::mat3(m)));
    Geometry moved = part;
    for (auto& v : moved.vertices) {
        v.position = vec3(m * vec4(v.position, 1));
        v.normal = glm::normalize(turn * v.normal);
        v.tangent = vec4(glm::mat3(m) * vec3(v.tangent), v.tangent.w);
        v.color = vec4(glm::clamp(vec3(v.color) * tint, vec3(0), vec3(1)), v.color.w);
    }
    orthogonal(moved);
    out.vertices.insert(out.vertices.end(), moved.vertices.begin(), moved.vertices.end());
    for (const auto i : moved.indices)
        out.indices.push_back(base + i);
}
inline mat4 at(vec3 p) {
    return glm::translate(mat4(1), p);
}
inline mat4 at(vec3 p, vec3 scale) {
    return glm::scale(at(p), scale);
}
inline mat4 turned(vec3 p, float angle, vec3 axis) {
    return glm::rotate(at(p), angle, axis);
}

// Profile points are (radius, height) from the top down on the outside. Walk
// up the inside first for an open cup.
template <class Tint>
Geometry lathe(const std::vector<glm::vec2>& profile, unsigned segments, Tint&& tint) {
    Geometry g;
    const auto rows = profile.size();
    for (std::size_t j = 0; j < rows; ++j)
        for (unsigned i = 0; i <= segments; ++i) {
            const float u = float(i) / float(segments), angle = 2 * pi * float(i % segments) / float(segments);
            const vec3 radial(std::cos(angle), 0, -std::sin(angle));
            g.vertices.push_back({radial * profile[j].x + vec3(0, profile[j].y, 0), vec3(0, 1, 0),
                                  {u, float(j) / float(rows - 1)},
                                  vec4(-std::sin(angle), 0, -std::cos(angle), -1),
                                  vec4(tint(profile[j].y), 1)});
        }
    const auto width = std::uint32_t(segments + 1);
    for (std::uint32_t j = 0; j + 1 < rows; ++j)
        for (std::uint32_t i = 0; i < segments; ++i) {
            const auto a = j * width + i, b = a + width;
            g.indices.insert(g.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    smooth(g);
    orthogonal(g);
    return g;
}
inline Geometry lathe(const std::vector<glm::vec2>& profile, unsigned segments, vec3 tint) {
    return lathe(profile, segments, [tint](float) { return tint; });
}

// A tapered limb with a round tip from a to b.
inline void limb(Geometry& out, vec3 a, vec3 b, float ra, float rb, vec3 from, vec3 to, unsigned sides = 8) {
    const auto axis = b - a;
    const float size = glm::length(axis);
    if (!(size > 1e-4f))
        return;
    const auto shape = lathe(
        {{0, size + rb}, {rb * .72f, size + rb * .7f}, {rb, size}, {glm::mix(ra, rb, .5f), size * .5f}, {ra, 0}},
        sides, [&](float y) { return glm::mix(from, to, std::clamp(y / size, 0.f, 1.f)); });
    const auto up = axis / size;
    const auto side = glm::normalize(glm::cross(std::abs(up.x) < .9f ? vec3(1, 0, 0) : vec3(0, 0, 1), up));
    const mat4 frame(vec4(side, 0), vec4(up, 0), vec4(glm::cross(side, up), 0), vec4(a, 1));
    append(out, shape, frame);
}
inline const Geometry& ball() {
    static const Geometry g = sphere(1, 20, 12);
    return g;
}
inline const Geometry& bead() {
    static const Geometry g = sphere(1, 10, 6);
    return g;
}
inline Geometry hoop(float radius, float tube, unsigned segments = 40, unsigned sides = 10) {
    Geometry g;
    append(g, torus(radius, tube, segments, sides), glm::rotate(mat4(1), -pi / 2, vec3(1, 0, 0)));
    return g;
}

// Coral species. Each adds to one merged reef mesh.
inline void branch(Geometry& out, Dice& dice, vec3 from, vec3 direction, float size, int depth, vec3 low, vec3 high) {
    const auto to = from + direction * size;
    const float tone = float(depth) / 3.f;
    limb(out, from, to, size * .22f, size * .16f, glm::mix(high, low, tone), glm::mix(high, low, tone * .6f), 7);
    if (depth <= 0)
        return;
    const float spin = dice(0, 2 * pi);
    for (int i = 0; i < 3; ++i) {
        const float angle = spin + 2 * pi * float(i) / 3 + dice(-.3f, .3f);
        const auto next = glm::normalize(direction * 1.1f +
                                         vec3(std::cos(angle), dice(.1f, .5f), std::sin(angle)) * .85f);
        branch(out, dice, to, next, size * dice(.62f, .78f), depth - 1, low, high);
    }
}
inline void brain(Geometry& out, Dice& dice, vec3 p, float size, vec3 tint) {
    const float seed = dice(0, 50);
    append(out, displaced(sphere(1, 32, 18),
                          [&](Vertex& v) {
                              const float n = fbm(v.position * 1.6f + seed);
                              const float ridge = .5f + .5f * std::sin(n * 46);
                              v.color = vec4(glm::mix(tint * .45f, glm::min(tint * 1.15f, vec3(1)), ridge), 1);
                              v.position *= 1 + .07f * ridge;
                          }),
           at(p, vec3(size, size * .72f, size)));
}
inline void sponge(Geometry& out, Dice& dice, vec3 p, float size, vec3 tint) {
    const int count = int(dice(3, 6));
    for (int i = 0; i < count; ++i) {
        const float angle = dice(0, 2 * pi), r = size * dice(.1f, .55f), h = size * dice(.7f, 1.5f);
        const auto shape = lathe({{.1f, .35f}, {.62f, .55f}, {.72f, .96f}, {.86f, 1.03f}, {1, .95f}, {.8f, .5f}, {.7f, 0}},
                                 12, [&](float y) { return glm::mix(tint * .5f, tint, y); });
        append(out, shape, at(p + vec3(std::cos(angle) * r, 0, std::sin(angle) * r), vec3(size * .3f, h, size * .3f)));
    }
}
inline void anemone(Geometry& out, Dice& dice, vec3 p, float size, vec3 tint, vec3 tip) {
    append(out, ball(), at(p, vec3(size * .55f, size * .35f, size * .55f)), tint * .6f);
    for (int ring = 0; ring < 2; ++ring)
        for (int i = 0; i < 9; ++i) {
            const float angle = 2 * pi * (float(i) + .5f * float(ring)) / 9 + dice(-.1f, .1f);
            const float lean = ring ? .35f : .9f;
            const vec3 way = glm::normalize(vec3(std::cos(angle) * lean, 1, std::sin(angle) * lean));
            limb(out, p + way * size * .2f, p + way * size * dice(.85f, 1.1f), size * .085f, size * .06f, tint, tip, 6);
        }
}
inline void star(Geometry& out, vec3 p, float size, float spin, vec3 tint) {
    for (int i = 0; i < 5; ++i) {
        const float angle = spin + 2 * pi * float(i) / 5;
        limb(out, p, p + vec3(std::cos(angle), 0, std::sin(angle)) * size, size * .3f, size * .12f, tint,
             glm::mix(tint, palette().cream, .5f), 7);
    }
}

struct ReefMesh {
    Geometry stone, glow;
};
// One rounded bank dressed with coral. The footprint matches the collider.
inline ReefMesh bank(float radius, float height, std::uint32_t seed, int growth, float clear = 0) {
    const auto& c = palette();
    Dice dice{seed | 1u};
    ReefMesh out;
    const float shift = dice(0, 90);
    const auto lift = [&](float r) {
        return seabed + (height - seabed) * std::sqrt(std::max(0.f, 1 - std::pow(r / radius, 2.4f)));
    };
    append(out.stone, displaced(sphere(1, 48, 24), [&](Vertex& v) {
               const auto p = v.position;
               const float n = fbm(p * 2.4f + shift), bump = 1 + .22f * (n - .5f);
               const float moss = glm::smoothstep(.35f, .85f, p.y + .6f * (n - .5f));
               v.color = vec4(glm::mix(glm::mix(c.deep, c.rock, n), glm::mix(c.moss, c.turquoise, n), moss), 1);
               v.position = {p.x * radius * bump, seabed + p.y * (height - seabed) * bump, p.z * radius * bump};
           }));
    const std::array tints{c.coral, c.orange, c.pink, c.yellow, c.cream, c.turquoise};
    for (int i = 0; i < growth; ++i) {
        const float angle = 2 * pi * (float(i) + dice(-.3f, .3f)) / float(growth);
        const float r = radius * glm::mix(std::max(clear, .12f), .9f, std::sqrt(dice(0, 1)));
        const vec3 p(std::cos(angle) * r, lift(r) - .06f, std::sin(angle) * r);
        const float size = dice(.3f, .5f) * std::min(1.2f, .55f + radius * .35f);
        const auto tint = tints[std::size_t(dice(0, 5.999f))];
        switch (i % 5) {
        case 0:
            branch(out.stone, dice, p, vec3(0, 1, 0), size * .85f, 2, tint * .7f, glm::mix(tint, c.cream, .35f));
            break;
        case 1:
            brain(out.stone, dice, p, size * .95f, tint);
            break;
        case 2:
            sponge(out.stone, dice, p, size * 1.2f, tint);
            break;
        case 3:
            anemone(out.stone, dice, p, size * 1.2f, tint, c.cream);
            break;
        default:
            star(out.stone, p + vec3(0, .1f, 0), size * .75f, dice(0, 6), c.orange);
        }
    }
    for (int i = 0; i < growth * 3; ++i) {
        const float angle = dice(0, 2 * pi), r = radius * dice(std::max(clear, .2f), .98f);
        append(out.glow, bead(), at({std::cos(angle) * r, lift(r) + .05f, std::sin(angle) * r}, vec3(dice(.035f, .085f))));
    }
    return out;
}

inline Geometry tugBody() {
    const auto& c = palette();
    Geometry g;
    append(g, displaced(sphere(1, 40, 24), [&](Vertex& v) {
               auto p = v.position;
               const float deck = .4f;
               v.color = vec4(p.y > deck - .02f ? c.cream : p.y > -.25f ? c.coral : c.turquoise, 1);
               if (p.y > deck)
                   p.y = deck + (p.y - deck) * .12f;
               v.position = {p.x * .9f, p.y * .46f, p.z * (.58f - .12f * std::max(0.f, p.x))};
           }));
    append(g, hoop(1, .1f, 48, 10), at({0, .1f, 0}, vec3(.88f, .8f, .56f)), c.orange);
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 3; ++i)
            append(g, hoop(.1f, .042f, 16, 8),
                   turned({-.42f + .36f * float(i), .08f, .6f * float(side) * (i == 2 ? .95f : 1.f)}, pi / 2, {1, 0, 0}),
                   c.navy);
    append(g, lathe({{0, .52f}, {.2f, .52f}, {.27f, .47f}, {.3f, .36f}, {.3f, 0}}, 24,
                    [&](float y) { return y > .12f && y < .34f ? c.cream : c.turquoise; }),
           at({-.1f, .17f, 0}));
    append(g, lathe({{0, .17f}, {.14f, .155f}, {.27f, .1f}, {.36f, .02f}, {.35f, -.03f}, {0, -.03f}}, 28, c.coral),
           at({-.1f, .7f, 0}));
    append(g, ball(), at({-.1f, .88f, 0}, vec3(.07f)), c.cream);
    for (int i = -2; i <= 2; ++i) {
        const float angle = float(i) * .62f;
        append(g, bead(), at({-.1f + std::cos(angle) * .285f, .5f, std::sin(angle) * .285f}, vec3(.07f)), c.navy);
    }
    append(g, lathe({{.06f, .3f}, {.1f, .46f}, {.14f, .48f}, {.15f, .42f}, {.11f, .34f}, {.11f, 0}}, 18,
                    [&](float y) { return y > .2f && y < .37f ? c.cream : c.orange; }),
           at({-.54f, .17f, 0}));
    for (int side = -1; side <= 1; side += 2) { // Eyes that read from straight above.
        const float z = .2f * float(side);
        append(g, ball(), at({.46f, .31f, z}, vec3(.17f)), c.cream);
        append(g, ball(), at({.535f, .385f, z * .96f}, vec3(.1f)), c.navy);
        append(g, bead(), at({.545f, .475f, z * .78f}, vec3(.032f)), vec3(1));
    }
    return g;
}
// Turns about its local X axis behind the tug.
inline Geometry tugKey() {
    const auto& c = palette();
    Geometry g;
    limb(g, {.12f, 0, 0}, {-.3f, 0, 0}, .05f, .05f, c.yellow, c.yellow);
    for (int side = -1; side <= 1; side += 2)
        append(g, hoop(.17f, .055f, 24, 10), at({-.38f, 0, .19f * float(side)}), c.yellow);
    append(g, ball(), at({-.36f, 0, 0}, vec3(.1f)), c.orange);
    return g;
}
inline Geometry buoyBody() {
    const auto& c = palette();
    Geometry g;
    append(g, displaced(sphere(1, 28, 16), [&](Vertex& v) {
               const int panel = int(std::floor(v.uv.x * 8 + .01f)) & 1;
               v.color = vec4(panel ? c.coral : c.cream, 1);
               v.position *= vec3(.42f, .27f, .42f);
           }));
    append(g, hoop(.4f, .075f, 32, 10), mat4(1), c.orange);
    for (int i = 0; i < 4; ++i) {
        const float angle = pi / 4 + pi / 2 * float(i);
        const vec3 way(std::cos(angle), 0, std::sin(angle));
        limb(g, way * .3f + vec3(0, .12f, 0), way * .2f + vec3(0, .58f, 0), .035f, .03f, c.navy, c.navy, 6);
    }
    append(g, hoop(.2f, .035f, 24, 8), at({0, .58f, 0}), c.navy);
    return g;
}
inline Geometry mantaBody() {
    const auto& c = palette();
    Geometry g;
    append(g, displaced(sphere(1, 24, 14), [&](Vertex& v) {
               const auto p = v.position;
               const float stripe = .5f + .5f * std::sin(p.x * 11);
               v.color = vec4(p.y < -.1f ? c.pink : glm::mix(c.plum * .7f, c.plum * 1.25f, stripe), 1);
               v.position = {p.x * .52f, p.y * .16f, p.z * (.25f - .07f * p.x)};
           }));
    limb(g, {-.4f, 0, 0}, {-1.15f, .04f, 0}, .06f, .02f, c.plum, c.coral, 7);
    for (int side = -1; side <= 1; side += 2)
        limb(g, {.4f, 0, .13f * float(side)}, {.68f, -.02f, .17f * float(side)}, .055f, .035f, c.plum, c.coral, 7);
    return g;
}
// side is +1 or -1. The root lies on the body axis so the node can flap.
inline Geometry mantaWing(float side) {
    const auto& c = palette();
    auto g = displaced(sphere(1, 28, 14), [&](Vertex& v) {
        const auto p = v.position;
        const float s = (p.z + 1) * .5f;
        const float spot = noise(vec3(p.x * 4, 3, p.z * 5));
        const auto skin = s > .82f ? c.coral : spot > .68f ? c.turquoise : glm::mix(c.plum * 1.15f, c.plum * .75f, s);
        v.color = vec4(p.y < -.2f ? c.pink : skin, 1);
        v.position = {p.x * .46f * (1 - .72f * s) - .42f * s * s + .06f, p.y * .1f * (1 - .7f * s), side * (.04f + s * .98f)};
    });
    if (side < 0) { // The reflection reverses winding.
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3)
            std::swap(g.indices[i + 1], g.indices[i + 2]);
        smooth(g);
        orthogonal(g);
    }
    return g;
}
inline MantaWings flexWings() {
    const auto& c = palette();
    return {mantaWing(-1), mantaWing(1), glm::mix(c.turquoise, c.cream, .16f), c.cream};
}

inline Geometry fishBody() {
    const auto& c = palette();
    Geometry g;
    append(g, bead(), at({0, 0, 0}, vec3(.17f, .07f, .075f)), c.yellow);
    append(g, bead(), at({-.19f, 0, 0}, vec3(.07f, .02f, .09f)), c.orange);
    return g;
}
inline Geometry tower() {
    const auto& c = palette();
    Geometry g;
    append(g, lathe({{.72f, 1.5f}, {.78f, 1.1f}, {.84f, .7f}, {.9f, .4f}, {1.02f, .1f}, {1.15f, -.3f}}, 36, [&](float y) {
               return (y > .2f && y < .65f) || y > 1.2f ? c.coral : c.cream;
           }));
    append(g, lathe({{0, .08f}, {.95f, .08f}, {1.02f, .02f}, {.95f, -.06f}, {.7f, -.1f}}, 36, c.orange), at({0, 1.5f, 0}));
    append(g, hoop(.96f, .04f, 40, 8), at({0, 1.82f, 0}), c.cream);
    for (int i = 0; i < 12; ++i) {
        const float angle = 2 * pi * float(i) / 12;
        const vec3 p(std::cos(angle) * .96f, 1.55f, std::sin(angle) * .96f);
        limb(g, p, p + vec3(0, .27f, 0), .025f, .025f, c.cream, c.cream, 6);
    }
    append(g, lathe({{0, .52f}, {.06f, .44f}, {.2f, .3f}, {.5f, .1f}, {.62f, 0}, {.55f, -.05f}, {0, -.05f}}, 32, c.coral),
           at({0, 2.35f, 0}));
    append(g, ball(), at({0, 2.9f, 0}, vec3(.1f)), c.yellow);
    return g;
}
inline Geometry pot() {
    const auto& c = palette();
    return lathe({{0, .02f}, {.2f, .04f}, {.26f, .34f}, {.34f, .46f}, {.46f, .42f}, {.42f, .28f}, {.58f, .08f}, {.62f, -.2f}, {.5f, -.5f}},
                 28, [&](float y) { return y > .3f ? c.orange : y > -.02f ? c.plum : c.deep; });
}
// A flat light wedge along +X that fades with distance through vertex alpha.
inline Geometry beam() {
    Geometry g;
    constexpr unsigned rows = 14;
    for (unsigned i = 0; i <= rows; ++i) {
        const float t = float(i) / rows, x = .5f + 8.5f * t;
        for (int j = 0; j < 5; ++j) {
            const float w = float(j - 2) * .5f;
            g.vertices.push_back({{x, 0, w * (.22f + 1.5f * t)}, {0, 1, 0}, {t, float(j) / 4}, {1, 0, 0, -1},
                                  vec4(1, 1, 1, (1 - t) * (1 - t) * (1 - w * w))});
        }
    }
    for (std::uint32_t i = 0; i < rows; ++i)
        for (std::uint32_t j = 0; j < 4; ++j) {
            const auto a = i * 5 + j, b = a + 5;
            g.indices.insert(g.indices.end(), {a, a + 1, b + 1, a, b + 1, b});
        }
    return g;
}
inline Geometry sand() {
    const auto& c = palette();
    constexpr unsigned nx = 120, nz = 90;
    constexpr float width = 108, depth = 80;
    Geometry g;
    for (unsigned j = 0; j <= nz; ++j)
        for (unsigned i = 0; i <= nx; ++i) {
            const float x = (float(i) / nx - .5f) * width, z = (float(j) / nz - .5f) * depth;
            const float n = fbm(vec3(x * .16f, z * .16f, 4));
            const float edge = glm::smoothstep(.75f, 1.7f, glm::length(vec2(x / arena.x, z / arena.y)) * .8f);
            const auto shade = glm::mix(glm::mix(rgb(0x3FD9C6), rgb(0x1FA9B4), n), c.deep, edge);
            g.vertices.push_back({{x, seabed - .16f * n, z}, {0, 1, 0}, {x / 8, z / 8}, {1, 0, 0, -1}, vec4(shade, 1)});
        }
    for (std::uint32_t j = 0; j < nz; ++j)
        for (std::uint32_t i = 0; i < nx; ++i) {
            const auto a = j * (nx + 1) + i, b = a + nx + 1;
            g.indices.insert(g.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    smooth(g);
    orthogonal(g);
    return g;
}
inline Geometry sheet(float tile) { // Horizontal quad for the moving caustics.
    Geometry g;
    for (const auto p : {vec2(-54, -40), vec2(-54, 40), vec2(54, 40), vec2(54, -40)})
        g.vertices.push_back({{p.x, 0, p.y}, {0, 1, 0}, p / tile, {1, 0, 0, -1}, vec4(1)});
    g.indices = {0, 1, 2, 0, 2, 3};
    return g;
}

// Appends a box-filtered mip chain to the RGBA8 base level.
inline void mipmap(Texture& t, bool normals = false) {
    std::size_t from = 0;
    auto w = t.width, h = t.height;
    while (w > 1 || h > 1) {
        const auto nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        const auto next = t.bytes.size();
        t.bytes.resize(next + std::size_t(nw) * nh * 4);
        for (std::uint32_t y = 0; y < nh; ++y)
            for (std::uint32_t x = 0; x < nw; ++x) {
                vec4 sum(0);
                for (std::uint32_t k = 0; k < 4; ++k) {
                    const auto sx = std::min(w - 1, 2 * x + (k & 1)), sy = std::min(h - 1, 2 * y + (k >> 1));
                    const auto* p = &t.bytes[from + (std::size_t(sy) * w + sx) * 4];
                    sum += vec4(p[0], p[1], p[2], p[3]) * .25f;
                }
                if (normals) {
                    const auto n = glm::normalize(vec3(sum) / 127.5f - 1.f + vec3(0, 0, 1e-4f));
                    sum = vec4((n + 1.f) * 127.5f, sum.w);
                }
                auto* out = &t.bytes[next + (std::size_t(y) * nw + x) * 4];
                for (int c = 0; c < 4; ++c)
                    out[c] = std::uint8_t(std::clamp(sum[c] + .5f, 0.f, 255.f));
            }
        from = next;
        w = nw;
        h = nh;
        ++t.levels;
    }
}
template <class F> Texture paint(std::string name, unsigned size, Format format, F&& pixel, bool normals = false) {
    Texture t{std::move(name), size, size, 1, format, {}};
    t.bytes.resize(std::size_t(size) * size * 4);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const vec4 c = glm::clamp(pixel((float(x) + .5f) / float(size), (float(y) + .5f) / float(size)), 0.f, 1.f);
            for (int k = 0; k < 4; ++k)
                t.bytes[(std::size_t(y) * size + x) * 4 + std::size_t(k)] = std::uint8_t(c[k] * 255 + .5f);
        }
    mipmap(t, normals);
    return t;
}
// Tiling sand height with bent ripples and coarse grains.
inline float sandHeight(float u, float v) {
    const float bend = fbm(vec3(u * 4, v * 4, 1), 4);
    const float ripple = .5f + .5f * std::sin(2 * pi * (9 * v + 2 * u + 1.6f * bend));
    return .62f * ripple * (.5f + .5f * bend) + .38f * fbm(vec3(u * 24, v * 24, 7), 24);
}
inline float causticLine(float u, float v) { // Tiling distance to a cell border.
    constexpr int cells = 7;
    const float warp = .35f * (fbm(vec3(u * 4, v * 4, 11), 4) - .5f);
    const vec2 p((u + warp / cells) * cells, (v - warp / cells) * cells);
    const auto cell = glm::floor(p);
    float first = 9, second = 9;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            const int x = int(cell.x) + i, y = int(cell.y) + j;
            const int wx = ((x % cells) + cells) % cells, wy = ((y % cells) + cells) % cells;
            const vec2 q(float(x) + .15f + .7f * lattice(wx, wy, 21), float(y) + .15f + .7f * lattice(wx, wy, 22));
            const float d = glm::length(q - p);
            if (d < first) {
                second = first;
                first = d;
            } else
                second = std::min(second, d);
        }
    return std::exp(-(second - first) * 9);
}

// One alpha stencil for both marks. The first square is a tapered, bowed
// brushstroke, the second is a slightly pinched teardrop and two satellites.
// The unpainted wing samples a solid white strip. Transparent gutters keep
// it out of both ends of the stencils under wrapping and minification.
// Integrate four samples per texel before the mip chain. Colour is on the mesh.
inline Texture mantaStencil() {
    return paint("Manta markings", 128, Format::srgb8, [](float u, float v) {
        if (v >= .5f)
            return vec4(1, 1, 1, std::abs(v - .75f) < .125f ? 1.f : 0.f);
        auto coverage = [&](float x, float y) {
            if (u < .5f) {
                const float along = x / .91f;
                const float across = (y - .18f + .56f * along * along) / (.53f - .22f * along);
                return along * along + across * across < 1;
            }
            const float across = (y - .08f * x) / (.62f - .19f * x);
            return x * x + across * across < .55f ||
                   glm::length(glm::vec2(x - .74f, y + .42f)) < .12f ||
                   glm::length(glm::vec2(x - .44f, y + .68f)) < .085f;
        };
        float alpha = 0;
        for (const float dx : {-.0078125f, .0078125f})
            for (const float dy : {-.0078125f, .0078125f})
                if (coverage(4 * u - (u < .5f ? 1.f : 3.f) + dx, 4 * v - 1 + dy))
                    alpha += .25f;
        return vec4(1, 1, 1, alpha);
    });
}

// Where the game finds things in the finished scene. A pool lists slot roots.
// Children follow their root directly in the order given beside each pool.
struct Scenery {
    Scene scene;
    unsigned font = 0;
    unsigned beacon = 0, caustics[2]{}; // Nodes
    std::array<unsigned, ventSites.size()> ventGlow{};
    unsigned dockMaterial = 0, polypMaterial = 0;
    std::vector<std::uint32_t> tug;    // body, key, lamp
    std::vector<std::uint32_t> buoys;  // body, lamp, halo
    std::vector<std::uint32_t> mantas; // body, left wing, right wing, eyes
    std::vector<std::uint32_t> pulses, ropes, motes, fish;
    std::optional<MantaWings> wings;
    std::uint32_t firstDraw{}, firstVertex{};
};

inline Scenery build(bool flex = false) {
    const auto& c = palette();
    Scenery out;
    MeshBuilder b;
    b.reserve(2048, 2048);

    const auto font = b.texture(shift::font::atlas());
    out.font = font.index();
    constexpr int grid = 512; // Evaluate the costly height once and share it.
    std::vector<float> heights(std::size_t(grid) * grid);
    for (int y = 0; y < grid; ++y)
        for (int x = 0; x < grid; ++x)
            heights[std::size_t(y) * grid + std::size_t(x)] =
                sandHeight((float(x) + .5f) / grid, (float(y) + .5f) / grid);
    const auto height = [&heights](float u, float v, int dx, int dy) {
        const int x = (int(u * float(grid)) + dx + grid) % grid, y = (int(v * float(grid)) + dy + grid) % grid;
        return heights[std::size_t(y) * grid + std::size_t(x)];
    };
    const auto sandColor = b.texture(paint("Sand colour", grid, Format::srgb8, [&](float u, float v) {
        const float tone = .7f + .3f * height(u, v, 0, 0);
        return vec4(tone, tone, tone * .985f, 1);
    }));
    const auto sandNormal = b.texture(paint(
        "Sand normal", grid, Format::rgba8,
        [&](float u, float v) {
            const float dx = height(u, v, 1, 0) - height(u, v, -1, 0);
            const float dy = height(u, v, 0, 1) - height(u, v, 0, -1);
            return vec4(glm::normalize(vec3(-dx * 5, -dy * 5, 1)) * .5f + .5f, 1);
        },
        true));
    const auto caustic = b.texture(paint("Caustics", 512, Format::srgb8, [](float u, float v) {
        return vec4(1, 1, 1, causticLine(u, v));
    }));
    const auto grain = b.texture(paint(
        "Reef normal", 256, Format::rgba8,
        [](float u, float v) {
            constexpr float e = 1.f / 256;
            const auto h = [](float x, float y) { return fbm(vec3(x * 16, y * 16, 3), 16); };
            return vec4(glm::normalize(vec3(h(u - e, v) - h(u + e, v), h(u, v - e) - h(u, v + e), .28f)) * .5f + .5f, 1);
        },
        true));

    const auto floor = b.material({.name = "Sand", .roughness = .85f, .normalScale = .8f},
                                  {.albedo = sandColor, .normal = sandNormal});
    const auto stone = b.material({.name = "Coral", .roughness = .62f, .normalScale = .55f}, {.normal = grain});
    const auto toy = b.material({.name = "Toy enamel", .roughness = .3f, .coat = .6f});
    const auto skin = b.material({.name = "Manta skin", .roughness = .42f});
    const auto lit = [&](const char* name, vec3 tint, float power) {
        return b.material({.name = name, .base = vec4(tint * .4f, 1), .emissive = tint * power, .roughness = .5f});
    };
    const auto amber = lit("Amber lamp", c.orange, 3.2f);
    const auto eyes = lit("Manta eyes", c.coral, 3.f);
    const auto polyp = lit("Glowing polyps", c.turquoise, 2.2f);
    const auto dock = lit("Dock ring", c.turquoise, 1.2f);
    const auto vent = lit("Vent core", c.pink, 2.4f);
    const auto wave = b.material({.name = "Wake pulse", .base = vec4(c.pink, 1), .emissive = c.coral * 1.6f, .unlit = true});
    const auto mote = b.material({.name = "Mote", .base = vec4(1), .unlit = true});
    const auto light = b.material({.name = "Beacon beam", .base = vec4(c.yellow, .3f), .emissive = vec3(0), .blend = true,
                                   .doubleSided = true, .unlit = true});
    const auto shimmer = b.material({.name = "Caustic light", .base = vec4(rgb(0xC9FFF0), .3f), .blend = true, .unlit = true},
                                    {.albedo = caustic});
    out.dockMaterial = dock.index();
    out.polypMaterial = polyp.index();

    b.mesh(sand(), floor, mat4(1), {}, "Seabed");
    const auto veil = b.geometry(sheet(7));
    out.caustics[0] = b.mesh(veil, shimmer, at({0, seabed + .05f, 0}), {}, "Caustics A").index();
    out.caustics[1] = b.mesh(veil, shimmer, at({3.1f, seabed + .08f, 1.7f}), {}, "Caustics B").index();

    for (std::size_t i = 0; i < reefs.size(); ++i) {
        const auto& r = reefs[i];
        auto mesh = bank(r.radius, i ? .5f : .65f, std::uint32_t(101 + i * 37), i ? 13 : 18, i ? 0.f : .68f);
        const auto place = at({r.at.x, 0, r.at.y});
        b.mesh(std::move(mesh.stone), stone, place, {}, "Reef " + std::to_string(i));
        b.mesh(std::move(mesh.glow), polyp, place, {}, "Polyps " + std::to_string(i));
    }
    // A coral frame outside the playable rectangle. Four shared variants.
    struct Variant {
        MeshBuilder::GeometryId stone, glow;
    };
    std::vector<Variant> variants;
    for (std::uint32_t i = 0; i < 4; ++i) {
        auto mesh = bank(1.7f + .25f * float(i), .35f, 900 + i * 53, 12);
        auto solid = b.geometry(std::move(mesh.stone));
        auto shine = b.geometry(std::move(mesh.glow));
        variants.push_back({solid, shine});
    }
    Dice dice{4242};
    const auto frame = [&](vec2 p, std::size_t i) {
        // Keep the seed reproducible across C++ argument evaluation orders.
        const float scale = dice(.8f, 1.15f);
        const float angle = dice(0, 2 * pi);
        const auto m = glm::scale(turned({p.x, 0, p.y}, angle, {0, 1, 0}), vec3(scale));
        b.mesh(variants[i % 4].stone, stone, m, {}, "Frame reef");
        b.mesh(variants[i % 4].glow, polyp, m, {}, "Frame polyps");
    };
    for (int i = 0; i < 12; ++i) {
        const float x = -19.5f + 39.f * float(i) / 11;
        frame({x + dice(-.6f, .6f), -arena.y - 2.6f + dice(-.4f, .3f)}, std::size_t(i));
        frame({x + dice(-.6f, .6f), arena.y + 2.6f + dice(-.3f, .4f)}, std::size_t(i + 2));
    }
    for (int i = 0; i < 5; ++i) {
        const float z = -7.6f + 15.2f * float(i) / 4;
        frame({-arena.x - 2.9f + dice(-.5f, .2f), z}, std::size_t(i + 1));
        frame({arena.x + 2.9f + dice(-.2f, .5f), z}, std::size_t(i + 3));
    }

    b.mesh(tower(), toy, at({0, .7f, 0}), {}, "Relay tower");
    b.mesh(lathe({{.44f, .62f}, {.5f, .5f}, {.5f, .12f}, {.44f, 0}}, 28, vec3(1)), amber, at({0, 2.35f, 0}), {}, "Relay lamp");
    out.beacon = b.mesh(beam(), light, at({0, 3.f, 0}), {}, "Relay beam").index();
    b.mesh(hoop(dockRadius, .055f, 96, 8), dock, at({0, seabed + .14f, 0}), {}, "Dock ring");
    const auto potShape = b.geometry(pot());
    const auto core = b.geometry(sphere(.24f, 18, 10));
    for (std::size_t i = 0; i < ventSites.size(); ++i) {
        const vec3 p(ventSites[i].x, 0, ventSites[i].y);
        b.mesh(potShape, toy, at(p + vec3(0, -.1f, 0)), {}, "Vent " + std::to_string(i));
        out.ventGlow[i] = b.mesh(core, vent, at(p + vec3(0, .2f, 0)), {}, "Vent core " + std::to_string(i)).index();
    }

    const auto tugShape = b.geometry(tugBody()), keyShape = b.geometry(tugKey());
    const auto lamp = b.geometry(sphere(1, 18, 10));
    auto root = b.group(mat4(1), {}, "Tug");
    out.tug.push_back(root.index());
    b.mesh(tugShape, toy, mat4(1), root, "Tug body");
    b.mesh(keyShape, toy, at({-.86f, .22f, 0}), root, "Tug key");
    b.mesh(lamp, amber, at({.88f, .2f, 0}, vec3(.1f)), root, "Tug lamp");

    const auto buoyShape = b.geometry(buoyBody()), halo = b.geometry(hoop(.62f, .028f, 36, 6));
    for (std::size_t i = 0; i < maxBuoys; ++i) {
        root = b.group(mat4(1), {}, "Buoy");
        out.buoys.push_back(root.index());
        b.mesh(buoyShape, toy, mat4(1), root);
        b.mesh(lamp, amber, at({0, .42f, 0}, vec3(.2f)), root);
        b.mesh(halo, amber, at({0, -.12f, 0}), root);
    }
    const auto mantaShape = b.geometry(mantaBody());
    if (flex) {
        try {
            out.wings.emplace(flexWings());
        } catch (const std::invalid_argument&) {
            // A replacement wing can miss the projection. Keep the original
            // rigid geometry and expose the effective mode through the game.
        }
    }
    std::optional<MeshBuilder::GeometryId> left, right;
    auto patterned = skin;
    if (out.wings) {
        patterned = b.material({.name = "Manta skin with markings", .roughness = .42f, .cutoff = .45f},
                               {.albedo = b.texture(mantaStencil())});
    } else {
        left = b.geometry(mantaWing(-1));
        right = b.geometry(mantaWing(1));
    }
    Geometry pair;
    for (int side = -1; side <= 1; side += 2)
        append(pair, bead(), at({.36f, .1f, .16f * float(side)}, vec3(.055f)));
    const auto eyeShape = b.geometry(std::move(pair));
    for (std::size_t i = 0; i < maxMantas; ++i) {
        root = b.group(mat4(1), {}, "Manta");
        out.mantas.push_back(root.index());
        b.mesh(mantaShape, skin, mat4(1), root);
        if (out.wings) {
            // Preserve the node slots. The two wing draws go into the
            // deformation range after the remaining static art.
            b.group(mat4(1), root);
            b.group(mat4(1), root);
        } else {
            b.mesh(*left, skin, mat4(1), root);
            b.mesh(*right, skin, mat4(1), root);
        }
        b.mesh(eyeShape, eyes, mat4(1), root);
    }
    const auto ring = b.geometry(hoop(1, .03f, 96, 8));
    for (std::size_t i = 0; i < maxPulses; ++i)
        out.pulses.push_back(b.mesh(ring, wave, mat4(1), {}, "Pulse").index());
    Geometry cord; // Unit length along X.
    append(cord, cylinder(.045f, .045f, 1, 8), glm::rotate(mat4(1), -pi / 2, vec3(0, 0, 1)), c.cream);
    const auto rope = b.geometry(std::move(cord));
    for (std::size_t i = 0; i < maxTow; ++i)
        out.ropes.push_back(b.mesh(rope, toy, mat4(1), {}, "Tow rope").index());
    const auto fishShape = b.geometry(fishBody());
    for (std::size_t i = 0; i < fishCount; ++i)
        out.fish.push_back(b.mesh(fishShape, toy, mat4(1), {}, "Fish").index());
    const auto speck = b.geometry(sphere(1, 8, 5));
    for (std::size_t i = 0; i < moteCount; ++i)
        out.motes.push_back(b.mesh(speck, mote, mat4(1), {}, "Mote").index());

    out.scene = b.finish();
    if (out.wings) {
        out.firstDraw = static_cast<std::uint32_t>(out.scene.draws.size());
        out.firstVertex = static_cast<std::uint32_t>(out.scene.vertices.size());
        out.wings->appendTo(out.scene, out.mantas, skin.index(), patterned.index());
    }
    out.scene.instanceRuns = true; // Pool slots are adjacent copies of one mesh.
    return out;
}
} // namespace tidal::art
