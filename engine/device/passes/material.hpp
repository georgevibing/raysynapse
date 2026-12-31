// SPDX-License-Identifier: MIT
#pragma once

#include "transparency.hpp"

namespace engine::gpu::passes::material {
using Draws = std::span<const unsigned>;

// The camera owns these native streams through its submission. The index
// stream here is the ordinary mesh, before any cluster or thin substitution.
struct Mesh {
    std::uint64_t vertices, indices, instances;
    bool operator==(const Mesh&) const = default;
};
struct Binding {
    mixed::Inputs images;
    Mesh mesh;
};
struct Program {
    int shader, host;
    bool lobed;
};

// The programs of one material that write its depth alone. Null where the pass that shades it has to write the depth.
template<class Sides>
struct DepthPrograms {
    const Sides* whole = nullptr;
    const Sides* cut = nullptr; // For a draw that tests its coverage.
};

// Whether depth can go ahead of colour. `program` says that the API has the programs for it.
[[nodiscard]] constexpr bool separateDepth(bool program, bool inspect, bool jointFiltering) {
    return program && !inspect && !jointFiltering;
}

// How the capture for reflections draws the solid surfaces in front, once separateDepth allows it. Those that cannot
// reflect write their depth alone. The others run a program that ends before the light. Where their triangles are
// large, their depth goes first too, so that only the pixels in front run it. An adapter keeps its order of the draws.
struct Front {
    bool fill;  // The depth of surfaces that cannot reflect is missing, and so is that of `behind`.
    bool first; // The depth of the surfaces in `behind` is there before their program runs.

    // `mark` tells which draws have a program for depth alone. `stored` says that all depth is there, and `always`
    // that this API gains from depth first whatever the size of the triangles.
    template<class Mark>
    [[nodiscard]] static Front prepare(detail::ReceiverDraws& parts, Draws opaque, Draws receivers,
                                       std::span<const render::Draw> draws, std::size_t count, glm::uvec2 size,
                                       bool stored, bool always, Mark&& mark) {
        parts.ahead.assign(count, 0);
        mark(parts.ahead);
        parts.split(opaque, receivers);
        return {!stored, stored || always || detail::depthPays(parts.behind, draws, size.x, size.y, detail::SURFACE_PAYS)};
    }
};

// Decide the attachment store before recording. Only after partitioning do
// we know whether every point receiver had a depth-only program.
struct ReflectionDepth {
    bool store;

    // If the attachment is already recorded, skip the reader scan once
    // we know a light point needs a replacement depth pass.
    [[nodiscard]] static mixed::Producer producer(bool points, Draws whole, const auto& covered) {
        return (!points || whole.empty()) && covered() ? mixed::Producer::reflection : mixed::Producer::partial;
    }

    [[nodiscard]] mixed::Producer producer(bool points, Draws whole) const {
        return producer(points, whole, [this] { return store; });
    }
};

// Preserve draw order. Some adapters select a shader for each run. A
// pipeline with a native per-material dispatcher keeps the entire batch.
class Surfaces {
  public:
    Surfaces(mixed::Recording& attempt, Mesh buffers, const render::Scene& source,
             std::size_t splitPrograms, detail::LobeRoute route, std::span<const std::uint8_t> behind)
        : camera(attempt), mesh(buffers), scene(source), programs(splitPrograms), lobes(route), seeing(behind) {}

    // The depth of the draws that have a program for it, or only their marks in `ahead`. `programs(ids, program)` returns
    // the DepthPrograms of a run, and `draw(ids, sides, program)` draws a part of it. Marks and draws follow one decision.
    template<class Programs, class Draw>
    void depth(Binding live, Draws ids, const auto& masked, std::vector<std::uint8_t>* ahead, Programs&& programsOf, Draw&& draw) const {
        if (ahead && ahead->size() != scene.draws.size())
            throw std::invalid_argument("Invalid depth receiver table");
        const auto mark = [&](Draws part) {
            for (auto id : part)
                ahead->at(id) = 1;
        };
        runs(live, ids, false, [&](Draws run, Program program) {
            const auto selectRange = [&](Draws part) {
                const auto [whole, cut] = programsOf(part, program);
                if (!whole && !cut)
                    return;
                detail::splitCoverage(part, masked, whole, std::optional(cut), [&](Draws batch, auto sides) {
                    if (sides && ahead)
                        mark(batch);
                    else if (sides)
                        draw(batch, *sides, program);
                });
            };
            if (!program.lobed)
                return selectRange(run);
            detail::splitGlass(run, scene, [&](Draws part, bool glass) {
                if (!glass)
                    selectRange(part);
                else if (ahead)
                    mark(part); // No depth in either the reflection or camera pass.
            });
        });
    }

    // Packed dispatchers have already partitioned the draw list. Run-based
    // dispatchers retain readers, glass and scattering draws as they go.
    template<class Draw>
    void opaque(Binding live, Draws ids, transparency::Lists& late, bool copy, bool blur, Draw&& draw) const {
        runs(live, ids, true, [&](Draws run, Program program) {
            if (copy && late.holdReader(run, program.shader, scene, lobes, seeing))
                return;
            if (program.lobed && (copy || blur)) {
                detail::holdLobes(run, scene, copy ? &late.glass : nullptr,
                                  blur && program.host < 0 ? &late.skin : nullptr,
                                  [&](Draws part) { draw(part, program); });
            } else
                draw(run, program);
        });
    }

    // Blended panes, held readers and independently drawn thin pieces
    // prevent the reflection surface depth from covering this camera.
    [[nodiscard]] ReflectionDepth covers(bool eligible, Draws all, Draws ordinary, Draws panes) const {
        return {eligible && panes.empty() && all.size() == ordinary.size() && !detail::anySeeing(all, scene, seeing)};
    }

  private:
    mixed::Recording& camera;
    const Mesh mesh;
    const render::Scene& scene;
    const std::size_t programs;
    const detail::LobeRoute lobes;
    const std::span<const std::uint8_t> seeing;

    template<class Emit>
    void runs(Binding live, Draws ids, bool color, Emit&& emit) const {
        const bool invalid = !mesh.vertices || !mesh.indices || !mesh.instances ||
                             mesh.vertices == mesh.indices || mesh.vertices == mesh.instances ||
                             mesh.indices == mesh.instances;
        if (live.mesh != mesh || (!ids.empty() && invalid))
            throw std::invalid_argument("Missing, overlapping or stale material streams");
        camera.geometry(live.images, color, [&] {
            detail::splitShaders(ids, scene, programs != 0, lobes, [&](Draws run, int shader) {
                if (shader >= 0 && std::size_t(shader) >= programs)
                    throw std::invalid_argument("Camera material program is unavailable");
                emit(run, Program{shader, lobes.host(shader), lobes.lobed(shader)});
            });
        });
    }
};
} // namespace engine::gpu::passes::material
