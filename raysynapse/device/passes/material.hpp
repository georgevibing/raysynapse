// SPDX-License-Identifier: MIT
#pragma once

#include "transparency.hpp"
#include <optional>

namespace raysynapse::gpu::passes::material {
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

// Whether a depth prepass is possible. `program`: the API has the depth-only programs.
[[nodiscard]] constexpr bool separateDepth(bool program, bool inspect, bool jointFiltering) {
    return program && !inspect && !jointFiltering;
}

// How the reflection capture draws the solid front surfaces, if separateDepth() allows it. Surfaces that cannot reflect
// write depth only. The others use a program that ends before lighting. Where their triangles are large, a depth prepass
// limits it to the visible pixels. The draw order of the backend is kept.
struct Front {
    bool fill;  // The depth of surfaces that cannot reflect is missing, and so is that of `behind`.
    bool first; // `behind` has a depth prepass.

    // `mark` tells which draws have a depth-only program. `stored`: all depth already exists. `always`: a depth prepass is
    // faster on this API for every triangle size.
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

// Draws the solid part of the camera image and the background in one pass, in the same order on every API.
//   surfaces()      see Surfaces::opaque
//   pieces(marked)  thin draws: the strips that are marked as thin, or the rest of their triangles
//   sky()
//   fog(), mist()   the air in front of the background, which has no surface to apply it. Fog includes the far air
// With `foreground` the strips are drawn after the image is finished. See output::foreground.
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
    [[nodiscard]] const render::Scene& content() const { return scene; }

    // The runs of a list with a depth prepass. Glass of a shader with lobes is separate: emit(run, program, glass).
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
} // namespace raysynapse::gpu::passes::material
