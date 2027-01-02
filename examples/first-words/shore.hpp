// SPDX-License-Identifier: MIT
// The set: a wet boardwalk over still water, lanterns and lights on the far shore, all procedural. The
// sky is the panorama of Salt Flats.
#pragma once
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/paths.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace shore {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;
constexpr float water = -.55f, half = 1.15f; // Height of the water and half the width of the walk in metres.
constexpr float from = -15, to = 5;          // Extent of the walk along z.
constexpr std::array lanterns{vec3(-1.16f, 1.11f, -3.9f), vec3(1.16f, 1.11f, -6.5f), vec3(-1.16f, 1.11f, -9.1f), vec3(1.16f, 1.11f, -11.7f), vec3(-1.16f, 1.11f, -14.3f)}; // On posts.

inline float chance(std::uint32_t n) { // Hash of n to [0, 1).
    n = (n ^ 61) ^ (n >> 16), n *= 9, n ^= n >> 4, n *= 0x27d4eb2du, n ^= n >> 15;
    return float(n & 0xffffff) / float(0x1000000);
}
// Tileable value noise with a period of `side` cells.
inline float noise(vec2 p, int side, std::uint32_t seed) {
    const vec2 cell = glm::floor(p), f = p - cell, u = f * f * (3.f - 2.f * f);
    const auto at = [&](int x, int y) { return chance(std::uint32_t(((int(cell.x) + x) % side + side) % side * 7919 + ((int(cell.y) + y) % side + side) % side * 104729) + seed); };
    return glm::mix(glm::mix(at(0, 0), at(1, 0), u.x), glm::mix(at(0, 1), at(1, 1), u.x), u.y);
}
// Square RGBA texture with its mip chain.
inline render::Texture picture(std::string name, int side, bool colour, std::vector<std::uint8_t> pixels) {
    render::Texture t{.name = std::move(name), .width = std::uint32_t(side), .height = std::uint32_t(side), .levels = 1,
                      .format = colour ? render::Format::srgb8 : render::Format::rgba8, .bytes = std::move(pixels)};
    for (std::size_t last = 0, wide = std::size_t(side); wide > 1; ++t.levels) {
        const std::size_t next = t.bytes.size(), small = wide / 2;
        t.bytes.resize(next + small * small * 4);
        for (std::size_t y = 0; y < small; ++y)
            for (std::size_t x = 0; x < small * 4; ++x) {
                const std::size_t a = last + y * 2 * wide * 4 + x / 4 * 8 + x % 4;
                t.bytes[next + y * small * 4 + x] = std::uint8_t((t.bytes[a] + t.bytes[a + 4] + t.bytes[a + wide * 4] + t.bytes[a + wide * 4 + 4] + 2) / 4);
            }
        last = next, wide = small;
    }
    return t;
}
template <class Height> render::Texture normals(std::string name, int side, float strength, bool repeat, const Height& height) {
    std::vector<std::uint8_t> pixels(std::size_t(side) * std::size_t(side) * 4);
    const auto h = [&](int x, int y) { return repeat ? height((x + side) % side, (y + side) % side) : height(std::clamp(x, 0, side - 1), std::clamp(y, 0, side - 1)); };
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const vec3 n = .5f + .5f * glm::normalize(vec3((h(x - 1, y) - h(x + 1, y)) * strength, (h(x, y - 1) - h(x, y + 1)) * strength, 1));
            auto* p = &pixels[std::size_t(y * side + x) * 4];
            p[0] = std::uint8_t(n.x * 255 + .5f), p[1] = std::uint8_t(n.y * 255 + .5f), p[2] = std::uint8_t(n.z * 255 + .5f), p[3] = 255;
        }
    return picture(std::move(name), side, false, std::move(pixels));
}

