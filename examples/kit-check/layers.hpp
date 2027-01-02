// SPDX-License-Identifier: MIT
// Fixtures for the terrain layer check (terrain.hpp): a courtyard set of four textured layers
// generated here (paving, gravel, moss, sand), a flat yard with a slope, and a path pattern.
// Nothing here ships: the textures are small procedural images made for the measurement.
#pragma once
#include <raysynapse/render/terrain-layers.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace layers {
using namespace raysynapse;
constexpr std::uint32_t side = 128; // Texels a side of every layer map.

inline float hash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffu) / 65535.f;
}
// Smooth value noise that wraps every `period` texels.
inline float noise(float x, float y, std::uint32_t period, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const auto at = [&](float a, float b) {
        return hash(std::uint32_t(int(a) % int(period) + int(period)) % period,
                    std::uint32_t(int(b) % int(period) + int(period)) % period, seed);
    };
    const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    return (at(fx, fy) * (1 - sx) + at(fx + 1, fy) * sx) * (1 - sy) + (at(fx, fy + 1) * (1 - sx) + at(fx + 1, fy + 1) * sx) * sy;
}

// A full mip chain by box filter. Normal maps are renormalized at each level.
inline render::Texture mipped(std::string name, render::Format format, std::vector<glm::vec4> top, bool normal) {
    render::Texture t{std::move(name), side, side, 0, format, {}};
    std::uint32_t s = side;
    for (;;) {
        for (const auto& v : top) {
            glm::vec4 c = v;
            if (normal)
                c = glm::vec4(glm::normalize(glm::vec3(c)) * .5f + .5f, 1);
            for (int k = 0; k < 4; ++k)
                t.bytes.push_back(std::uint8_t(std::lround(std::clamp(c[k], 0.f, 1.f) * 255)));
        }
        ++t.levels;
        if (s == 1)
            break;
        const std::uint32_t h = s / 2;
        std::vector<glm::vec4> next(std::size_t(h) * h);
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < h; ++x)
                next[std::size_t(y) * h + x] = (top[std::size_t(2 * y) * s + 2 * x] + top[std::size_t(2 * y) * s + 2 * x + 1] +
                                                top[std::size_t(2 * y + 1) * s + 2 * x] +
                                                top[std::size_t(2 * y + 1) * s + 2 * x + 1]) /
                                               4.f;
        top = std::move(next);
        s = h;
    }
    return t;
}

// One layer from a height field (texels, any scale), a colour and a roughness field.
struct Painted {
    std::vector<float> height, rough, occlusion;
    std::vector<glm::vec3> color;
};
inline Painted blank() {
    const std::size_t n = std::size_t(side) * side;
    return {std::vector<float>(n, 0), std::vector<float>(n, .8f), std::vector<float>(n, 1),
            std::vector<glm::vec3>(n, glm::vec3(.5f))};
}
// Adds the layer's three maps to `out` and returns their indices.
inline render::Material layer(render::TerrainLayers& out, const std::string& name, const Painted& p, float bump,
                              bool flip = false) {
    std::vector<glm::vec4> albedo, normal, orm;
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto h = [&](int dx, int dy) {
                return p.height[std::size_t((y + side + std::uint32_t(dy)) % side) * side + (x + side + std::uint32_t(dx)) % side];
            };
            const std::size_t i = std::size_t(y) * side + x;
            // +x of the map follows u and +y follows v, as the stock surface reads it.
            const float du = (h(1, 0) - h(-1, 0)) * .5f * bump, dv = (h(0, 1) - h(0, -1)) * .5f * bump;
            albedo.push_back(glm::vec4(p.color[i], 1));
            normal.push_back(glm::vec4(-du, flip ? dv : -dv, 1, 1));
            orm.push_back(glm::vec4(p.occlusion[i], p.rough[i], 0, 1));
        }
    const int first = int(out.textures.size());
    out.textures.push_back(mipped(name + " albedo", render::Format::srgb8, std::move(albedo), false));
    out.textures.push_back(mipped(name + " normal", render::Format::rgba8, std::move(normal), true));
    out.textures.push_back(mipped(name + " orm", render::Format::rgba8, std::move(orm), false));
    return {.name = name, .roughness = 1, .albedo = first, .normal = first + 1, .orm = first + 2};
}

