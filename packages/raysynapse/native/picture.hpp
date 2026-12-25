#pragma once
// Pictures of a page as textures of the engine.
#include <engine/render/scene.hpp>
#include <engine/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace package {
// A full mip chain of 8-bit RGBA. Colours average in linear light and normals stay unit length.
inline engine::render::Texture picture(std::string name, unsigned width, unsigned height, std::uintptr_t pixels, engine::stage::Map map) {
    if (!width || !height || width > 16384 || height > 16384)
        throw std::invalid_argument("An image needs 1 to 16384 pixels on each side");
    engine::render::Texture out{std::move(name), width, height, 1, map == engine::stage::Map::colour ? engine::render::Format::srgb8 : engine::render::Format::rgba8, {}};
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
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                glm::vec4 sum(0);
                for (unsigned k = 0; k < 4; ++k) {
                    const auto* p = &out.bytes[from + (std::size_t(std::min(y * 2 + k / 2, height - 1)) * width +
                                                       std::min(x * 2 + k % 2, width - 1)) * 4];
                    sum += map == engine::stage::Map::colour ? glm::vec4(linear[p[0]], linear[p[1]], linear[p[2]], p[3] / 255.f)
                                                     : glm::vec4(p[0], p[1], p[2], p[3]) / 255.f;
                }
                sum /= 4.f;
                if (map == engine::stage::Map::normal) {
                    const auto n = glm::vec3(sum) * 2.f - 1.f;
                    if (const float length = glm::length(n); length > 1e-4f)
                        sum = glm::vec4(n / length * .5f + .5f, sum.w);
                }
                if (map == engine::stage::Map::colour)
                    for (int c = 0; c < 3; ++c)
                        sum[c] = sum[c] <= .0031308f ? sum[c] * 12.92f : 1.055f * std::pow(sum[c], 1 / 2.4f) - .055f;
                for (int c = 0; c < 4; ++c)
                    out.bytes[to + (std::size_t(y) * w + x) * 4 + std::size_t(c)] = byte(sum[c]);
            }
        from = to;
        width = w;
        height = h;
        ++out.levels;
    }
    return out;
}
} // namespace package
