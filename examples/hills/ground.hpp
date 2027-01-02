// SPDX-License-Identifier: MIT
// The Hills ground layers: grass, rock, path and dry earth, in the order of the weight map's
// red, green, blue and alpha. Each is a 128 x 128 base colour, normal and ORM image this file
// generates when the game starts, with a full mip chain. Nothing is loaded from disk.
#pragma once
#include <raysynapse/render/terrain-layers.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ground {
using namespace raysynapse;
constexpr std::uint32_t side = 128;

inline float hash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffu) / 65535.f;
}
// Value noise that repeats every `period` cells, so each image tiles.
inline float noise(float x, float y, int period, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
    const auto at = [&](int a, int b) {
        return hash(std::uint32_t((a % period + period) % period), std::uint32_t((b % period + period) % period), seed);
    };
    const int ix = int(fx), iy = int(fy);
    const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    return (at(ix, iy) * (1 - sx) + at(ix + 1, iy) * sx) * (1 - sy) + (at(ix, iy + 1) * (1 - sx) + at(ix + 1, iy + 1) * sx) * sy;
}
// Octaves of noise over the whole image, from `cells` cells a side.
inline float fractal(std::uint32_t x, std::uint32_t y, int cells, std::uint32_t seed) {
    float sum = 0, weight = .5f, total = 0;
    for (int o = 0; o < 4; ++o, cells *= 2, weight *= .5f) {
        sum += weight * noise(float(x) * float(cells) / side, float(y) * float(cells) / side, cells, seed + std::uint32_t(o));
        total += weight;
    }
    return sum / total;
}

inline render::Texture mipped(std::string name, render::Format format, std::vector<glm::vec4> top, bool normal) {
    render::Texture t{std::move(name), side, side, 0, format, {}};
    for (std::uint32_t s = side;; s /= 2) {
        for (const auto& v : top) {
            const glm::vec4 c = normal ? glm::vec4(glm::normalize(glm::vec3(v)) * .5f + .5f, 1) : v;
            for (int k = 0; k < 4; ++k)
                t.bytes.push_back(std::uint8_t(std::lround(std::clamp(c[k], 0.f, 1.f) * 255)));
        }
        ++t.levels;
        if (s == 1)
            return t;
        std::vector<glm::vec4> next(std::size_t(s / 2) * (s / 2));
        for (std::uint32_t y = 0; y < s / 2; ++y)
            for (std::uint32_t x = 0; x < s / 2; ++x)
                next[std::size_t(y) * (s / 2) + x] =
                    (top[std::size_t(2 * y) * s + 2 * x] + top[std::size_t(2 * y) * s + 2 * x + 1] +
                     top[std::size_t(2 * y + 1) * s + 2 * x] + top[std::size_t(2 * y + 1) * s + 2 * x + 1]) / 4.f;
        top = std::move(next);
    }
}

// One layer from a height (in texels), colour, roughness and occlusion for each texel.
template <class Texel> render::Material layer(render::TerrainLayers& out, const std::string& name, float bump, Texel texel) {
    std::vector<float> height(std::size_t(side) * side);
    std::vector<glm::vec4> albedo, orm;
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto t = texel(x, y);
            height[std::size_t(y) * side + x] = t.height;
            albedo.push_back(glm::vec4(t.color, 1));
            orm.push_back(glm::vec4(t.occlusion, t.roughness, 0, 1));
        }
    std::vector<glm::vec4> normal;
    for (std::uint32_t y = 0; y < side; ++y)
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto h = [&](std::uint32_t u, std::uint32_t v) { return height[std::size_t(v % side) * side + u % side]; };
            // +x follows u and +y follows v, as the stock surface reads a normal map.
            const float du = (h(x + 1, y) - h(x + side - 1, y)) * .5f * bump, dv = (h(x, y + 1) - h(x, y + side - 1)) * .5f * bump;
            normal.push_back(glm::vec4(-du, -dv, 1, 1));
        }
    const int first = int(out.textures.size());
    out.textures.push_back(mipped(name + " colour", render::Format::srgb8, std::move(albedo), false));
    out.textures.push_back(mipped(name + " normal", render::Format::rgba8, std::move(normal), true));
    out.textures.push_back(mipped(name + " orm", render::Format::rgba8, std::move(orm), false));
    return {.name = name, .roughness = 1, .albedo = first, .normal = first + 1, .orm = first + 2};
}
struct Texel {
    float height;
    glm::vec3 color;
    float roughness, occlusion;
};

inline render::TerrainLayers layers() {
    render::TerrainLayers out;
    // Grass: blades of a few texels over a mottled green, 2 m a repeat.
    out.layers.push_back({layer(out, "grass", 1.1f, [](std::uint32_t x, std::uint32_t y) {
                              const float patch = fractal(x, y, 4, 11), blade = hash(x, y, 12);
                              const float h = blade * .8f + fractal(x, y, 16, 13) * 1.5f;
                              const glm::vec3 c = glm::mix(glm::vec3(.07f, .16f, .04f), glm::vec3(.2f, .3f, .08f), patch) *
                                                  (.8f + .35f * blade);
                              return Texel{h, c, .9f, .75f + .25f * blade};
                          }),
                          2});
    // Rock: broken boulders with a few warped cracks, 4 m a repeat.
    out.layers.push_back({layer(out, "rock", 2.2f, [](std::uint32_t x, std::uint32_t y) {
                              const float bands = std::sin((float(y) + 40 * fractal(x, y, 2, 21)) * 6.2832f / 64);
                              const float crack = std::clamp(std::abs(bands) * 12 - 11, 0.f, 1.f);
                              const float grain = fractal(x, y, 8, 22);
                              const float h = grain * 3 - crack * 2;
                              const glm::vec3 c = glm::mix(glm::vec3(.25f, .24f, .22f), glm::vec3(.42f, .4f, .36f), grain) *
                                                  (1 - .5f * crack);
                              return Texel{h, c, .7f + .2f * grain, 1 - .45f * crack};
                          }),
                          4});
    // Path: packed earth with small stones, 1.5 m a repeat.
    out.layers.push_back({layer(out, "path", 1.4f, [](std::uint32_t x, std::uint32_t y) {
                              const float stone = std::clamp((fractal(x, y, 16, 31) - .58f) * 8, 0.f, 1.f);
                              const float dust = fractal(x, y, 8, 32);
                              const float h = stone * 2 + dust * .6f;
                              const glm::vec3 c = glm::mix(glm::vec3(.36f, .28f, .19f) * (.85f + .3f * dust),
                                                           glm::vec3(.46f, .44f, .4f), stone);
                              return Texel{h, c, .95f - .2f * stone, .8f + .2f * stone};
                          }),
                          1.5f});
    // Dry earth: cracked soil on the tops, 3 m a repeat.
    out.layers.push_back({layer(out, "dry earth", 1.6f, [](std::uint32_t x, std::uint32_t y) {
                              const float cells = fractal(x, y, 8, 41);
                              const float crack = std::clamp(1 - std::abs(cells - .5f) * 30, 0.f, 1.f);
                              const float h = cells * .8f - crack * 1.5f;
                              const glm::vec3 c = glm::vec3(.4f, .32f, .2f) * (.85f + .25f * fractal(x, y, 16, 42)) *
                                                  (1 - .55f * crack);
                              return Texel{h, c, .95f, 1 - .4f * crack};
                          }),
                          3});
    return out;
}
} // namespace ground