// The courtyard: paving stones in a 2 m repeat, gravel in 1 m, moss in 3 m and sand in 4 m.
// `flip` turns the green channel of every normal map over, for the negative control.
inline render::TerrainLayers courtyard(bool flip = false) {
    render::TerrainLayers t;
    {
        auto p = blank();
        constexpr std::uint32_t stone = 32; // Four stones a repeat, 50 cm each.
        for (std::uint32_t y = 0; y < side; ++y)
            for (std::uint32_t x = 0; x < side; ++x) {
                const std::uint32_t row = y / stone, shift = row % 2 ? stone / 2 : 0;
                const std::uint32_t sx = (x + shift) % side, column = sx / stone;
                const float ex = float(std::min(sx % stone, stone - 1 - sx % stone)),
                            ey = float(std::min(y % stone, stone - 1 - y % stone));
                const float edge = std::min(ex, ey); // Texels from the grout.
                const float top = std::clamp((edge - 1.5f) / 4, 0.f, 1.f);
                const std::size_t i = std::size_t(y) * side + x;
                const float tone = .75f + .35f * hash(column, row, 7) + .1f * noise(float(x) / 8, float(y) / 8, 16, 3);
                p.height[i] = top * 3 + .4f * noise(float(x) / 4, float(y) / 4, 32, 5);
                p.color[i] = top > 0 ? glm::vec3(.46f, .42f, .37f) * tone : glm::vec3(.12f, .11f, .1f);
                p.rough[i] = top > 0 ? .7f + .15f * noise(float(x) / 6, float(y) / 6, 21, 9) : .95f;
                p.occlusion[i] = .55f + .45f * top;
            }
        t.layers.push_back({layer(t, "paving", p, .9f, flip), 2});
    }
    {
        auto p = blank();
        for (std::uint32_t y = 0; y < side; ++y)
            for (std::uint32_t x = 0; x < side; ++x) {
                const std::size_t i = std::size_t(y) * side + x;
                const float n = noise(float(x) / 3, float(y) / 3, 42, 11) * .6f + noise(float(x) / 1.5f, float(y) / 1.5f, 85, 12) * .4f;
                p.height[i] = n * 2.5f;
                p.color[i] = glm::vec3(.2f + .32f * n, .19f + .3f * n, .18f + .27f * n);
                p.rough[i] = .85f;
                p.occlusion[i] = .7f + .3f * n;
            }
        t.layers.push_back({layer(t, "gravel", p, 1.2f, flip), 1});
    }
    {
        auto p = blank();
        for (std::uint32_t y = 0; y < side; ++y)
            for (std::uint32_t x = 0; x < side; ++x) {
                const std::size_t i = std::size_t(y) * side + x;
                const float n = noise(float(x) / 10, float(y) / 10, 12, 21) * .7f + noise(float(x) / 3, float(y) / 3, 42, 22) * .3f;
                p.height[i] = n;
                p.color[i] = glm::vec3(.08f + .1f * n, .2f + .16f * n, .05f + .05f * n);
                p.rough[i] = .9f;
            }
        t.layers.push_back({layer(t, "moss", p, .8f, flip), 3});
    }
    {
        auto p = blank();
        for (std::uint32_t y = 0; y < side; ++y)
            for (std::uint32_t x = 0; x < side; ++x) {
                const std::size_t i = std::size_t(y) * side + x;
                const float ripple = std::sin(float(x + y / 3) * 6.2832f / 16) * .5f + .5f;
                const float n = noise(float(x) / 5, float(y) / 5, 25, 31);
                p.height[i] = ripple * .8f + n * .3f;
                p.color[i] = glm::vec3(.62f, .55f, .42f) * (.88f + .16f * n);
                p.rough[i] = .75f;
            }
        t.layers.push_back({layer(t, "sand", p, .6f, flip), 4});
    }
    return t;
}

// Four untextured layers of plain colours: the blend reference is then one colour a quadrant.
constexpr std::array<glm::vec3, 4> plainColors{{{.6f, .12f, .05f}, {.08f, .45f, .1f}, {.07f, .1f, .55f}, {.5f, .5f, .45f}}};
inline render::TerrainLayers plain() {
    render::TerrainLayers t;
    for (std::size_t k = 0; k < 4; ++k)
        t.layers.push_back({{.name = "plain " + std::to_string(k), .base = glm::vec4(plainColors[k], 1), .roughness = .8f}, 2});
    return t;
}
// The colour the layer program draws for 8-bit weights `w` of the plain layers.
inline glm::vec3 blended(const std::array<std::uint8_t, 4>& w) {
    float total = 0;
    glm::vec3 c(0);
    for (std::size_t k = 0; k < 4; ++k) {
        total += float(w[k]) / 255;
        c += float(w[k]) / 255 * plainColors[k];
    }
    return c / total;
}

// The yard: 97 by 97 samples at 50 cm, 48 m square. The near half is flat: four squares of one
// layer each (columns 0 to 47) beside a blend of all four (columns 48 to 96). From row 56 the
// far half rises at 25 degrees in paving.
constexpr std::uint32_t yard = 97;
constexpr float yardSpacing = .5f;
constexpr glm::vec3 yardOrigin{-400, 0, 400}; // Whole metres of every layer's tiling: the uv phase agrees.
inline float yardHeight(std::uint32_t, std::uint32_t r) {
    return r > 56 ? float(r - 56) * yardSpacing * std::tan(glm::radians(25.f)) : 0.f;
}
// Which layer is alone at a sample, or -1 in the blend and on the slope.
inline int yardSolo(std::uint32_t c, std::uint32_t r) {
    if (r >= 48)
        return -1;
    if (c >= 48)
        return -1;
    return int((c >= 24 ? 1 : 0) + (r >= 24 ? 2 : 0));
}
inline std::vector<std::uint8_t> yardWeights(bool) {
    std::vector<std::uint8_t> w;
    for (std::uint32_t r = 0; r < yard; ++r)
        for (std::uint32_t c = 0; c < yard; ++c) {
            std::array<std::uint8_t, 4> v{0, 0, 0, 0};
            const int solo = yardSolo(c, r);
            if (solo >= 0)
                v[std::size_t(solo)] = 255;
            else if (r < 48)
                v = {90, 60, 50, 55}; // A blend of all four.
            else
                v = {255, 0, 0, 0}; // The slope: paving.
            w.insert(w.end(), v.begin(), v.end());
        }
    return w;
}
inline std::vector<float> yardMetres() {
    std::vector<float> m;
    for (std::uint32_t r = 0; r < yard; ++r)
        for (std::uint32_t c = 0; c < yard; ++c)
            m.push_back(yardHeight(c, r));
    return m;
}
} // namespace layers
