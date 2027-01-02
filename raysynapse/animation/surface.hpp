#pragma once

#include "../render/scene.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace raysynapse::animation {

// Optional post-deformation frames. Input indices use the scene's vertex base.
// Use split vertices for hard edges and UV seams. Rebind on UV or topology edits.
class SurfaceFrames {
    struct Triangle {
        uint32_t a, b, c;
        glm::vec3 angles;
        glm::vec2 alongU;
    };
    struct Sum {
        glm::vec3 n{0}, t{0};
    };
    std::vector<Triangle> triangles_;
    std::vector<Sum> sums_;
    std::vector<int8_t> signs_;

    static bool finite(glm::vec3 v) noexcept {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
    static glm::vec3 unit(glm::vec3 v) noexcept {
        const float sq = glm::dot(v, v);
        return (sq > 1e-30f && std::isfinite(sq)) ? v * (1.f / std::sqrt(sq)) : glm::vec3(0);
    }
    static float angle(glm::dvec3 e1, glm::dvec3 e2) noexcept {
        return static_cast<float>(std::atan2(glm::length(glm::cross(e1, e2)), glm::dot(e1, e2)));
    }

  public:
    // Copies the topology and derives fixed corner weights and UV directions at bind.
    // Returns false without replacing a working binding on invalid input.
    [[nodiscard]] bool bind(std::span<const render::Vertex> rest, std::span<const uint32_t> indices,
                            uint32_t firstVertex = 0) {
        if (rest.empty() || indices.empty() || indices.size() % 3 ||
            rest.size() - 1 > std::numeric_limits<uint32_t>::max() - firstVertex)
            return false;
        for (const auto& v : rest)
            if (!finite(v.position) || !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y))
                return false;
        for (auto index : indices)
            if (index < firstVertex || index - firstVertex >= rest.size())
                return false;

        std::vector<int8_t> signs(rest.size());
        std::vector<Triangle> faces;
        faces.reserve(indices.size() / 3);
        for (size_t i = 0; i < indices.size(); i += 3) {
            const auto a = indices[i] - firstVertex;
            const auto b = indices[i + 1] - firstVertex;
            const auto c = indices[i + 2] - firstVertex;
            const auto p = glm::dvec3(rest[a].position);
            const auto ab = glm::dvec3(rest[b].position) - p;
            const auto ac = glm::dvec3(rest[c].position) - p;
            const auto bc = ac - ab;
            // Collapsed rest geometry can open during playback. Use equal
            // weights until the caller binds a non-degenerate rest shape.
            const auto angles = glm::length(glm::cross(ab, ac)) == 0
                                    ? glm::vec3(1)
                                    : glm::vec3(angle(ab, ac), angle(-ab, bc), angle(-ac, -bc));
            const auto u = glm::dvec2(rest[b].uv) - glm::dvec2(rest[a].uv);
            const auto v = glm::dvec2(rest[c].uv) - glm::dvec2(rest[a].uv);
            const double det = u.x * v.y - u.y * v.x;
            const bool mapped = std::abs(det) > 1e-8 * glm::length(u) * glm::length(v);
            const float sign = mapped ? (det < 0 ? -1.f : 1.f) : 0.f;
            const auto dir = mapped ? glm::vec2(glm::normalize(glm::dvec2(v.y, -u.y))) * sign : glm::vec2(0);
            if (mapped) {
                for (auto index : {a, b, c}) {
                    if (signs[index] && signs[index] != sign)
                        return false; // Mirrored islands must use split vertices.
                    signs[index] = static_cast<int8_t>(sign);
                }
            }
            faces.push_back({a, b, c, angles, dir});
        }
        sums_.resize(rest.size());
        triangles_.swap(faces);
        signs_.swap(signs);
        return true;
    }

    // Call before publishing the vertex upload. Preserves position, previous pose,
    // UVs and colour. Collapsed and unreferenced vertices keep their input frames.
    [[nodiscard]] bool update(std::span<render::Vertex> vertices) noexcept {
        if (vertices.empty() || vertices.size() != sums_.size())
            return false;
        for (const auto& v : vertices)
            if (!finite(v.position))
                return false;
        std::fill(sums_.begin(), sums_.end(), Sum{});
        for (const auto& f : triangles_) {
            const auto p = vertices[f.a].position;
            const auto e = vertices[f.b].position - p;
            const auto g = vertices[f.c].position - p;
            const auto n = unit(glm::cross(e, g));
            if (n == glm::vec3(0))
                continue;
            const auto t = unit(e * f.alongU.x + g * f.alongU.y);
            const auto add = [&](uint32_t i, float w) {
                auto& s = sums_[i];
                s.n += n * w;
                s.t += t * w;
            };
            add(f.a, f.angles.x);
            add(f.b, f.angles.y);
            add(f.c, f.angles.z);
        }
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto& s = sums_[i];
            const auto n = unit(s.n);
            if (n == glm::vec3(0))
                continue;
            auto& v = vertices[i];
            const auto orthogonal = [&](glm::vec3 t) {
                const auto b = glm::cross(n, t);
                return glm::dot(b, b) > 1e-12f * glm::dot(t, t) ? unit(glm::cross(b, n)) : glm::vec3(0);
            };
            auto t = orthogonal(s.t);
            if (t == glm::vec3(0))
                t = orthogonal(glm::vec3(v.tangent));
            if (t == glm::vec3(0))
                t = unit(glm::cross(n, std::abs(n.x) < .8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
            v.normal = n;
            const float sign = signs_[i] == 0 ? v.tangent.w : float(signs_[i]);
            v.tangent = glm::vec4(t, sign < 0 ? -1.f : 1.f);
        }
        return true;
    }
};
} // namespace raysynapse::animation
