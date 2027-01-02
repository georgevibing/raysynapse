// SPDX-License-Identifier: MIT
// The few signs the heads-up display needs beside its words.
#pragma once

#include <raysynapse/render/scene.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace shift {
namespace render = raysynapse::render;
namespace icons {
// Cells of 64 x 64 texels in one row. Coverage is computed from distance, so they stay smooth.
enum Cell : unsigned { right, left, up, down, disc, ring, veil, glint, count };
inline constexpr unsigned cell = 64;

[[nodiscard]] inline render::Texture atlas() {
    render::Texture t{"Night Shift signs", count * cell, cell, 1, render::Format::rgba8, {}};
    t.bytes.assign(std::size_t{count} * cell * cell * 4, 255);
    const auto segment = [](glm::vec2 p, glm::vec2 a, glm::vec2 b) {
        const auto u = p - a, v = b - a;
        return glm::length(u - v * std::clamp(glm::dot(u, v) / glm::dot(v, v), 0.f, 1.f));
    };
    for (unsigned k = 0; k < count; ++k)
        for (unsigned y = 0; y < cell; ++y)
            for (unsigned x = 0; x < cell; ++x) {
                glm::vec2 p = (glm::vec2(float(x), float(y)) + .5f) / float(cell) * 2.f - 1.f;
                float alpha = 0;
                const auto edge = [](float d) { return std::clamp(.5f - d * .5f * float(cell) / 1.6f, 0.f, 1.f); };
                if (k <= down) {
                    if (k == left)
                        p.x = -p.x;
                    else if (k == up)
                        p = {-p.y, p.x};
                    else if (k == down)
                        p = {p.y, p.x};
                    alpha = edge(std::min(segment(p, {-.22f, -.52f}, {.30f, 0}), segment(p, {-.22f, .52f}, {.30f, 0})) - .085f);
                } else if (k == disc)
                    alpha = edge(glm::length(p) - .84f);
                else if (k == ring)
                    alpha = edge(std::abs(glm::length(p) - .80f) - .055f);
                else if (k == glint) { // Four fine rays about a soft core.
                    const auto ray = [&](float along, float across) {
                        return std::max(0.f, 1 - std::abs(along)) * std::exp(-std::abs(across) * 26 / std::max(.12f, 1 - std::abs(along)));
                    };
                    alpha = std::min(1.f, .8f * (ray(p.x, p.y) + ray(p.y, p.x)) + .9f * std::exp(-26 * glm::dot(p, p)));
                } else {
                    const float fall = std::max(0.f, 1 - glm::dot(p, p));
                    alpha = fall * fall;
                }
                t.bytes[4 * (std::size_t{y} * count * cell + k * cell + x) + 3] = std::uint8_t(alpha * 255 + .5f);
            }
    return t;
}
} // namespace icons
} // namespace shift