inline render::Scene make() {
    render::MeshBuilder b;
    // Eight planks per texture, stacked along y, with the grain along x.
    constexpr int side = 512, rows = 8;
    const auto grain = [](int x, int y) {
        const int plank = y * rows / side;
        const vec2 p(float(x) / side, float(y) / side);
        const float bend = .06f * noise(p * vec2(4, 16), 16, std::uint32_t(plank) * 77);
        return .55f * noise(vec2(p.x * 8, (p.y + bend) * 128), 128, std::uint32_t(plank) * 31) + .3f * noise(vec2(p.x * 32, p.y * 256), 256, 5) + .15f * noise(p * 32.f, 32, 9);
    };
    std::vector<std::uint8_t> wood(side * side * 4), wet(side * side * 4);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const int plank = y * rows / side;
            const float g = grain(x, y), age = .75f + .5f * chance(std::uint32_t(plank) + 400);
            const vec3 c = glm::clamp(glm::mix(vec3(.23f, .17f, .13f), vec3(.50f, .41f, .33f), g) * age, 0.f, 1.f);
            // Puddles.
            const float pool = glm::smoothstep(.42f, .62f, noise(vec2(float(x), float(y)) / float(side) * 6.f, 6, 21) + .16f * (1 - g));
            auto *p = &wood[std::size_t(y * side + x) * 4], *q = &wet[std::size_t(y * side + x) * 4];
            for (int k = 0; k < 3; ++k)
                p[k] = std::uint8_t(255 * c[k] * glm::mix(1.f, .55f, pool));
            p[3] = q[0] = q[3] = 255, q[1] = std::uint8_t(255 * glm::mix(.62f + .2f * g, .1f, pool)), q[2] = 0;
        }
    const auto colour = b.texture(picture("wood", side, true, std::move(wood))), bumps = b.texture(normals("grain", side, 1.6f, false, grain));
    const auto planks = b.material({.name = "Planks", .roughness = 1}, {.albedo = colour, .normal = bumps, .orm = b.texture(picture("wet", side, false, std::move(wet)))});
    const auto timber = b.material({.name = "Timber", .base = {.42f, .36f, .31f, 1}, .roughness = .72f, .normalScale = 1.6f}, {.albedo = colour, .normal = bumps});
    const auto rope = b.material({.name = "Rope", .base = {.30f, .24f, .17f, 1}, .roughness = .9f});
    const auto iron = b.material({.name = "Iron", .base = {.03f, .03f, .033f, 1}, .roughness = .45f, .metallic = .6f});
    const auto flame = b.material({.name = "Flame", .base = {1, .6f, .25f, 1}, .emissive = {26, 11, 3.2f}});
    const auto window = b.material({.name = "Far lights", .base = {1, .7f, .4f, 1}, .emissive = {30, 16, 6}});
    const auto hills = b.material({.name = "Hills", .base = {.018f, .022f, .028f, 1}, .roughness = 1});

    render::Geometry deck;
    constexpr float deep = .145f, gap = .009f;
    std::uint32_t n = 0;
    for (float z = from; z < to; z += deep + gap, ++n) {
        const float left = -half - .05f * chance(n * 3), right = half + .05f * chance(n * 3 + 1), top = .004f * chance(n * 3 + 2), tilt = .006f * (chance(n + 900) - .5f);
        auto board = render::box(right - left, .04f, deep);
        const float row = float(std::uint32_t(chance(n + 50) * rows)), along = chance(n + 70);
        for (auto& v : board.vertices) {
            v.uv = {v.position.x / 2.4f + along, (row + glm::clamp(v.position.z / deep + .5f, .02f, .98f)) / rows};
            v.position += vec3((left + right) / 2, top - .02f + tilt * v.position.x, z + deep / 2);
        }
        const auto first = std::uint32_t(deck.vertices.size());
        deck.vertices.insert(deck.vertices.end(), board.vertices.begin(), board.vertices.end());
        for (const auto i : board.indices)
            deck.indices.push_back(first + i);
    }
    (void)b.mesh(std::move(deck), planks);
    const auto put = [&](render::Geometry g, const auto& finish, vec3 at) { (void)b.mesh(std::move(g), finish, glm::translate(mat4(1), at)); };
    put(render::box(.12f, .16f, to - from), timber, {-half + .12f, -.12f, (from + to) / 2}), put(render::box(.12f, .16f, to - from), timber, {half - .12f, -.12f, (from + to) / 2});
    for (int s = -1; s <= 1; s += 2) {
        std::vector<vec3> way;
        for (float z = from + .7f; z < to; z += 2.6f) {
            auto post = render::cylinder(.062f, .07f, 2.1f, 24);
            for (auto& v : post.vertices) // The grain runs along the post, and one plank of the texture wraps around it.
                v.uv = {v.position.y / 1.7f + z, (std::floor(chance(std::uint32_t(z * 10 + 900)) * rows) + .03f + .94f * std::abs(v.uv.x * 2 - 1)) / rows};
            render::recomputeFrames(post);
            put(std::move(post), timber, {float(s) * (half + .01f), -.05f, z});
            for (int i = 0; i < 12 && z + 2.6f < to; ++i) {
                const float u = float(i) / 12;
                way.push_back({float(s) * (half + .01f), .86f - .28f * 4 * u * (1 - u), z + 2.6f * u});
            }
        }
        (void)b.mesh(render::tube(way, .017f, 8), rope);
    }
    for (const auto& at : lanterns) {
        put(render::sphere(.034f, 16, 10), flame, at);
        put(render::cylinder(.055f, .075f, .02f, 16), iron, at - vec3(0, .09f, 0)), put(render::cone(.085f, .06f, 16), iron, at + vec3(0, .12f, 0));
        for (int i = 0; i < 4; ++i) {
            const float a = glm::half_pi<float>() * (float(i) + .5f);
            put(render::cylinder(.004f, .004f, .18f, 6), iron, at + vec3(std::cos(a) * .058f, 0, std::sin(a) * .058f));
        }
    }
    // Hills all round, 300 metres away, with a village on them.
    render::Geometry land;
    constexpr unsigned steps = 240;
    for (unsigned i = 0; i <= steps; ++i) {
        const float a = glm::two_pi<float>() * float(i) / steps, u = float(i) / steps;
        const float high = 5 + 19 * noise(vec2(u * 9, 0), 9, 3) + 9 * noise(vec2(u * 27, 0), 27, 4) + 2.2f * noise(vec2(u * 120, 0), 120, 6);
        const vec3 out(std::sin(a), 0, std::cos(a));
        for (const float y : {water - 1.f, water + high})
            land.vertices.push_back({.position = out * 300.f + vec3(0, y, 0), .normal = -out, .tangent = {out.z, 0, -out.x, 1}});
        if (i)
            for (const auto k : {0u, 1u, 2u, 2u, 1u, 3u})
                land.indices.push_back((i - 1) * 2 + k);
    }
    (void)b.mesh(std::move(land), hills);
    for (std::uint32_t i = 0; i < 46; ++i) {
        const float a = glm::pi<float>() + (chance(i + 2000) - .5f) * 1.5f;
        put(render::sphere(.22f + .3f * chance(i + 2200), 8, 6), window, vec3(std::sin(a), 0, std::cos(a)) * 292.f + vec3(0, water + .8f + 7 * chance(i + 2100) * chance(i + 2300), 0));
    }
    return b.finish();
}

