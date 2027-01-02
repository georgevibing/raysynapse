// SPDX-License-Identifier: MIT
// The ram beside the path (HILLS=ram). This file makes its meshes and textures when the game starts, and
// nothing is loaded from disk. Its fleece is hair, its face and ears are skin, its eyes have a cornea, and
// its horns and hooves have a clear coat. The fields that do that are in finish(). It faces +Z and stands
// on y = 0, in metres.
#pragma once
#include "ground.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

namespace ram {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;
constexpr float pi = std::numbers::pi_v<float>;
const vec3 neck{0, .86f, .34f}; // Where the head turns.
constexpr float iris = .62f;    // Its radius, as a part of the eye's.

using Shape = std::function<vec3(float, float)>; // A closed ring for every v. u goes once round it.
// The way out of a ring, and the two ways along the surface.
struct Slope {
    vec3 normal, right, down;
};
inline Slope slope(const Shape& at, float u, float v, float du, float dv) {
    v = std::clamp(v, dv, 1 - dv); // At a tip a ring is a point.
    const vec3 right = at(u + du, v) - at(u - du, v), down = at(u, v + dv) - at(u, v - dv);
    vec3 n = glm::cross(right, down);
    n *= glm::dot(n, at(u, v) - at(u + .5f, v)) < 0 ? -1.f : 1.f;
    return {n / std::max(glm::length(n), 1e-20f), right, down};
}
// A smooth surface with the normals and tangents of its slope.
inline render::Geometry surface(unsigned across, unsigned along, const Shape& at, vec2 repeat = {1, 1}, const std::function<vec3(vec3)>& tint = {}) {
    render::Geometry g;
    for (unsigned j = 0; j <= along; ++j)
        for (unsigned i = 0; i <= across; ++i) {
            const float u = float(i) / float(across), v = float(j) / float(along);
            const auto [n, right, down] = slope(at, u, v, .25f / float(across), .25f / float(along));
            const vec3 t = glm::normalize(right - n * glm::dot(right, n)), p = at(u, v);
            g.vertices.push_back({p, n, vec2(u, v) * repeat, vec4(t, glm::dot(glm::cross(n, t), down) < 0 ? -1 : 1), vec4(tint ? tint(p) : vec3(1), 1)});
        }
    const auto& w = g.vertices;
    for (unsigned j = 0; j < along; ++j)
        for (unsigned i = 0; i < across; ++i) {
            const unsigned a = j * (across + 1) + i, b = a + across + 1;
            for (const auto& [x, y, z] : {std::array{a, b, b + 1}, std::array{a, b + 1, a + 1}}) {
                const vec3 way = glm::cross(w[y].position - w[x].position, w[z].position - w[x].position);
                if (glm::length(way) < 1e-10f)
                    continue;
                const bool out = glm::dot(way, w[x].normal + w[y].normal + w[z].normal) > 0;
                g.indices.insert(g.indices.end(), {x, out ? y : z, out ? z : y});
            }
        }
    return g;
}
inline void append(render::Geometry& to, const render::Geometry& from, const mat4& place = mat4(1)) {
    const auto first = std::uint32_t(to.vertices.size());
    const bool turned = glm::determinant(glm::mat3(place)) < 0; // A mirrored part turns its faces.
    for (auto v : from.vertices) {
        v.position = vec3(place * vec4(v.position, 1));
        v.normal = glm::normalize(vec3(place * vec4(v.normal, 0)));
        v.tangent = vec4(glm::normalize(vec3(place * vec4(vec3(v.tangent), 0))), turned ? -v.tangent.w : v.tangent.w);
        to.vertices.push_back(v);
    }
    for (std::size_t i = 0; i < from.indices.size(); i += 3)
        for (const std::size_t k : turned ? std::array<std::size_t, 3>{0, 2, 1} : std::array<std::size_t, 3>{0, 1, 2})
            to.indices.push_back(first + from.indices[i + k]);
}
const mat4 mirrored = glm::scale(mat4(1), vec3(-1, 1, 1));

// A tube round a line, from its start to its end. `size` gives half its width and height.
inline render::Geometry tube(unsigned across, unsigned along, const std::function<vec3(float)>& line, const std::function<vec2(float)>& size,
                             vec3 side, vec2 repeat = {1, 1}, const std::function<vec3(vec3)>& tint = {}) {
    return surface(across, along, [=](float u, float v) {
        const vec3 ahead = glm::normalize(line(std::min(v + .01f, 1.01f)) - line(v - .01f));
        const vec3 x = glm::normalize(side - ahead * glm::dot(side, ahead)), y = glm::cross(ahead, x);
        const vec2 s = size(v);
        return line(v) + x * (s.x * std::cos(2 * pi * u)) + y * (s.y * std::sin(2 * pi * u));
    }, repeat, tint);
}

// Values along the head, from the back of the skull to the tip of the nose.
template <std::size_t N> float along(const std::array<float, N>& keys, float t) {
    const float x = std::clamp(t, 0.f, 1.f) * float(N - 1);
    const int i = std::min(int(x), int(N) - 2);
    const auto key = [&](int k) { return keys[std::size_t(std::clamp(k, 0, int(N) - 1))]; };
    const float f = x - float(i), a = key(i - 1), b = key(i), c = key(i + 1), d = key(i + 2);
    return b + .5f * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
}
const vec3 eyeAt{.0520f, .030f, .118f};
inline vec3 face(float u, float v) {
    constexpr std::array<float, 9> z{-.045f, -.02f, .035f, .09f, .14f, .185f, .222f, .248f, .258f}, wide{0, .044f, .066f, .064f, .051f, .041f, .036f, .026f, 0},
        high{0, .055f, .079f, .080f, .067f, .053f, .044f, .030f, 0}, middle{0, 0, 0, -.004f, -.014f, -.025f, -.034f, -.040f, -.042f};
    const float a = 2 * pi * u, s = std::sin(a);
    const float w = std::max(0.f, along(wide, v)), h = std::max(0.f, along(high, v));
    vec3 p(w * std::cos(a) * (1 - .16f * s), along(middle, v) + h * s, along(z, v));
    const auto near = [&](vec3 to, float radius) { const vec3 d = (vec3(std::abs(p.x), p.y, p.z) - to) / radius; return std::exp(-glm::dot(d, d)); };
    const vec3 out = glm::normalize(vec3(p.x, p.y - along(middle, v), 0) + vec3(0, 1e-5f, 0));
    p -= out * (.010f * near(eyeAt + vec3(.006f, 0, 0), .020f));                    // The socket.
    p += out * (.007f * near(eyeAt + vec3(.004f, .024f, -.004f), .018f));           // The brow.
    p.z -= .008f * near({.0135f, -.030f, .252f}, .0085f);                          // A nostril.
    p -= out * (.0045f * std::exp(-std::pow((p.y + .057f - .10f * (.235f - p.z)) / .0035f, 2.f)) * std::clamp((p.z - .16f) / .02f, 0.f, 1.f)); // The mouth.
    return p;
}

// Cards of curled wool on a surface: a point and its normal for each of `count` places.
inline void wool(render::Geometry& to, unsigned count, std::uint32_t seed, float length, const std::function<bool(unsigned, vec3&, vec3&)>& place) {
    for (unsigned i = 0; i < count; ++i) {
        vec3 p, n;
        if (!place(i, p, n))
            continue;
        const auto dice = [&](std::uint32_t k) { return ground::hash(i, k, seed) * 2 - 1; };
        vec3 lie = vec3(.7f * dice(1), -.75f + .5f * dice(2), -.45f + .6f * dice(3));
        lie = glm::normalize(lie - n * glm::dot(lie, n));
        const vec3 across = glm::cross(lie, n);
        const float tall = length * (1 + .35f * dice(4)), half = .0125f * (1 + .3f * dice(5)), row = std::floor(ground::hash(i, 6, seed) * 4) / 4;
        const auto first = std::uint32_t(to.vertices.size());
        for (int k = 0; k <= 3; ++k) {
            const float t = float(k) / 3;
            // Out of the fleece, over and back towards it.
            const vec3 at = p + n * (tall * (-.25f + 1.25f * t - .55f * t * t)) + lie * (tall * (.15f * t + .75f * t * t));
            const vec3 ahead = glm::normalize(n * (1.25f - 1.1f * t) + lie * (.15f + 1.5f * t));
            const vec3 up = glm::normalize(n + .5f * glm::cross(across, ahead));
            for (int s = 0; s < 2; ++s)
                to.vertices.push_back({at + across * (half * float(2 * s - 1)), up, {row + .25f * float(s), t}, vec4(across, -1), vec4(1)});
        }
        for (std::uint32_t k = 0; k < 3; ++k)
            to.indices.insert(to.indices.end(), {first + 2 * k, first + 2 * k + 3, first + 2 * k + 2, first + 2 * k, first + 2 * k + 1, first + 2 * k + 3});
    }
}

// The colour of the skin: pale under short hair, pink at the nose and the lids.
inline vec3 blush(vec3 p) {
    const float bare = std::clamp((p.z - .17f) / .07f, 0.f, 1.f);
    return glm::mix(vec3(1), vec3(.95f, .70f, .64f), bare * bare * (3 - 2 * bare));
}

struct Maps {
    render::MeshBuilder::TextureId wool, depth, skin, bumps, eye, horn;
};
using Pixels = std::vector<vec4>;
inline Maps maps(render::MeshBuilder& b) {
    using ground::fractal, ground::hash, ground::side;
    Pixels wool(side * side), depth(side * side, vec4(1, 1, 0, 1)), skin(side * side), bumps(side * side), eye(side * side), horn(side * side);
    for (auto& w : wool)
        w = vec4(.72f, .66f, .55f, 0);
    // Four locks beside each other, each of wavy strands that thin out to the tip.
    for (std::uint32_t lock = 0; lock < 4; ++lock)
        for (std::uint32_t strand = 0; strand < 15; ++strand) {
            const auto dice = [&](std::uint32_t k) { return hash(lock * 31 + strand, k, 91); };
            const float root = .10f + .80f * dice(0), end = .62f + .38f * dice(1), wave = 6 + 4 * dice(2), phase = 2 * pi * dice(3), near = dice(4);
            for (std::uint32_t y = 0; y < side; ++y) {
                const float t = float(y) / side;
                if (t > end)
                    break;
                const float x = (glm::mix(root, .5f + .5f * (root - .5f), t) + .055f * std::sin(wave * t * 2 + phase)) * 32, thick = 1.7f * (1 - .6f * t / end);
                for (int k = int(x - thick); k <= int(x + thick); ++k)
                    if (k >= 1 && k < 31 && std::abs(float(k) + .5f - x) < thick) {
                        const std::size_t to = y * side + lock * 32 + std::uint32_t(k);
                        if (wool[to].w > 0 && depth[to].y > near)
                            continue;
                        wool[to] = vec4(vec3(.82f, .75f, .61f) * (.85f + .15f * near), 1);
                        depth[to] = vec4((.80f + .20f * near) * (.80f + .20f * t), near, 0, 1); // Green sorts them, see below.
                    }
            }
        }
    for (auto& d : depth)
        d.y = 1; // From here on it is the roughness.
    std::vector<float> pore(side * side);
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x)
            pore[y * side + x] = .7f * hash(x, y, 71) + 1.6f * fractal(x, y, 16, 72);
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            const std::size_t to = y * side + x;
            const float patch = fractal(x, y, 4, 73);
            skin[to] = vec4(glm::mix(vec3(.66f, .50f, .40f), vec3(.78f, .65f, .54f), patch) * (.92f + .08f * hash(x, y, 74)), 1);
            const auto h = [&](std::uint32_t u, std::uint32_t v) { return pore[(v % side) * side + u % side]; };
            bumps[to] = vec4(h(x + side - 1, y) - h(x + 1, y), h(x, y + side - 1) - h(x, y + 1), 3.2f, 1);
            // The eye from the front: a brown sclera, an amber iris and the horizontal slit pupil of a
            // sheep.
            const vec2 p = (vec2(x, y) + .5f) / float(side) * 2.f - 1.f;
            const float r = glm::length(p) / iris, a = std::atan2(p.y, p.x);
            const float fibre = ground::noise(a / (2 * pi) * 48 + 48, r * 3, 48, 75);
            const vec3 amber = glm::mix(vec3(.40f, .20f, .045f), vec3(.78f, .50f, .15f), fibre * (1 - .5f * r)) * (r > .86f ? .45f : 1.f);
            const vec2 slot = glm::max(glm::abs(p / iris) - vec2(.42f, .10f), vec2(0));
            eye[to] = vec4(r > 1 ? vec3(.50f, .42f, .36f) : glm::mix(vec3(.004f), amber, std::clamp((glm::length(slot) - .10f) * 14, 0.f, 1.f)), 1);
            const float ring = .5f + .5f * std::sin(float(y) / side * 2 * pi * 8 + 2 * fractal(x, y, 8, 76));
            horn[to] = vec4(glm::mix(vec3(.17f, .12f, .075f), vec3(.42f, .33f, .22f), .65f * ring + .35f * fractal(x, y, 8, 77)), 1);
        }
    const auto send = [&](const char* name, render::Format format, Pixels pixels, bool normal = false) {
        return b.texture(ground::mipped(name, format, std::move(pixels), normal));
    };
    return {send("wool", render::Format::srgb8, std::move(wool)), send("wool depth", render::Format::rgba8, std::move(depth)),
            send("ram skin", render::Format::srgb8, std::move(skin)), send("ram pores", render::Format::rgba8, std::move(bumps), true),
            send("ram eye", render::Format::srgb8, std::move(eye)), send("horn", render::Format::srgb8, std::move(horn))};
}

