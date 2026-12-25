#pragma once
#include "../render/scene.hpp"
#include "../render/skinning.hpp"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace engine::gpu::detail {
// Which vertices of the deformation tail a frame reads, from the triangles that it draws. A simpler version of a mesh
// uses fewer of its vertices, and the importer puts those first. So a body whose picture comes from clusters is posed
// for the version that its shadows draw, and one that nobody looks at is not posed at all.
class PoseNeed {
  public:
    static constexpr std::uint32_t GAP = 256; // Vertices that one more run would cost.
    static constexpr std::size_t MOST = 256;  // Runs of a frame. More of them join over wider gaps.
    static constexpr std::size_t KEPT = 16;   // Versions of a draw to remember.
    static constexpr std::uint32_t LOOK = 1u << 20; // Indices to look through in a frame, and what the last version has more.

    // `setup` says which vertices a body has, and stays until end().
    void begin(const render::Scene& scene, const render::Skinning* setup) {
        actors = setup;
        left = LOOK;
        if (firstDraw != scene.deform.firstDraw || firstVertex != scene.deform.firstVertex)
            draws.clear();
        firstDraw = scene.deform.firstDraw, firstVertex = scene.deform.firstVertex;
        out.clear();
        whole = firstDraw == UINT32_MAX || firstVertex == UINT32_MAX;
    }
    // One draw, with the triangles that it draws. Still meshes read nothing of the tail.
    void add(const render::Scene& scene, unsigned id, const render::Draw& triangles) {
        if (whole || id < firstDraw || !triangles.indexCount)
            return;
        // The caller may have let go of its triangles.
        if (triangles.firstIndex > scene.indices.size() || triangles.indexCount > scene.indices.size() - triangles.firstIndex) {
            whole = true;
            return;
        }
        if (draws.size() <= id - firstDraw)
            draws.resize(scene.draws.size() - firstDraw);
        auto& known = draws[id - firstDraw];
        auto found = std::ranges::find_if(known, [&](const Version& v) { return v.first == triangles.firstIndex && v.count == triangles.indexCount; });
        if (found == known.end()) {
            if (!left) { // A crowd that arrives together: this frame poses all of the body.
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
    // The scene changed under the device.
    void edited(const render::SceneEdit& change) {
        const auto touches = [](std::span<const render::SceneEdit::Range> ranges, std::uint32_t first, std::uint32_t count) {
            return std::ranges::any_of(ranges, [&](const auto& r) { return r.first < first + count && first < r.first + r.count; });
        };
        for (std::size_t i = 0; i < draws.size(); ++i)
            if (!draws[i].empty())
                std::erase_if(draws[i], [&](const Version& v) { return touches(change.draws, std::uint32_t(firstDraw + i), 1) || touches(change.indices, v.first, v.count); });
    }

  private:
    // The whole body that has this vertex of the scene.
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
    std::vector<std::vector<Version>> draws; // Those seen so far, from the first draw of the tail.
    std::vector<render::SkinRun> out;
    std::uint32_t firstDraw = UINT32_MAX, firstVertex = UINT32_MAX;
    const render::Skinning* actors = nullptr;
    std::uint32_t left = 0; // Of LOOK.
    bool whole = true;
};
} // namespace engine::gpu::detail
