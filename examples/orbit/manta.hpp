// SPDX-License-Identifier: MIT
#pragma once

#include <raysynapse/render/decal-binding.hpp>
#include <raysynapse/render/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace tidal::art {

// One flexible mesh pair for the whole school. Each animal still flaps its
// own wing nodes. The current travels along the fins in local coordinates.
class MantaWings {
    using Geometry = raysynapse::render::Geometry;
    using Vertex = raysynapse::render::Vertex;
    using Index = std::uint32_t;
    using Vec = glm::vec3;
    static constexpr float amplitude = .116f;
    struct Wave {
        Vec sine, cosine; // Height, d(height)/dx, d(height)/dz.
    };
    std::array<Geometry, 2> rest;
    std::array<raysynapse::render::fx::DecalBinding, 2> marks;
    std::array<std::size_t, 2> starts{};
    std::vector<Wave> waves;
    std::vector<Vertex> live;
    std::optional<float> last;

    static Wave wave(Vec p, float side) {
        // A clamped root and a free tip. The trailing edge lags the leading
        // edge. Precompute the two quadrature terms and their derivatives.
        constexpr float span = .98f, root = .04f;
        const float u = std::clamp((side * p.z - root) / span, 0.f, 1.f);
        const float phase = 1.65f * p.x - 2.45f * u + .08f * side;
        const float s = std::sin(phase), c = std::cos(phase);
        const float a = amplitude * u * u;
        const float da = 2 * amplitude * u * side / span, dp = -2.45f * side / span;
        return {{a * c, -1.65f * a * s, da * c - dp * a * s},
                {a * s, 1.65f * a * c, da * s + dp * a * c}};
    }

    void bind(unsigned i, Vec center, glm::vec2 half, float roll, Vec tint, float lift) {
        namespace fx = raysynapse::render::fx;
        fx::DecalSpec spec;
        spec.box = fx::DecalBox::fromNormal(center, {0, 1, 0}, Vec(half, .055f), {0, 0, -1}, roll);
        spec.minNormalDot = .45f; // Only the dorsal triangles.
        spec.surfaceOffset = lift;
        spec.tint = glm::vec4(tint, 1);
        spec.uvMin = {.5f * float(i), 0};
        spec.uvMax = spec.uvMin + glm::vec2(.5f);
        marks[i].bind(rest[1].vertices, rest[1].indices, spec);
        if (mark(i).empty())
            throw std::invalid_argument("Manta marking missed its wing");
        starts[i] = live.size();
        live.resize(live.size() + mark(i).vertices.size());
    }

  public:
    MantaWings(Geometry left, Geometry right, Vec sweep, Vec spot)
        : rest{std::move(left), std::move(right)} {
        for (auto& vertex : rest[1].vertices)
            vertex.uv = {.5f, .75f}; // Opaque white region, preserving the original skin colours.
        for (unsigned side = 0; side < 2; ++side)
            for (const auto& v : rest[side].vertices) {
                waves.push_back(wave(v.position, side ? 1.f : -1.f));
                live.push_back(v);
            }
        // The small pearl crosses the leading edge of the sweep. Both bind
        // directly to the same wing, never to the other marking or the body.
        bind(0, {-.033f, .057f, .565f}, {.238f, .095f}, -2.04f, sweep, .0013f);
        bind(1, {.058f, .062f, .532f}, {.072f, .063f}, -1.62f, spot, .0028f);
        pose(0);
    }

    [[nodiscard]] std::span<const Vertex> vertices() const { return live; }
    [[nodiscard]] std::span<const Vertex> wing(unsigned i) const {
        return vertices().subspan(i ? rest[0].vertices.size() : 0, rest.at(i).vertices.size());
    }
    [[nodiscard]] std::span<const Index> indices(unsigned i) const { return rest.at(i).indices; }
    [[nodiscard]] const raysynapse::render::fx::Geometry& mark(unsigned i) const { return marks.at(i).geometry(); }
    [[nodiscard]] std::size_t markStart(unsigned i) const { return starts.at(i); }

    bool pose(float seconds) {
        if (!std::isfinite(seconds) || last == seconds)
            return false;
        const double phase = double(seconds) * 4.1;
        const float s = float(std::sin(phase)), c = float(std::cos(phase));
        std::size_t i = 0;
        for (const auto& source : rest) {
            for (const auto& v : source.vertices) {
                const Vec d = s * waves[i].sine + c * waves[i].cosine;
                auto& out = live[i++];
                out.position.y = v.position.y + d.x;
                // Inverse transpose of the local vertical shear and the
                // matching forward transform of the tangent. UVs stay fixed.
                out.normal = glm::normalize(v.normal - v.normal.y * Vec(d.y, 0, d.z));
                auto t = Vec(v.tangent);
                t.y += d.y * t.x + d.z * t.z;
                t = glm::normalize(t - out.normal * glm::dot(out.normal, t));
                out.tangent = glm::vec4(t, v.tangent.w);
            }
        }
        for (unsigned layer = 0; layer < marks.size(); ++layer) {
            marks[layer].update(wing(1));
            const auto& ink = mark(layer).vertices;
            std::copy(ink.begin(), ink.end(), live.data() + starts[layer]);
        }
        last = seconds;
        return true;
    }

    // Called once after static construction. One shared index range per wing,
    // with the two stencils following the skin in the right-hand draw.
    void appendTo(raysynapse::render::Scene& scene, std::span<const Index> roots, Index skin, Index patterned) const {
        const auto first = static_cast<Index>(scene.vertices.size());
        scene.vertices.insert(scene.vertices.end(), live.begin(), live.end());
        for (unsigned side = 0; side < 2; ++side) {
            const auto begin = static_cast<Index>(scene.indices.size());
            const auto base = first + (side ? static_cast<Index>(rest[0].vertices.size()) : 0u);
            for (auto index : indices(side))
                scene.indices.push_back(base + index);
            if (side)
                for (unsigned layer = 0; layer < marks.size(); ++layer)
                    for (auto index : mark(layer).indices)
                        scene.indices.push_back(first + static_cast<Index>(starts[layer]) + index);
            const auto count = static_cast<Index>(scene.indices.size()) - begin;
            auto low = rest[side].vertices.front().position, high = low;
            for (const auto& v : rest[side].vertices) {
                low = glm::min(low, v.position);
                high = glm::max(high, v.position);
            }
            // The curve moves only Y. Any clipped point is a convex
            // combination of its triangle plus at most 2.8 mm of lift.
            const Vec margin(.003f, amplitude + .003f, .003f);
            for (auto root : roots)
                scene.draws.push_back({root + 2 + side, side ? patterned : skin, begin, count,
                                       low - margin, high + margin});
        }
    }
};

} // namespace tidal::art
