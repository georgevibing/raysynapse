// SPDX-License-Identifier: MIT
#pragma once

#include "fx.hpp"

namespace raysynapse::render::fx {

// A one-time local-space projection on indexed triangles with fixed vertex order.
// Keep one binding per instance. Replace it on topology or rest-pose changes.
// The host owns previous positions, draw placement and upload synchronization.
class DecalBinding {
    struct Patch {
        std::array<std::uint32_t, 3> triangle;
        glm::vec2 alongU, alongV; // Coefficients in the two edges from the first corner.
        std::size_t end;
    };
    Geometry ink;
    std::vector<Patch> patches;
    std::vector<glm::vec3> weights;
    std::vector<Vertex> pending;
    std::size_t sourceCount = 0;
    float offset = 0;
    glm::vec2 uvMin{}, uvMax{};

    static glm::vec3 unit(glm::vec3 v, float threshold) {
        const float n2 = glm::dot(v, v);
        if (!detail::finite(n2))
            throw std::invalid_argument("Non-finite decal receiver frame");
        return n2 > threshold ? v * glm::inversesqrt(n2) : glm::vec3(0);
    }

  public:
    [[nodiscard]] const Geometry& geometry() const noexcept { return ink; }

    // The source spans need only live through this call. Tint, UVs and the
    // clipped footprint are baked at bind time. Failure preserves the old ink.
    void bind(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
              const DecalSpec& spec, const DecalBudget& budget = {}) {
        DecalBinding next;
        next.sourceCount = vertices.size();
        next.offset = spec.surfaceOffset;
        next.uvMin = spec.uvMin;
        next.uvMax = spec.uvMax;
        const auto record = [&](std::array<std::uint32_t, 3> tri, glm::vec3 right, glm::vec3 up,
                                std::span<const detail::BoundClipVertex> band) {
            const auto origin = vertices[tri[0]].position;
            const auto a = vertices[tri[1]].position - origin, b = vertices[tri[2]].position - origin;
            // Keep the directions at fixed V and fixed U. With unit face normal N,
            // up x N = (a * dot(up,b) - b * dot(up,a)) / |a x b|.
            const float area = glm::length(glm::cross(a, b));
            const glm::vec2 u = glm::vec2(glm::dot(up, b), -glm::dot(up, a)) / area;
            const glm::vec2 v = glm::vec2(-glm::dot(right, b), glm::dot(right, a)) / area;
            if (!detail::finite(u) || !detail::finite(v))
                throw std::invalid_argument("Invalid decal receiver basis");
            for (const auto& corner : band)
                next.weights.push_back(corner.weights);
            next.patches.push_back({tri, u, v, next.weights.size()});
        };
        detail::emitDecal(next.ink, vertices, indices, spec, glm::mat4(1), budget, record);
        next.pending = next.ink.vertices;
        *this = std::move(next);
    }

    // Pass the same vertex domain after deformation. Only attached triangles
    // are read. No allocations on success. A rejected pose leaves geometry intact.
    // A collapsed face has no drawable area. Keep its slot for when the face reopens.
    void update(std::span<const Vertex> vertices) {
        if (vertices.size() != sourceCount)
            throw std::invalid_argument("Decal receiver changed size. Bind again after a topology change");
        glm::vec3 low{}, high{};
        std::size_t i = 0;
        for (const auto& patch : patches) {
            const auto& tri = patch.triangle;
            const auto& a = vertices[tri[0]];
            const auto& b = vertices[tri[1]];
            const auto& c = vertices[tri[2]];
            const auto ab = b.position - a.position, ac = c.position - a.position;
            const auto face = unit(glm::cross(ab, ac), 1e-20f);
            if (face == glm::vec3(0)) {
                // A zero-scale joint can legitimately close this patch mid-clip.
                // Co-locate all corners so that even a nonzero lift cannot leave a sliver.
                const bool first = i == 0;
                for (; i < patch.end; ++i) {
                    pending[i] = ink.vertices[i];
                    pending[i].position = a.position;
                }
                low = first ? a.position : glm::min(low, a.position);
                high = first ? a.position : glm::max(high, a.position);
                continue;
            }
            const auto na = unit(a.normal, 1e-20f), nb = unit(b.normal, 1e-20f), nc = unit(c.normal, 1e-20f);
            const auto direction = [&](glm::vec2 k) { return unit(ab * k.x + ac * k.y, 0.f); };
            const auto u = direction(patch.alongU), v = direction(patch.alongV);
            for (; i < patch.end; ++i) {
                const auto w = weights[i];
                auto n = unit(na * w.x + nb * w.y + nc * w.z, 1e-12f);
                if (n == glm::vec3(0))
                    n = face;
                else if (glm::dot(n, face) < 0.f)
                    n = -n;
                auto& out = pending[i];
                out.position = a.position + (ab * w.y + ac * w.z) + n * offset;
                out.normal = n;
                out.tangent = detail::computeTangent(n, u, v, uvMin, uvMax);
                if (!detail::finite(out.position) || !detail::finite(out.tangent))
                    throw std::invalid_argument("Deformed decal exceeds numeric limits");
                low = i ? glm::min(low, out.position) : out.position;
                high = i ? glm::max(high, out.position) : out.position;
            }
        }
        ink.vertices.swap(pending);
        ink.minimum = low;
        ink.maximum = high;
    }
};

} // namespace raysynapse::render::fx