struct Finish {
    render::MeshBuilder::MaterialId wool, fleece, skin, eye, horn, bell, strap;
};
// What makes a surface wool, skin, an eye or horn. See docs/hair.md, skin.md, eyes.md and surfaces.md.
// Without `lobes` the same animal draws with the stock surface, for comparison.
inline Finish finish(render::MeshBuilder& b, bool lobes) {
    const auto m = maps(b);
    render::Material wool{.name = "Wool", .roughness = .55f, .cutoff = .35f, .doubleSided = true};
    render::Material fleece{.name = "Fleece", .base = {.42f, .38f, .31f, 1}, .roughness = .7f};
    render::Material skin{.name = "Skin", .roughness = .55f, .normalScale = .5f, .doubleSided = false};
    render::Material eye{.name = "Eye", .roughness = .5f};
    render::Material horn{.name = "Horn", .roughness = .65f};
    render::Material bell{.name = "Bell", .base = {.78f, .52f, .22f, 1}, .roughness = .32f, .metallic = 1};
    render::Material strap{.name = "Strap", .base = {.16f, .05f, .03f, 1}, .roughness = .6f};
    if (lobes) {
        wool.lobes = {.ior = 1.55f, .hair = .012f, .hairAcross = .5f};
        fleece.lobes = {.ior = 1.55f, .hair = .012f, .hairAcross = .6f};
        skin.coat = .2f; // The oil on it.
        skin.lobes = {.coatRoughness = .35f, .scatter = 1, .scatterDistance = {.0014f, .0005f, .0003f}};
        eye.lobes = {.ior = 1.336f, .iris = .5f * iris};
        horn.coat = .5f;
        horn.lobes = {.coatRoughness = .22f};
        bell.lobes = {.anisotropy = .7f};
    }
    return {b.material(wool, {.albedo = m.wool, .orm = m.depth}), b.material(fleece), b.material(skin, {.albedo = m.skin, .normal = m.bumps}),
            b.material(eye, {.albedo = m.eye}), b.material(horn, {.albedo = m.horn}), b.material(bell), b.material(strap)};
}

