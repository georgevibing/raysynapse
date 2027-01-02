// SPDX-License-Identifier: MIT
// The moving surface of the lagoon. A coarse wave simulation carries wakes, splashes and
// shock rings, and a foam layer that they whip up. The result is one animated grid that the
// game publishes every frame. shaders/water.slang adds everything finer than a cell.
// CPU only and deterministic for equal inputs.
#pragma once

#include <raysynapse/render/geometry.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace tidal {

class Water {
  public:
    static constexpr int nx = 160, nz = 110; // Cells
    static constexpr float cell = .24f;
    static constexpr glm::vec2 extent{float(nx) * cell, float(nz) * cell}; // 38.4 by 26.4 units round the origin

    // solid(p) tells whether rock breaks the surface at p.
    template <class Solid> explicit Water(Solid&& solid) {
        const auto count = std::size_t(columns) * rows;
        height.assign(count, 0);
        rate.assign(count, 0);
        foam.assign(count, 0);
        churn.assign(count, 0);
        next.assign(count, 0);
        open.assign(count, 1);
        sheet.resize(count);
        for (int z = 0; z < rows; ++z)
            for (int x = 0; x < columns; ++x) {
                const auto i = at(x, z);
                const auto p = place(x, z);
                open[i] = solid(p) ? 0.f : 1.f;
                auto& v = sheet[i];
                // The rim reaches far past the view, so free flight never sees an edge.
                const glm::vec2 far(x == 0 ? -60.f : x == columns - 1 ? 60.f : 0.f, z == 0 ? -60.f : z == rows - 1 ? 60.f : 0.f);
                v.position = {p.x + far.x, 0, p.y + far.y};
                v.normal = {0, 1, 0};
                v.uv = p / extent + .5f;
                v.tangent = {1, 0, 0, -1};
                v.color = glm::vec4(0, 0, 0, 1);
            }
        for (int z = 0; z < nz; ++z)
            for (int x = 0; x < nx; ++x) {
                const auto a = std::uint32_t(at(x, z)), b = a + columns;
                for (const auto i : {a, b, b + 1, a, b + 1, a + 1})
                    order.push_back(i);
            }
    }

    // A hull that moves through the surface. It lifts water ahead, leaves a trough and
    // whips up foam where it leaves.
    void hull(glm::vec2 p, glm::vec2 velocity, float radius, float push, float froth, float dt) {
        const float speed = glm::length(velocity);
        stamp(p, radius * 2.2f, [&](std::size_t i, glm::vec2 d) {
            const float g = std::exp(-glm::dot(d, d) / (radius * radius));
            rate[i] += push * glm::dot(d, velocity) / radius * g * dt;
            const float behind = speed > .3f ? glm::smoothstep(-.2f, .8f, -glm::dot(d, velocity) / (speed * radius)) : 0.f;
            add(i, froth * g * (.25f + behind) * std::min(speed * .22f, 1.6f) * dt);
        });
    }
    void froth(glm::vec2 p, float radius, float amount, float dt) {
        stamp(p, radius * 2.2f, [&](std::size_t i, glm::vec2 d) { add(i, amount * std::exp(-glm::dot(d, d) / (radius * radius)) * dt); });
    }
    // Something falls in or leaves. The surface springs back as a ring.
    void splash(glm::vec2 p, float radius, float depth, float froth) {
        stamp(p, radius * 2.4f, [&](std::size_t i, glm::vec2 d) {
            const float g = std::exp(-glm::dot(d, d) / (radius * radius));
            rate[i] -= depth * g * 9;
            add(i, froth * g);
        });
    }
    void ring(glm::vec2 p, float radius, float width, float lift, float froth, float dt) {
        stamp(p, radius + width * 2, [&](std::size_t i, glm::vec2 d) {
            const float q = (glm::length(d) - radius) / width, g = std::exp(-q * q);
            height[i] += (lift * g - height[i]) * std::min(1.f, 9 * dt) * g;
            add(i, froth * g * dt);
        });
    }

    void step(float dt) {
        for (; dt > 0; dt -= slice)
            advance(std::min(dt, slice));
    }

    [[nodiscard]] float surface(glm::vec2 p) const {
        const auto q = glm::clamp((p / extent + .5f) * glm::vec2(nx, nz), glm::vec2(0), glm::vec2(nx - .001f, nz - .001f));
        const int x = int(q.x), z = int(q.y);
        const float u = q.x - float(x), w = q.y - float(z);
        return glm::mix(glm::mix(height[at(x, z)], height[at(x + 1, z)], u),
                        glm::mix(height[at(x, z + 1)], height[at(x + 1, z + 1)], u), w);
    }

