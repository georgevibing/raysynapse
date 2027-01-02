// SPDX-License-Identifier: MIT
#pragma once

#include "scene.hpp"
#include "skinning.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <span>
#include <stdexcept>
#include <tuple>

namespace raysynapse::render {
namespace detail {
inline unsigned thinJoint(const Skinning& skin, unsigned id) {
    if (id < skin.firstVertex() || id - skin.firstVertex() >= skin.vertices())
        return UINT32_MAX;
    const auto weights = skin.influence(id - skin.firstVertex());
    unsigned joint = UINT32_MAX;
    for (unsigned k = 0; k < 8; ++k)
        if (weights.weights[k] > 0) {
            if (joint != UINT32_MAX || weights.weights[k] != 1)
                return UINT32_MAX;
            joint = weights.joints[k];
        }
    return joint;
}

inline bool thinFrame(const Vertex& v) {
    const auto t = glm::vec3(v.tangent);
    return std::abs(glm::length(v.normal) - 1) <= 1e-3f && std::abs(glm::length(t) - 1) <= 1e-3f &&
           std::abs(glm::dot(v.normal, t)) <= 1e-3f && std::abs(v.tangent.w) == 1;
}

inline std::span<const std::uint32_t> thinIndices(const Scene& scene, const Draw& draw) {
    if (draw.indexCount % 3 || draw.firstIndex > scene.indices.size() ||
        draw.indexCount > scene.indices.size() - draw.firstIndex)
        throw std::invalid_argument("Thin features require a complete triangle range");
    return std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount);
}
} // namespace detail

// Validate once before upload. A zero record is an ordinary vertex. Neighbouring
// triangles that need different behaviour must not share the boundary vertices.
inline void validateThinFeatures(const Scene& scene) {
    if (scene.thin.empty())
        return;
    if (scene.thin.size() != scene.vertices.size())
        throw std::invalid_argument("Give Scene::thin one entry per vertex or leave it empty");
    const auto axis = [](glm::vec4 v) {
        const glm::vec3 direction(v);
        return v == glm::vec4(0) || (v.w > 0 && std::isfinite(v.w) &&
            std::abs(glm::dot(direction, direction) - 1) <= 1e-4f);
    };
    for (const auto& f : scene.thin)
        if (!axis(f.across) || !axis(f.secondary) ||
            (f.secondary.w > 0 && (f.across.w == 0 ||
                std::abs(glm::dot(glm::vec3(f.across), glm::vec3(f.secondary))) > 1e-4f)))
            throw std::invalid_argument("Thin axes need perpendicular unit directions and positive finite widths");
    for (const auto& draw : scene.draws) {
        const auto ids = detail::thinIndices(scene, draw);
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] >= scene.thin.size())
                throw std::invalid_argument("Thin feature index outside the vertex stream");
            if (i % 3) {
                const auto& a = scene.thin[ids[i - 1]];
                const auto& b = scene.thin[ids[i]];
                if ((a.across.w > 0) != (b.across.w > 0) || (a.secondary.w > 0) != (b.secondary.w > 0))
                    throw std::invalid_argument("Enable each thin axis on all three corners of a triangle or none");
            }
        }
    }
}

// Use once per draw when building the pipeline's static classification.
[[nodiscard]] inline bool hasThinFeatures(const Scene& scene, const Draw& draw) {
    if (scene.thin.empty())
        return false;
    for (auto id : detail::thinIndices(scene, draw))
        if (scene.thin.at(id).across.w > 0)
            return true;
    return false;
}