// The trunk under the wool: an egg with soft lumps.
inline vec3 trunk(float u, float v) {
    const float a = 2 * pi * u, c = pi * v;
    const vec3 d(std::sin(c) * std::cos(a), std::sin(c) * std::sin(a), -std::cos(c));
    const float lumps = std::sin(9 * d.x + 1) * std::sin(8 * d.y + 2) * std::sin(13 * d.z);
    return vec3(0, .66f + .05f * d.z, 0) + d * vec3(.215f, .225f, .40f) * (1 + .035f * lumps);
}
// `count` places on a surface between two of its rings, given a share of the way for each.
inline auto spread(const Shape& at, std::uint32_t seed, const std::function<float(float)>& ring, unsigned count) {
    return [=](unsigned i, vec3& p, vec3& n) {
        const float u = std::fmod(float(i) * .6180340f + .012f * ground::hash(i, 8, seed), 1.f);
        const float v = std::clamp(ring((float(i) + 3 * ground::hash(i, 9, seed)) / float(count + 3)), .004f, .996f);
        p = at(u, v);
        n = slope(at, u, v, .004f, .004f).normal;
        return glm::length(n) > .5f;
    };
}

class Ram {
    stage::Model trunkModel, headModel;
    stage::Object trunkAt, headAt;
    mat4 at{1};
    vec2 look{0}; // Yaw and pitch of the head, in radians.
    float time = 0;

