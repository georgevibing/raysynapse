// SPDX-License-Identifier: MIT
#pragma once
// Selects the triangles that live indirect light traces for a draw: the coarsest level of detail within an error bound.
// See docs/indirect-light.md.
#include "../render/error-scale.hpp"
#include "../render/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace raysynapse::gpu::detail {
// Levels of detail that DrawStyle provides for one draw.
struct DiffuseDetail {
    std::span<const render::MeshLevel> levels{};
    std::uint32_t shift = 0, clusters = render::clusters::NONE;
    bool glows = false; // Emissive now, or emissive in its material.
};

struct DiffuseSource {
    std::span<const std::uint32_t> indices;       // Into Scene::vertices, three per triangle. Empty with clusters.
    const render::clusters::Data* clusters = nullptr;
    float error = 0; // Maximum geometric error in mesh units.
    bool valid = true;
    std::uint64_t first = 0;
    bool apart = false; // The range is in Scene::levelIndices instead of Scene::indices.
};

// A compact hierarchy is valid only for this exact choice of rigid meshes.
struct ProbeRange {
    std::uint32_t draw, count;
    std::uint64_t first;
    bool apart;
    bool operator==(const ProbeRange&) const = default;
};
inline bool sameProbeSelection(std::span<const ProbeRange> resident, std::span<const ProbeRange> requested) {
    return std::ranges::equal(resident, requested);
}
inline constexpr unsigned PROBE_INDEX_LIMIT = 3u * 524288;

// The same concatenation order supplies primitive IDs for ray hits. Reject a bad
// selection as a whole, before uploading indices or building any GPU geometry.
inline bool packProbeIndices(const render::Scene& scene, std::span<const ProbeRange> ranges,
                             std::vector<std::uint32_t>& indices) {
    unsigned total = 0, nextDraw = 0;
    for (const auto& range : ranges) {
        const auto& all = range.apart ? scene.levelIndices : scene.indices;
        if (range.draw < nextDraw || range.draw >= scene.draws.size() || range.draw >= scene.deform.firstDraw ||
            !range.count || range.count % 3 || range.count > PROBE_INDEX_LIMIT - total ||
            range.first > all.size() || range.count > all.size() - range.first)
            return false;
        total += range.count;
        nextDraw = range.draw + 1;
    }
    if (!total)
        return false;
    indices.clear();
    indices.reserve(total);
    for (const auto& range : ranges) {
        const auto& all = range.apart ? scene.levelIndices : scene.indices;
        const auto span = std::span(all).subspan(std::size_t(range.first), range.count);
        if (std::ranges::any_of(span, [&](auto index) { return index >= scene.vertices.size(); }))
            return false;
        indices.insert(indices.end(), span.begin(), span.end());
    }
    return true;
}

// Probe spacing of the finest level in metres, and the error bound of a simplified mesh.
inline constexpr float DIFFUSE_SPACING = .75f, DIFFUSE_ERROR = DIFFUSE_SPACING / 8;

// Error bound of a simplified mesh in mesh units. Limited by the thinnest side, so that a thin wall keeps both faces,
// and more strictly for emissive draws, so that they keep their area.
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

// Smallest error, at least `error`, whose cut needs no page that is still streaming. The coarsest level is always
// resident. Visits only records coarser than the result.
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

// Order of preference: levels of the DrawStyle, levels of the scene, a cut of the clusters, the full mesh.
inline DiffuseSource diffuseSource(const render::Scene& scene, unsigned id, const DiffuseDetail& detail, float tolerance) {
    const auto take = [&scene](std::span<const std::uint32_t> all, std::uint64_t first, std::uint64_t count) {
        const bool fits = count && count % 3 == 0 && first <= all.size() && count <= all.size() - first;
        return DiffuseSource{fits ? all.subspan(std::size_t(first), std::size_t(count)) : all.first(0),
                             nullptr, 0, fits, first, all.data() != scene.indices.data()};
    };
    // Ordered from fine to coarse with nondecreasing error.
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
        // The tolerance is rounded down to a power of two, so instances of similar size share a cut.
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

// Triangle corners in mesh space, counterclockwise seen from outside. The indices of a mirrored draw have reversed
// winding, its clusters do not. Empty when an index is out of range.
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

// Source ranges of a mesh tree, used to detect whether an edit invalidates it.
struct DiffuseUse {
    std::uint32_t firstVertex = UINT32_MAX, lastVertex = 0; // Inclusive range in Scene::vertices.
    // Ranges in Scene::indices: the triangles of the tree, and the full mesh of the draw, which determines its
    // roundness.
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
    see(source.indices); // Empty for clusters, which store their own positions.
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
// `levels` is true when Scene::levelIndices may have changed, because edits do not list its ranges.
inline bool diffuseKept(const DiffuseUse& use, const render::SceneEdit& change, bool levels) {
    const auto touched = [](std::span<const render::SceneEdit::Range> ranges, std::uint64_t first, std::uint64_t end) {
        return std::ranges::any_of(ranges, [&](const auto& r) { return r.count && r.first < end && std::uint64_t(r.first) + r.count > first; });
    };
    const auto rewritten = [&](const render::SceneEdit::Range& r) { return r.count && touched(change.indices, r.first, std::uint64_t(r.first) + r.count); };
    return !(use.apart && levels) && !rewritten(use.list) && !rewritten(use.whole) &&
           !(use.firstVertex <= use.lastVertex && touched(change.vertices, use.firstVertex, std::uint64_t(use.lastVertex) + 1));
}
} // namespace raysynapse::gpu::detail
