#pragma once
#include "../render/scene.hpp"
#include "../render/skinning.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::gpu::detail {
// Reject a foreign or stale pose before it can determine a GPU buffer size,
// storage range or resource flag. No texture callbacks have run at this point.
inline void checkSkinSource(const render::Scene& scene, const render::Skinning* setup, bool bend) {
    if (!setup)
        return;
    if (bend)
        throw std::invalid_argument("GPU skinning and bends cannot share the deformation tail");
    setup->associate(scene);
}

// A direct pose keeps its previous positions in the scene buffer. The same
// ownership rule applies on a device that has to use separate output.
inline void checkSkinWrites(const render::Skinning* setup, std::span<const render::SceneEdit::Range> writes) {
    if (setup && setup->output() == render::Skinning::Output::scene)
        for (const auto& range : writes)
            if (range.count && std::uint64_t(range.first) + range.count > setup->firstVertex())
                throw std::invalid_argument("Skinning::Output::scene owns the tail. Use Skinning::reshape to change it");
}

// A storage binding for the result starts at the first posed vertex.
inline bool fitsSkinOutput(const render::Skinning* setup, std::uint64_t alignment, std::uint64_t binding) {
    return setup && setup->output() == render::Skinning::Output::scene && alignment &&
           std::uint64_t(setup->firstVertex()) * sizeof(render::Vertex) % alignment == 0 &&
           std::uint64_t(setup->vertices()) * sizeof(render::Vertex) <= binding;
}

// Selects the vertices of the deformation tail that a frame reads, from the triangles that it draws. A coarser detail
// level uses fewer vertices of a mesh, and the importer stores those first. So a body drawn from clusters is posed
// only for the level that its shadows draw, and a body that no pass reads is not posed.
class PoseNeed {
  public:
    static constexpr std::uint32_t GAP = 256; // Cost of an additional range, in vertices.
    static constexpr std::size_t MOST = 256;  // Maximum ranges in a frame. Above it, ranges merge over wider gaps.
    static constexpr std::size_t KEPT = 16;   // Cached detail levels of a draw.
    static constexpr std::uint32_t LOOK = 1u << 20; // Maximum indices to scan in a frame. The last level may exceed it.

    // `setup` has the vertex range of every body and must stay valid until end().
    void begin(const render::Scene& scene, const render::Skinning* setup) {
        actors = setup;
        left = LOOK;
        if (firstDraw != scene.deform.firstDraw || firstVertex != scene.deform.firstVertex)
            draws.clear();
        firstDraw = scene.deform.firstDraw, firstVertex = scene.deform.firstVertex;
        out.clear();
        whole = firstDraw == UINT32_MAX || firstVertex == UINT32_MAX;
    }
    // One draw, with the triangles that it draws. Static meshes do not read the tail.
    void add(const render::Scene& scene, unsigned id, const render::Draw& triangles) {
        if (whole || id < firstDraw || !triangles.indexCount)
            return;
        // The caller may have released its index data.
        if (triangles.firstIndex > scene.indices.size() || triangles.indexCount > scene.indices.size() - triangles.firstIndex) {
            whole = true;
            return;
        }
        if (draws.size() <= id - firstDraw)
            draws.resize(scene.draws.size() - firstDraw);
        auto& known = draws[id - firstDraw];
        auto found = std::ranges::find_if(known, [&](const Version& v) { return v.first == triangles.firstIndex && v.count == triangles.indexCount; });
        if (found == known.end()) {
            if (!left) { // The budget is spent, for example when many bodies appear at once. Pose the whole body.
                add(scene.indices[triangles.firstIndex]);
                return;
            }
            left -= std::min(left, triangles.indexCount);
            std::uint32_t low = UINT32_MAX, high = 0;
            for (std::uint32_t i = 0; i < triangles.indexCount; ++i) {
                const auto vertex = scene.indices[triangles.firstIndex + i];
                low = std::min(low, vertex), high = std::max(high, vertex);
            }
            if (low < firstVertex) {
                whole = true;
                return;
            }
            if (known.size() == KEPT)
                known.erase(known.begin());
            known.push_back({triangles.firstIndex, triangles.indexCount, {low - firstVertex, high - low + 1}});
            found = known.end() - 1;
        }
        out.push_back(found->reach);
    }
    void end(render::SkinNeed& need) {
        need.all = whole;
        need.runs.clear();
        if (whole)
            return;
        for (std::uint32_t gap = GAP;; gap *= 4) {
            render::SkinNeed::join(out, gap);
            if (out.size() <= MOST)
                break;
        }
        need.runs = out;
    }
    // Invalidates the entries that a scene edit affects.
    void edited(const render::SceneEdit& change) {
        const auto touches = [](std::span<const render::SceneEdit::Range> ranges, std::uint32_t first, std::uint32_t count) {
            return std::ranges::any_of(ranges, [&](const auto& r) { return r.first < first + count && first < r.first + r.count; });
        };
        for (std::size_t i = 0; i < draws.size(); ++i)
            if (!draws[i].empty())
                std::erase_if(draws[i], [&](const Version& v) { return touches(change.draws, std::uint32_t(firstDraw + i), 1) || touches(change.indices, v.first, v.count); });
    }

  private:
    // The whole body that contains this vertex of the scene.
    void add(std::uint32_t vertex) {
        for (std::size_t actor = 0; actors && actor < actors->actors(); ++actor)
            if (actors->alive(actor) && vertex - actors->firstVertex(actor) < actors->vertices(actor)) {
                out.push_back({actors->firstVertex(actor) - firstVertex, std::uint32_t(actors->vertices(actor))});
                return;
            }
        whole = true;
    }
    struct Version {
        std::uint32_t first, count; // In Scene::indices.
        render::SkinRun reach;
    };
    std::vector<std::vector<Version>> draws; // Cached levels, from the first draw of the tail.
    std::vector<render::SkinRun> out;
    std::uint32_t firstDraw = UINT32_MAX, firstVertex = UINT32_MAX;
    const render::Skinning* actors = nullptr;
    std::uint32_t left = 0; // Remaining budget of LOOK.
    bool whole = true;
};
} // namespace raysynapse::gpu::detail
