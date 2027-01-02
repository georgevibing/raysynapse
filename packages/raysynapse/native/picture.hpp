#pragma once
// Converts images of a web page to engine textures.
#include <raysynapse/render/map-charges.hpp>
#include <raysynapse/render/scene.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

namespace package {
// Weights of the texels 2i, 2i + 1 and 2i + 2 in texel `i` of the next mip level, along one axis of `size` texels. An odd
// size 2n + 1 is divided among n texels, so each covers 2 + 1/n texels.
struct Footprint {
    unsigned count;
    std::array<float, 3> weight;
};
inline Footprint footprint(unsigned i, unsigned size) {
    if (size == 1)
        return {1, {1, 0, 0}};
    if (size % 2 == 0)
        return {2, {.5f, .5f, 0}};
    const unsigned half = size / 2;
    const auto whole = float(size);
    return {3, {float(half - i) / whole, float(half) / whole, float(i + 1) / whole}};
}

// A full mip chain of 8-bit RGBA. Each texel is the average of the area that it covers. Colours are averaged in linear
// light with alpha as the weight, so transparent texels do not tint a cut-out edge. Where all texels are transparent, the
// unweighted average keeps their colour. Normals stay unit length. src/images.ts checks the size against the device.
inline raysynapse::render::Texture picture(std::string name, unsigned width, unsigned height, std::uintptr_t pixels, raysynapse::stage::Map map) {
    const bool colour = map == raysynapse::stage::Map::colour;
    const auto format = colour ? raysynapse::render::Format::srgb8 : raysynapse::render::Format::rgba8;
    raysynapse::render::map_detail::validateSize(width, height, 1, format, name); // The chain has to fit in a 32-bit size.
    raysynapse::render::Texture out{std::move(name), width, height, 1, format, {}};
    out.bytes.reserve(std::size_t(raysynapse::render::textureByteSize(format, width, height, unsigned(std::bit_width(std::max(width, height))))));
    const auto source = std::span(reinterpret_cast<const std::uint8_t*>(pixels), std::size_t(width) * height * 4);
    out.bytes.assign(source.begin(), source.end());
    static const auto linear = [] {
        std::array<float, 256> table{};
        for (unsigned i = 0; i < 256; ++i) {
            const float c = float(i) / 255;
            table[i] = c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    const auto byte = [](float x) { return std::uint8_t(std::clamp(x, 0.f, 1.f) * 255 + .5f); };
    std::size_t from = 0;
    while (width > 1 || height > 1) {
        const unsigned w = std::max(1u, width / 2), h = std::max(1u, height / 2);
        const auto to = out.bytes.size();
        out.bytes.resize(to + std::size_t(w) * h * 4);
        for (unsigned y = 0; y < h; ++y) {
            const auto down = footprint(y, height);
            for (unsigned x = 0; x < w; ++x) {
                const auto across = footprint(x, width);
                glm::vec4 sum(0);
                glm::vec3 unweighted(0);
                for (unsigned j = 0; j < down.count; ++j)
                    for (unsigned i = 0; i < across.count; ++i) {
                        const auto* p = &out.bytes[from + (std::size_t(y * 2 + j) * width + x * 2 + i) * 4];
                        const float share = down.weight[j] * across.weight[i];
                        if (colour) {
                            const float alpha = p[3] / 255.f;
                            const glm::vec3 light(linear[p[0]], linear[p[1]], linear[p[2]]);
                            sum += share * glm::vec4(light * alpha, alpha);
                            unweighted += share * light;
                        } else {
                            sum += share * (glm::vec4(p[0], p[1], p[2], p[3]) / 255.f);
                        }
                    }
                if (colour)
                    sum = glm::vec4(sum.w > 0 ? glm::vec3(sum) / sum.w : unweighted, sum.w);
                if (map == raysynapse::stage::Map::normal) {
                    const auto n = glm::vec3(sum) * 2.f - 1.f;
                    if (const float length = glm::length(n); length > 1e-4f)
                        sum = glm::vec4(n / length * .5f + .5f, sum.w);
                }
                if (colour)
                    for (int c = 0; c < 3; ++c)
                        sum[c] = sum[c] <= .0031308f ? sum[c] * 12.92f : 1.055f * std::pow(sum[c], 1 / 2.4f) - .055f;
                for (int c = 0; c < 4; ++c)
                    out.bytes[to + (std::size_t(y) * w + x) * 4 + std::size_t(c)] = byte(sum[c]);
            }
        }
        from = to;
        width = w;
        height = h;
        ++out.levels;
    }
    return out;
}
} // namespace package
