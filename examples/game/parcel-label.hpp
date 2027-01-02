// SPDX-License-Identifier: MIT
// Original Night Line dispatch ticket. Drawn once at scene creation.
#pragma once

#include "font.hpp"

#include <raysynapse/render/roughness.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace shift::props {
inline void parcelMips(raysynapse::render::Texture& t) {
    // Average in linear light, including the ticket's entire 3x2 final footprint.
    if (t.levels != 1 || t.bytes.size() != std::size_t(t.width) * t.height * 4)
        throw std::logic_error("Expected one opaque RGBA parcel texture");
    std::array<float, 256> linear{};
    for (unsigned i = 0; i < linear.size(); ++i) {
        const float u = float(i) / 255;
        linear[i] = u <= .04045f ? u / 12.92f : std::pow((u + .055f) / 1.055f, 2.4f);
    }
    std::size_t start = 0;
    for (unsigned w = t.width, h = t.height; w > 1; w /= 2, h = std::max(1u, h / 2)) {
        const auto next = t.bytes.size();
        const unsigned cols = w == 3 ? 3 : 2, rows = std::min(h, 2u);
        if (w % cols || h % rows)
            throw std::logic_error("Parcel artwork needs even reductions or a final 3x2 tile");
        for (unsigned v = 0; v < h; v += rows)
            for (unsigned u = 0; u < w; u += cols) {
                for (unsigned c = 0; c < 3; ++c) {
                    float sum = 0;
                    for (unsigned y = v; y < v + rows; ++y)
                        for (unsigned a = u; a < u + cols; ++a)
                            sum += linear[t.bytes[start + 4 * (y * w + a) + c]];
                    const float mean = sum / float(rows * cols);
                    auto code = std::lower_bound(linear.begin(), linear.end(), mean);
                    if (code == linear.end() || (code != linear.begin() && mean - code[-1] < *code - mean))
                        --code;
                    t.bytes.push_back(std::uint8_t(code - linear.begin()));
                }
                t.bytes.push_back(255);
            }
        start = next;
        ++t.levels;
    }
}

[[nodiscard]] inline raysynapse::render::Texture parcelLabel(raysynapse::render::Texture* varnish = nullptr) {
    using Ink = std::array<std::uint8_t, 3>;
    constexpr Ink stock{240, 228, 201}, navy{22, 38, 51}, red{186, 49, 29};
    constexpr unsigned width = 384, height = 256;
    raysynapse::render::Texture t{"Night Line dispatch ticket", width, height, 1, raysynapse::render::Format::srgb8, {}};
    t.bytes.reserve(width * height * 6);
    t.bytes.resize(width * height * 4, 255);
    std::vector<std::uint8_t> mask;
    if (varnish)
        mask.resize(width * height);
    const auto rect = [&](unsigned x, unsigned y, unsigned w, unsigned h, Ink ink) {
        if (x > width || w > width - x || y > height || h > height - y)
            throw std::logic_error("Ticket ink outside the parcel label");
        for (auto v = y; v < y + h; ++v)
            for (auto u = x; u < x + w; ++u) {
                const auto i = v * width + u;
                std::copy(ink.begin(), ink.end(), &t.bytes[4 * i]);
                if (varnish)
                    mask[i] = ink == stock ? 0 : 255; // Stock knocks out earlier ink.
            }
    };
    const auto type = [&](unsigned x, unsigned y, unsigned scale, std::string_view text, Ink ink) {
        for (char c : text) {
            const auto& g = font::glyph(c);
            for (unsigned v = 0; v < 7; ++v)
                for (unsigned u = 0; u < 5; ++u)
                    if (font::lit(g, u, v))
                        rect(x + scale * u, y + scale * v, scale, scale, ink);
            x += 6 * scale;
        }
    };
    rect(0, 0, width, height, stock);
    rect(12, 12, 360, 46, navy);
    type(24, 21, 4, "NIGHT LINE", stock);
    type(274, 24, 3, "23:07", stock);
    rect(12, 64, 124, 128, red);
    type(31, 72, 3, "TRACK", stock);
    rect(35, 101, 78, 17, stock);
    for (unsigned y = 0; y < 64; ++y)
        rect(90 - y * 2 / 3, 118 + y, 23, 1, stock);
    type(157, 72, 7, "NORTH", navy);
    rect(154, 151, 174, 18, navy);
    for (int y = -31; y <= 31; ++y)
        rect(317, unsigned(160 + y), 49 - 3 * unsigned(std::abs(y)) / 2, 1, navy);

    // A decorative dispatch code with quiet margins, not a scannable identifier.
    unsigned x = 14;
    for (char bar : std::string_view("13121231122311132114213")) {
        const auto w = 3u * unsigned(bar - '0');
        rect(x, 203, w, 39, navy);
        x += w + 5;
    }
    type(274, 212, 3, "NL-07", navy);

    // Low-amplitude paper grain, independent of the gameplay random sequence.
    std::uint32_t seed = 2307;
    for (std::size_t i = 0; i < t.bytes.size(); i += 4) {
        seed = 1664525u * seed + 1013904223u;
        const int grain = int(seed >> 28) - 8;
        for (unsigned c = 0; c < 3; ++c)
            t.bytes[i + c] = std::uint8_t(t.bytes[i + c] + grain);
    }

    parcelMips(t);
    if (varnish) {
        *varnish = {"Night Line ticket ink", width, height, t.levels, raysynapse::render::Format::rgba8, {}};
        varnish->bytes.resize(t.bytes.size(), 255);
        raysynapse::render::applyRoughnessMask(*varnish, mask, .38f);
    }
    return t;
}
} // namespace shift::props