namespace detail {
// A narrow extrusion may span several triangle strips with split UVs and hard
// normals. Join only vertices in the same primitive, never touching objects
// that merely happen to use the same local coordinates in different draws.
struct ThinParts {
    std::vector<std::uint32_t> parent;
    explicit ThinParts(std::size_t count) : parent(count) {
        std::iota(parent.begin(), parent.end(), 0u);
    }
    std::uint32_t root(std::uint32_t id) {
        while (id != parent[id]) {
            parent[id] = parent[parent[id]];
            id = parent[id];
        }
        return id;
    }
    void join(std::uint32_t a, std::uint32_t b) {
        a = root(a);
        b = root(b);
        parent[std::max(a, b)] = std::min(a, b);
    }
};

inline bool thinPart(const auto& vertex, std::span<const std::uint32_t> ids, bool emissive,
                     std::vector<ThinFeature>& out) {
    const auto position = [&](auto i) { return glm::dvec3(vertex(i).position); };
    auto lo = position(ids.front()), hi = lo;
    std::array<glm::dvec3, 5> corners{};
    unsigned count = 0;
    for (auto id : ids) {
        const auto p = position(id);
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
        if (emissive && count < corners.size() &&
            std::find(corners.begin(), corners.begin() + count, p) == corners.begin() + count)
            corners[count++] = p;
    }
    if (count == 4) {
        // The longest connection from a corner must be the diagonal. Check
        // closure and orthogonality before treating a lamp as a rectangle.
        const auto a = corners[0];
        std::sort(corners.begin() + 1, corners.begin() + 4, [&](auto b, auto c) {
            return glm::length(b - a) < glm::length(c - a);
        });
        const auto u = corners[1] - a, v = corners[2] - a;
        const auto w = glm::length(u), h = glm::length(v);
        if (std::abs(glm::dot(u, v)) <= w * h * 1e-5 && glm::length(a + u + v - corners[3]) <= w * 1e-5 &&
            float(w) > 0 && std::isfinite(float(h))) {
            const auto center = a + .5 * (u + v);
            for (auto id : ids) {
                const auto p = position(id) - center;
                out[id] = {glm::vec4(glm::vec3(u / (glm::dot(p, u) < 0 ? -w : w)), float(w)),
                           glm::vec4(glm::vec3(v / (glm::dot(p, v) < 0 ? -h : h)), float(h))};
            }
            return true;
        }
    }
    // Locate the two ends of a straight strip or rod. The centre of each
    // end's box is independent of tessellation density and duplicated seams.
    const auto extent = hi - lo;
    int axis = extent.y > extent.x ? 1 : 0;
    if (extent.z > extent[axis])
        axis = 2;
    if (extent[axis] == 0)
        return false;
    const auto end = [&](double edge) {
        auto low = hi, high = lo;
        for (auto id : ids) {
            const auto p = position(id);
            if (std::abs(p[axis] - edge) <= extent[axis] * .15) {
                low = glm::min(low, p);
                high = glm::max(high, p);
            }
        }
        return (low + high) * .5;
    };
    const auto a = end(lo[axis]), b = end(hi[axis]);
    const auto length = glm::length(b - a);
    const auto along = (b - a) / length;
    const auto radial = [&](auto id) {
        const auto delta = position(id) - a;
        return delta - along * glm::dot(delta, along);
    };
    // Reject broad surfaces, bends and interior vertices without a meaningful
    // outward direction. Never enable only part of a connected triangle fan.
    double smallest = length, largest = 0;
    for (auto id : ids) {
        const auto radialDistance = glm::length(radial(id));
        if (16 * radialDistance > length || !(float(radialDistance) > 0))
            return false;
        smallest = std::min(smallest, radialDistance);
        largest = std::max(largest, radialDistance);
    }
    if (smallest < .75 * largest)
        return false;
    for (auto id : ids) {
        const auto r = radial(id);
        out[id].across = glm::vec4(glm::vec3(glm::normalize(r)), float(2 * glm::length(r)));
    }
    return true;
}
} // namespace detail

