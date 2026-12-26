// SPDX-License-Identifier: MIT
#pragma once
// Which triangles of a draw live light traces: the simplest version of its mesh that stays close enough. See
// docs/indirect-light.md.
#include "../render/error-scale.hpp"
#include "../render/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace engine::gpu::detail {
// The simpler versions that DrawStyle names for one draw.
struct DiffuseDetail {
    std::span<const render::MeshLevel> levels{};
    std::uint32_t shift = 0, clusters = render::clusters::NONE;
    bool glows = false; // It gives light, now or whenever its material has its way.
};

struct DiffuseSource {
    std::span<const std::uint32_t> indices;       // Of Scene::vertices, three to a triangle. Empty with clusters.
    const render::clusters::Data* clusters = nullptr;
    float error = 0; // How far the triangles may stray from the mesh, in its units.
    bool valid = true;
};

// Metres between two probes of the finest level, and how far a simpler version may stray from its mesh.
inline constexpr float DIFFUSE_SPACING = .75f, DIFFUSE_ERROR = DIFFUSE_SPACING / 8;

// How far a simpler version may stray from the mesh, in units of the mesh. A thin wall keeps both of its sides, and
// a lamp keeps the area that gives its light.
inline float diffuseTolerance(const render::Draw& draw, const glm::mat4& world, float metres, bool glows) {
    if (!(metres > 0))
        return 0;
    const auto size = draw.maximum - draw.minimum;
    for (int k = 0; k < 3; ++k)
        if (const float side = size[k] * glm::length(glm::vec3(world[k])); side > .002f)
            metres = std::min(metres, side * (glows ? .125f : .5f));
    const auto stretch = float(render::ErrorScale::stretch(world));
    return stretch > 0 && std::isfinite(stretch) ? metres / stretch : 0.f;
}

// The smallest error, and at least this one, whose cut needs no page that its Source still has. The coarsest version is
// always here. Visits what is coarser than the answer.
inline float diffuseHere(const render::clusters::Data& mesh, float error) {
    if (mesh.away.empty())
        return error;
    const auto visit = [&](const auto& self, std::uint32_t first, std::uint32_t count) -> void {
        for (auto i = first; i < first + count; ++i) {
            const auto& r = mesh.records[i];
            if (r.error <= error)
                continue;
            if (!r.group())
                self(self, r.to, r.count);
            else if (!mesh.here(r.to))
                error = r.error;
        }
    };
    visit(visit, 0, mesh.head.roots);
    return error;
}

// The levels of a DrawStyle, then those of the scene, then a cut of its clusters, then the mesh itself.
inline DiffuseSource diffuseSource(const render::Scene& scene, unsigned id, const DiffuseDetail& detail, float tolerance) {
    const auto take = [](std::span<const std::uint32_t> all, std::uint64_t first, std::uint64_t count) {
        const bool fits = count && count % 3 == 0 && first <= all.size() && count <= all.size() - first;
        return DiffuseSource{fits ? all.subspan(std::size_t(first), std::size_t(count)) : all.first(0), nullptr, 0, fits};
    };
    // Finest first, and the error never falls.
    const auto simplest = [&](std::span<const std::uint32_t> all, const auto& levels, std::uint64_t shift) {
        DiffuseSource best{.valid = false};
        for (const auto& level : levels) {
            if (!(level.error <= tolerance))
                break;
            if (const auto next = take(all, level.firstIndex + shift, level.indexCount); next.valid)
                best = next, best.error = level.error;
        }
        return best;
    };
    if (tolerance > 0) {
        if (const auto level = simplest(scene.indices, detail.levels, detail.shift); level.valid)
            return level;
        const auto own = std::ranges::equal_range(scene.levels, id, {}, &render::DrawLevel::draw);
        if (const auto level = simplest(scene.levelIndices, own, 0); level.valid)
            return level;
        const auto& set = scene.clusters;
        const auto mesh = detail.clusters != render::clusters::NONE ? detail.clusters
                          : id < set.draws.size() ? set.draws[id] : render::clusters::NONE;
        // Copies of about one size share a cut.
        if (mesh < set.meshes.size() && set.meshes[mesh])
            return {{}, set.meshes[mesh].get(), diffuseHere(*set.meshes[mesh], std::exp2(std::floor(std::log2(tolerance)))), true};
    }
    return take(scene.indices, scene.draws[id].firstIndex, scene.draws[id].indexCount);
}