  public:
    Ram() = default;
    Ram(stage::Stage& stage, const mat4& place, bool lobes) : at(place) {
        {
            render::MeshBuilder b;
            const auto f = finish(b, lobes);
            (void)b.mesh(b.geometry(surface(64, 48, trunk)), f.fleece);
            render::Geometry fur, skin, hooves;
            // Evenly over the egg: equal steps of the cosine cover equal parts of a ball.
            wool(fur, 6500, 5, .060f, spread(trunk, 5, [](float t) { return std::acos(1 - 2 * t) / pi; }, 6500));
            const auto throat = [](float t) { return glm::mix(vec3(0, .70f, .24f), vec3(0, .872f, .352f), t); };
            const auto round = [&](float u, float v) {
                const float a = 2 * pi * u, r = v < .9f ? glm::mix(.155f, .078f, v / .9f) : .078f * std::sqrt(std::max(0.f, 1 - std::pow((v - .9f) / .1f, 2.f)));
                return throat(v) + vec3(r * std::cos(a), -.45f * r * std::sin(a), r * std::sin(a));
            };
            (void)b.mesh(b.geometry(surface(40, 16, round)), f.fleece);
            wool(fur, 1500, 6, .050f, spread(round, 6, [](float t) { return .99f * t; }, 1500));
            for (const vec2 foot : {vec2(.105f, .24f), vec2(-.105f, .24f), vec2(.11f, -.25f), vec2(-.11f, -.25f)}) {
                const float x = foot.x, z = foot.y, back = z < 0 ? 1.f : 0.f;
                const auto line = [=](float t) { return vec3(x * (1 - .12f * t), .52f * (1 - t) + .045f, z - back * .045f * std::sin(pi * t)); };
                const auto thick = [](float t) {
                    const float r = glm::mix(.046f, .0185f, std::sqrt(std::clamp(t, 0.f, 1.f))) + .0065f * std::exp(-std::pow((t - .52f) / .08f, 2.f)) + .005f * std::exp(-std::pow((t - .95f) / .05f, 2.f));
                    return vec2(r, r * 1.12f);
                };
                append(skin, tube(24, 28, line, thick, vec3(1, 0, 0), {2, 6}));
                wool(fur, 160, 8, .040f, spread([=](float u, float t) {
                    const float a = 2 * pi * u;
                    return line(t) + thick(t).x * vec3(std::cos(a), 0, std::sin(a));
                }, 8, [](float t) { return .05f + .25f * t; }, 160));
                append(hooves, surface(24, 10, [=](float u, float v) {
                    const float a = 2 * pi * u, r = v < .85f ? glm::mix(.020f, .031f, v / .85f) : .031f * (1 - (v - .85f) / .15f);
                    return vec3(x * .88f + r * std::cos(a), .052f * (1 - std::min(v / .85f, 1.f)), z + .006f - r * 1.15f * std::sin(a));
                }));
            }
            (void)b.mesh(b.geometry(std::move(fur)), f.wool);
            (void)b.mesh(b.geometry(std::move(skin)), f.skin);
            (void)b.mesh(b.geometry(std::move(hooves)), f.horn);
            // A strap with a brass bell.
            const mat4 collar = glm::rotate(glm::translate(mat4(1), vec3(0, .800f, .318f)), .62f, vec3(1, 0, 0));
            (void)b.mesh(b.geometry(tube(12, 64, [](float t) { return .146f * vec3(std::cos(2 * pi * t), 0, std::sin(2 * pi * t)); },
                                         [](float) { return vec2(.013f, .004f); }, vec3(0, 1, 0))), f.strap, collar);
            (void)b.mesh(b.geometry(surface(40, 24, [](float u, float v) {
                constexpr std::array<float, 7> r{0, .018f, .024f, .027f, .034f, .038f, .030f}, y{.062f, .060f, .045f, .025f, .008f, 0, .004f};
                const float a = 2 * pi * u, wide = std::max(0.f, along(r, v));
                return vec3(wide * std::cos(a), along(y, v), -wide * std::sin(a));
            })), f.bell, glm::translate(mat4(1), vec3(0, .652f, .444f)));
            trunkModel = stage.load(b.finish(), "Ram");
        }
        {
            render::MeshBuilder b;
            const auto f = finish(b, lobes);
            render::Geometry skin = surface(96, 96, face, {3, 3}, blush), fur, horns;
            // An ear: a leaf, 4 mm thick, bent round its length.
            const auto ear = surface(24, 32, [](float u, float v) {
                const float a = 2 * pi * u, w = .026f * std::pow(std::max(0.f, std::sin(pi * (.06f + .94f * v))), .8f);
                const float x = w * std::cos(a), bend = 11 * x * x;
                return vec3(.054f + .115f * v, .034f - .030f * v - .05f * v * v + x, -.004f - bend + (.0020f * (1 - .5f * v)) * std::sin(a));
            }, {1, 1}, [](vec3) { return vec3(1, .82f, .78f); });
            append(skin, ear), append(skin, ear, mirrored);
            const auto lid = tube(16, 48, [](float t) {
                const float a = 2 * pi * t;
                return vec3(.0158f * std::cos(a), .0108f * std::sin(a), .0046f - .004f * std::cos(a) * std::cos(a));
            }, [](float) { return vec2(.0040f, .0030f); }, vec3(0, 0, 1), {1, 3}, [](vec3) { return vec3(.80f, .56f, .50f); });
            const mat4 socket = glm::rotate(glm::translate(mat4(1), eyeAt), 1.12f, vec3(0, 1, 0));
            append(skin, lid, socket), append(skin, lid, mirrored * socket);
            const auto horn = tube(28, 96, [](float t) {
                const float a = 1.9f - 5.3f * t, r = .066f - .022f * t;
                return vec3(.034f + .045f * t + .050f * t * t, .030f + r * std::sin(a), -.030f - r * std::cos(a));
            }, [](float t) {
                const float r = .0320f * std::pow(1 - std::clamp(t, 0.f, 1.f), .75f) + .0008f;
                return vec2(r, r * 1.15f) * (1 + .055f * std::sin(2 * pi * 20 * t));
            }, vec3(1, 0, 0), {1, 2.5f});
            append(horns, horn), append(horns, horn, mirrored);
            const auto top = spread(face, 7, [](float t) { return .03f + .43f * t; }, 1500);
            wool(fur, 1500, 7, .036f, [&](unsigned i, vec3& p, vec3& n) {
                return top(i, p, n) && p.y > .018f + .9f * std::max(0.f, p.z - .02f) && glm::distance(vec3(std::abs(p.x), p.y, p.z), eyeAt) > .036f;
            });
            (void)b.mesh(b.geometry(std::move(skin)), f.skin);
            (void)b.mesh(b.geometry(std::move(fur)), f.wool);
            (void)b.mesh(b.geometry(std::move(horns)), f.horn);
            // The front of an eyeball with its cornea.
            constexpr float radius = .0148f;
            const auto ball = surface(48, 32, [](float u, float v) {
                const float a = 2 * pi * u, r = .97f * v, q = std::max(0.f, 1 - (r / iris) * (r / iris));
                return radius * vec3(r * std::cos(a), r * std::sin(a), std::sqrt(1 - r * r) + .11f * q * q);
            });
            for (const float s : {1.f, -1.f}) {
                auto one = ball;
                for (auto& v : one.vertices) { // Seen from the front, with u to the right and v down.
                    v.uv = vec2(.5f + .5f * v.position.x / radius, .5f - .5f * v.position.y / radius);
                    const vec3 t = vec3(1, 0, 0) - v.normal * v.normal.x;
                    v.tangent = vec4(glm::normalize(t), -1);
                }
                const mat4 looking = glm::rotate(glm::translate(mat4(1), eyeAt * vec3(s, 1, 1)), 1.12f * s, vec3(0, 1, 0));
                (void)b.mesh(b.geometry(std::move(one)), f.eye, glm::translate(looking, vec3(0, 0, -.0086f)));
            }
            headModel = stage.load(b.finish(), "Ram's head");
        }
        if (lobes) {
            (void)stage.bakeThickness(headModel, "Skin", .02f); // The sun shines through the ears.
            (void)stage.fitCornea(headModel, "Eye");
        }
        trunkAt = stage.spawn(trunkModel, at);
        headAt = stage.spawn(headModel, head());
    }
    [[nodiscard]] mat4 head() const {
        const float chew = .02f * std::sin(5 * time) * std::max(0.f, std::sin(.7f * time));
        return glm::rotate(glm::rotate(glm::translate(at, neck), look.x, vec3(0, 1, 0)), .30f - look.y + chew, vec3(1, 0, 0));
    }
    // Turn the head towards a point of the world, within the limits of the neck.
    void update(stage::Stage& stage, vec3 watched, float seconds) {
        time += seconds;
        const vec3 to = vec3(glm::inverse(at) * vec4(watched, 1)) - neck;
        const vec2 want{glm::clamp(std::atan2(to.x, to.z), -1.1f, 1.1f), glm::clamp(std::atan2(to.y, glm::length(vec2(to.x, to.z))), -.5f, .4f)};
        look += (want - look) * (1 - std::exp(-2.5f * seconds));
        (void)stage.move(headAt, head());
    }
};
} // namespace ram
