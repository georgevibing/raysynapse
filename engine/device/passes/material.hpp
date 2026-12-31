// SPDX-License-Identifier: MIT
#pragma once

#include "transparency.hpp"
#include <optional>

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

// The solid part of the camera's picture and what stands behind it, in one pass and in this order on every API.
//   surfaces()      see Surfaces::opaque
//   pieces(marked)  thin draws: the strips that are marked as thin, or the rest of their triangles
//   sky()
//   fog(), mist()   the air in front of the background, which has no surface to carry it. Fog has the far air in it
// With `foreground` the strips wait for the finished picture. See output::foreground.
template<class Thin, class Solid, class Pieces, class Sky, class Fog, class Mist>
void solids(const Thin& thin, bool foreground, bool fogged, bool misty, Solid&& surfaces, Pieces&& pieces, Sky&& sky, Fog&& fog, Mist&& mist) {
    surfaces();
    if (!thin.remainders.empty())
        pieces(false);
    if (!foreground && !thin.features.empty())
        pieces(true);
    sky();
    if (fogged)
        fog();
    else if (misty)
        mist();
}

// Preserve draw order. Some adapters select a shader for each run. A
// pipeline with a native per-material dispatcher keeps the entire batch.
class Surfaces {
  public:
    Surfaces(mixed::Recording& attempt, Mesh buffers, const render::Scene& source,
             std::size_t splitPrograms, detail::LobeRoute route, std::span<const std::uint8_t> behind)
        : camera(attempt), mesh(buffers), scene(source), programs(splitPrograms), lobes(route), seeing(behind) {}

    // The runs of a list whose depth goes ahead, with the glass of a lobed shader apart: emit(run, program, glass).
    template<class Emit>
    void parts(Binding live, Draws ids, Emit&& emit) const {
        runs(live, ids, false, [&](Draws run, const Program& program) {
            split(run, program, [&](Draws part, bool glass) { emit(part, program, glass); });
        });
    }
    // The same for one run: emit(part, glass).
    template<class Emit>
    void split(Draws run, const Program& program, Emit&& emit) const {
        if (program.lobed)
            detail::splitGlass(run, scene, emit);
        else
            emit(run, false);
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

    // Blended surfaces in their order. `emitter` draws a run of filtered emitters where they have a program of their own.
    template<class Instance, class Emitter, class Draw>
    void blended(Draws ids, std::span<const Instance> instances, bool apart, Emitter&& emitter, Draw&& draw) const {
        const auto plain = [&](Draws part) {
            detail::splitShaders(part, scene, programs != 0, lobes, [&](Draws run, int shader) {
                draw(run, Program{shader, lobes.host(shader), lobes.lobed(shader)});
            });
        };
        if (!apart)
            return plain(ids);
        detail::splitEmitters(ids, instances, [&](Draws part, bool own) {
            if (own)
                emitter(part);
            else
                plain(part);
        });
    }

    // Blended panes, held readers and independently drawn thin pieces
    // prevent the reflection surface depth from covering this camera.
    [[nodiscard]] bool covers(bool eligible, Draws all, Draws ordinary, Draws panes) const {
        return eligible && panes.empty() && all.size() == ordinary.size() && !detail::anySeeing(all, scene, seeing);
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