    // Writes heights, normals and foam into the vertices and returns them.
    std::span<const raysynapse::render::Vertex> mesh() {
        for (int z = 0; z < rows; ++z)
            for (int x = 0; x < columns; ++x) {
                const auto i = at(x, z);
                const auto h = [&](int a, int b) {
                    const auto j = at(std::clamp(a, 0, nx), std::clamp(b, 0, nz));
                    return open[j] > 0 ? height[j] : height[i];
                };
                auto& v = sheet[i];
                v.position.y = height[i];
                v.normal = glm::normalize(glm::vec3(h(x - 1, z) - h(x + 1, z), 2 * cell, h(x, z - 1) - h(x, z + 1)));
                v.color.r = std::min(foam[i], 1.f);
                v.color.g = std::min(churn[i], 1.f);
                const auto t = glm::vec3(1, 0, 0) - v.normal * v.normal.x;
                v.tangent = glm::vec4(glm::normalize(t), -1);
            }
        return sheet;
    }
    [[nodiscard]] std::span<const raysynapse::render::Vertex> vertices() const { return sheet; }
    [[nodiscard]] std::span<const std::uint32_t> indices() const { return order; }
    // Largest height and foam, for tests and for a check of rest.
    [[nodiscard]] glm::vec2 peak() const {
        glm::vec2 out(0);
        for (std::size_t i = 0; i < height.size(); ++i)
            out = glm::max(out, glm::vec2(std::abs(height[i]), foam[i]));
        return out;
    }

  private:
    static constexpr int columns = nx + 1, rows = nz + 1;
    static constexpr float slice = 1.f / 50, pace = 2.7f; // Seconds, and units per second of a wave.
    static constexpr float limit = .34f;
    std::vector<float> height, rate, foam, churn, next, open;
    std::vector<raysynapse::render::Vertex> sheet;
    std::vector<std::uint32_t> order;

    static std::size_t at(int x, int z) { return std::size_t(z) * columns + std::size_t(x); }
    static glm::vec2 place(int x, int z) { return glm::vec2(float(x), float(z)) * cell - extent * .5f; }
    void add(std::size_t i, float amount) {
        foam[i] = std::clamp(foam[i] + amount * open[i], 0.f, 1.25f);
        churn[i] = std::clamp(churn[i] + amount * .8f * open[i], 0.f, 1.f);
    }
    template <class F> void stamp(glm::vec2 p, float reach, F&& f) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            return;
        const auto low = glm::ivec2(glm::ceil((p - reach + extent * .5f) / cell));
        const auto high = glm::ivec2(glm::floor((p + reach + extent * .5f) / cell));
        for (int z = std::max(low.y, 0); z <= std::min(high.y, rows - 1); ++z)
            for (int x = std::max(low.x, 0); x <= std::min(high.x, columns - 1); ++x)
                f(at(x, z), place(x, z) - p);
    }
    void advance(float dt) {
        const float pull = pace * pace / (cell * cell), calm = std::exp(-.85f * dt);
        const float fade = std::exp(-.95f * dt), settle = std::exp(-.55f * dt), spread = std::min(.9f * dt / cell, .2f);
        for (int z = 0; z < rows; ++z)
            for (int x = 0; x < columns; ++x) {
                const auto i = at(x, z);
                if (open[i] == 0) {
                    height[i] = rate[i] = 0;
                    next[i] = 0;
                    continue;
                }
                const auto l = at(std::max(x - 1, 0), z), r = at(std::min(x + 1, nx), z);
                const auto u = at(x, std::max(z - 1, 0)), d = at(x, std::min(z + 1, nz));
                const float h = height[i];
                const float bend = open[l] * (height[l] - h) + open[r] * (height[r] - h) + open[u] * (height[u] - h) +
                                   open[d] * (height[d] - h);
                const bool rim = x < 3 || z < 3 || x > nx - 3 || z > nz - 3;
                rate[i] = (rate[i] + (pull * bend - 1.2f * h) * dt) * (rim ? calm * .9f : calm);
                const float mean = .25f * (foam[l] + foam[r] + foam[u] + foam[d]);
                next[i] = (foam[i] + (mean - foam[i]) * spread) * fade - .05f * dt;
            }
        for (std::size_t i = 0; i < height.size(); ++i) {
            height[i] = std::clamp(height[i] + rate[i] * dt, -limit, limit);
            foam[i] = std::max(next[i], 0.f);
            churn[i] *= settle;
        }
    }
};
} // namespace tidal