// At import, or once after assembling a rigid scene. Caller data wins. The
// return value counts enabled vertices, including duplicates along UV seams.
inline std::size_t deriveThinFeatures(Scene& scene, const Skinning* skin = nullptr) {
    if (!scene.thin.empty()) {
        validateThinFeatures(scene);
        return std::ranges::count_if(scene.thin, [](const auto& f) { return f.across.w > 0; });
    }
    if (scene.vertices.size() > UINT32_MAX)
        throw std::invalid_argument("Thin features need 32-bit vertex indices");
    if (skin)
        skin->associate(scene);
    const auto vertex = [&](unsigned id) -> const Vertex& {
        if (skin && id >= scene.deform.firstVertex)
            return skin->rest()[id - scene.deform.firstVertex];
        return scene.vertices[id];
    };
    // Collapse identical instance ranges before analysing connectivity.
    enum { rigid = 1, emitter = 2, unsupported = 4 };
    std::map<std::pair<unsigned, unsigned>, unsigned> ranges;
    for (size_t i = 0; i < scene.draws.size(); ++i) {
        const auto& d = scene.draws[i];
        const auto& m = scene.materials.at(d.material);
        const bool skip = (!skin && i >= scene.deform.firstDraw) || m.blend || m.cutoff > 0 || m.shader >= 0 ||
                          m.lobes.active() || m.wireframe;
        ranges[{d.firstIndex, d.indexCount}] |= skip ? unsupported :
            glm::any(glm::greaterThan(m.emissive, glm::vec3(0))) ? emitter : rigid;
    }
    detail::ThinParts parts(scene.vertices.size());
    std::vector<unsigned char> flags(scene.vertices.size());
    std::vector<std::uint32_t> ids;
    const auto point = [&](auto id) {
        const auto& p = vertex(id).position;
        return std::tie(p.x, p.y, p.z);
    };
    for (const auto& [range, use] : ranges) {
        const auto indices = detail::thinIndices(scene, {0, 0, range.first, range.second, {}, {}});
        for (size_t i = 0; i < indices.size(); ++i) {
            const auto id = indices[i];
            if (id >= flags.size() || !std::isfinite(glm::length(glm::dvec3(vertex(id).position))))
                throw std::invalid_argument("Thin features need finite indexed positions");
            const bool moving = id >= scene.deform.firstVertex;
            const bool blocked = moving && (!skin || !detail::thinFrame(vertex(id)) ||
                                           detail::thinJoint(*skin, id) == UINT32_MAX);
            flags[id] |= static_cast<unsigned char>(blocked ? unsigned(unsupported) : use);
            if (i % 3)
                parts.join(id, indices[i - 1]);
        }
        ids.assign(indices.begin(), indices.end());
        std::sort(ids.begin(), ids.end(), [&](auto a, auto b) { return point(a) < point(b); });
        for (size_t i = 1; i < ids.size(); ++i)
            if (point(ids[i]) == point(ids[i - 1]))
                parts.join(ids[i], ids[i - 1]);
    }
    ids.clear();
    for (std::uint32_t i = 0; i < flags.size(); ++i)
        if (flags[i]) {
            flags[parts.root(i)] |= flags[i];
            ids.push_back(i);
        }
    std::sort(ids.begin(), ids.end(), [&](auto a, auto b) { return parts.parent[a] < parts.parent[b]; });
    std::vector<ThinFeature> output(scene.vertices.size());
    std::size_t enabled = 0;
    for (size_t first = 0, last; first < ids.size(); first = last) {
        const auto root = parts.parent[ids[first]];
        last = first + 1;
        while (last < ids.size() && parts.parent[ids[last]] == root)
            ++last;
        if (flags[root] & unsupported)
            continue;
        const auto part = std::span(ids).subspan(first, last - first);
        if (skin) {
            const auto joint = detail::thinJoint(*skin, root);
            if (std::ranges::any_of(part, [&](auto id) { return detail::thinJoint(*skin, id) != joint; }))
                continue;
        }
        if (detail::thinPart(vertex, part, flags[root] == emitter, output))
            enabled += last - first;
    }
    if (enabled)
        scene.thin.swap(output);
    return enabled;
}
} // namespace raysynapse::render