using DiffuseCut = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
inline DiffuseCut diffuseCut(const DiffuseSource& source) {
    return source.clusters ? render::clusters::pick(*source.clusters, [&](const glm::vec4&, float error) { return error <= source.error; })
                           : DiffuseCut{};
}
inline std::size_t diffuseTriangles(const DiffuseSource& source, const DiffuseCut& cut) {
    std::size_t count = source.indices.size() / 3;
    for (const auto& [page, slot] : cut)
        count += render::clusters::cluster(source.clusters->page(page), slot).triangles();
    return count;
}

// Three corners of every triangle, counterclockwise seen from outside in the space of the mesh. The indices of a
// mirrored draw are the other way round and its clusters are not. Empty when an index has no vertex.
inline std::vector<glm::vec3> diffuseCorners(const render::Scene& scene, const DiffuseSource& source, const DiffuseCut& cut,
                                             bool mirrored) {
    std::vector<glm::vec3> out;
    out.reserve(diffuseTriangles(source, cut) * 3);
    for (const auto index : source.indices) {
        if (index >= scene.vertices.size())
            return {};
        out.push_back(scene.vertices[index].position);
    }
    if (mirrored)
        for (std::size_t i = 0; i < out.size(); i += 3)
            std::swap(out[i + 1], out[i + 2]);
    std::vector<glm::vec3> corners;
    for (const auto& [number, slot] : cut) {
        const auto page = source.clusters->page(number);
        const auto c = render::clusters::cluster(page, slot);
        corners.clear();
        for (std::uint32_t i = 0; i < c.corners(); ++i)
            corners.push_back(render::clusters::corner(source.clusters->head, page, c, i).position);
        for (std::uint32_t t = 0; t < c.triangles(); ++t)
            for (const auto w = page[c.triangle + t]; const unsigned shift : {0u, 8u, 16u})
                out.push_back(corners.at(w >> shift & 255));
    }
    return out;
}

// What the tree of a mesh was made from, to tell after an edit whether it still holds.
struct DiffuseUse {
    std::uint32_t firstVertex = UINT32_MAX, lastVertex = 0; // Of Scene::vertices. Both count.
    // Of Scene::indices: the triangles of the tree, and the whole mesh of its draw, which says how round it is.
    render::SceneEdit::Range list{}, whole{};
    bool apart = false; // The triangles are in Scene::levelIndices.
};
inline DiffuseUse diffuseUse(const render::Scene& scene, const DiffuseSource& source, const render::Draw& draw) {
    DiffuseUse use;
    const std::span all(scene.indices);
    const auto see = [&](std::span<const std::uint32_t> some) {
        for (const auto v : some)
            use.firstVertex = std::min(use.firstVertex, v), use.lastVertex = std::max(use.lastVertex, v);
    };
    see(source.indices); // Clusters have none. They bring their own positions.
    if (!source.indices.empty()) {
        const auto at = std::uintptr_t(source.indices.data()), begin = std::uintptr_t(all.data());
        use.apart = at < begin || at >= begin + all.size_bytes();
        if (!use.apart)
            use.list = {std::uint32_t((at - begin) / sizeof(std::uint32_t)), std::uint32_t(source.indices.size())};
    }
    if (draw.firstIndex <= all.size() && draw.indexCount <= all.size() - draw.firstIndex) {
        use.whole = {draw.firstIndex, draw.indexCount};
        see(all.subspan(draw.firstIndex, draw.indexCount));
    }
    return use;
}
// `levels` says that Scene::levelIndices may hold something else now. No list of an edit names them.
inline bool diffuseKept(const DiffuseUse& use, const render::SceneEdit& change, bool levels) {
    const auto touched = [](std::span<const render::SceneEdit::Range> ranges, std::uint64_t first, std::uint64_t end) {
        return std::ranges::any_of(ranges, [&](const auto& r) { return r.count && r.first < end && std::uint64_t(r.first) + r.count > first; });
    };
    const auto rewritten = [&](const render::SceneEdit::Range& r) { return r.count && touched(change.indices, r.first, std::uint64_t(r.first) + r.count); };
    return !(use.apart && levels) && !rewritten(use.list) && !rewritten(use.whole) &&
           !(use.firstVertex <= use.lastVertex && touched(change.vertices, use.firstVertex, std::uint64_t(use.lastVertex) + 1));
}
} // namespace engine::gpu::detail