inline render::Scene lake() {
    render::MeshBuilder b;
    // Ripples: waves with whole numbers of periods, so the texture tiles.
    constexpr int side = 256;
    const auto ripple = [](int x, int y) {
        const vec2 p = glm::two_pi<float>() * vec2(float(x), float(y)) / float(side);
        float h = 0;
        for (const auto& w : {vec4(1, 3, .9f, 0), vec4(-2, 5, .55f, 1), vec4(4, 3, .4f, 2), vec4(3, -7, .3f, 4), vec4(-8, 5, .2f, 3), vec4(7, 9, .15f, 5)})
            h += w.z * std::sin(w.x * p.x + w.y * p.y + w.w);
        return h;
    };
    const auto still = b.material({.name = "Water", .base = {.012f, .018f, .021f, 1}, .roughness = .045f, .normalScale = .55f}, {.normal = b.texture(normals("ripples", side, .9f, true, ripple))});
    auto sheet = render::plane(640, 640, 8, 8);
    for (auto& v : sheet.vertices)
        v.uv *= 320.f; // Two metres a picture.
    (void)b.mesh(std::move(sheet), still, glm::rotate(glm::translate(mat4(1), vec3(0, water, 0)), -glm::half_pi<float>(), vec3(1, 0, 0)));
    return b.finish();
}
} // namespace shore
