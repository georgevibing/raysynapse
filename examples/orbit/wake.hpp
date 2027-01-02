// SPDX-License-Identifier: MIT
// The ribbon of water behind the tug. It keeps the track of the hull and widens with age.
// shaders/wake.slang draws foam on it. CPU only.
#pragma once

#include <raysynapse/render/geometry.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace tidal {

class Wake {
  public:
    static constexpr int prints = 56, across = 13; // Rows along the track, vertices in a row
    static constexpr float life = 1.15f;           // Seconds until a print has faded: three boat lengths at full speed

    Wake() {
        sheet.resize(std::size_t(prints) * across);
        for (auto& v : sheet) {
            v.normal = {0, 1, 0};
            v.tangent = {1, 0, 0, -1};
            v.color = {0, 0, 0, 1};
        }
        for (int j = 0; j + 1 < prints; ++j)
            for (int i = 0; i + 1 < across; ++i) {
                const auto a = std::uint32_t(j * across + i), b = a + across;
                for (const auto k : {a, a + 1, b + 1, a, b + 1, b})
                    order.push_back(k);
            }
    }
    void clear() { count = 0; }

    // stern is the point where the arms open, side points across the hull. spread is the speed of
    // the arms in units per second, strength is 0 at rest.
    // turn is the rate of turn towards side in radians per second: the arm on the inside of a tight
    // turn would cross the hull, so it fades. height(p) gives the surface of the water and
    // clear(p) is 0 where something floats that the foam must not cover.
    template <class Height, class Clear>
    void follow(glm::vec2 stern, glm::vec2 side, float spread, float strength, float turn, float dt, Height&& height, Clear&& clear) {
        if (count && glm::length(track[0].at - stern) > 3) // The game moved the tug, it did not sail.
            count = 0;
        for (int i = 0; i < count; ++i)
            track[std::size_t(i)].age += dt;
        due += dt;
        const bool fresh = !count || due >= life / float(prints - 2);
        if (fresh) {
            due = 0;
            count = std::min(count + 1, prints);
            for (int i = count - 1; i > 0; --i)
                track[std::size_t(i)] = track[std::size_t(i - 1)];
        }
        // The first print always sits at the stern, so the ribbon never lags behind the hull.
        track[0] = {stern, side, 0, strength, spread, turn};
        for (int j = 0; j < prints; ++j) {
            const auto& p = track[std::size_t(std::clamp(j, 0, std::max(count - 1, 0)))];
            const float half = (.46f + p.spread * p.age) / .8f; // The crest lies at 0.8 of the width.
            for (int i = 0; i < across; ++i) {
                auto& v = sheet[std::size_t(j) * across + std::size_t(i)];
                const float u = 2 * float(i) / float(across - 1) - 1;
                const auto q = p.at + p.side * u * half;
                v.position = {q.x, height(q) + .02f, q.y};
                v.uv = {u, std::min(p.age / life, 1.f)};
                const float inside = u == 0 ? 0.f : glm::smoothstep(.5f, 1.5f, u > 0 ? p.turn : -p.turn);
                v.color.r = j < count ? std::clamp(p.strength * (1 - inside) * clear(q), 0.f, 1.f) : 0.f;
            }
        }
    }
    [[nodiscard]] std::span<const raysynapse::render::Vertex> vertices() const { return sheet; }
    [[nodiscard]] std::span<const std::uint32_t> indices() const { return order; }

  private:
    struct Print {
        glm::vec2 at{0}, side{0, 1};
        float age = 0, strength = 0, spread = 0, turn = 0;
    };
    std::array<Print, prints> track{};
    int count = 0;
    float due = 0;
    std::vector<raysynapse::render::Vertex> sheet;
    std::vector<std::uint32_t> order;
};
} // namespace tidal
