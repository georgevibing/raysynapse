// SPDX-License-Identifier: MIT
#pragma once

#include "transparency.hpp"
#include "visibility.hpp"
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

// What the capture for reflections draws into: the view of a mirror, and the surfaces in front of the camera.
enum class Target : std::uint8_t { mirror, front };
// How it draws a list of them.
enum class Capture : std::uint8_t {
    mirrored, // Lit, and cut at the plane of the mirror.
    whole,    // Each draw writes its own depth.
    lean,     // The same, by a program that ends before the light where there is one.
    behind,   // Such a program too. The depth of the list is there.
};
struct CaptureOptions {
    bool points;         // Light points will stand on the depth of the camera.
    bool split = false;  // There are programs for depth alone. See Front.
    bool always = false; // See Front::prepare.
    bool covers = false; // separateDepth() holds, so the camera may go on with the depth of the capture.
    bool joined = false; // The surfaces in front have their place beside the mirrored view, in one pass and with depth of their own.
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

    // The step that a trace for reflections starts from. `ordinary` are the opaque draws without thin pieces. The adapter
    // opens a target and calls back with its commands:
    //   open(target, emit, keeps)  one pass around `emit`. keeps() tells whether its depth has to stay for the camera
    //   enter(to, target)          the constants and the size of what follows
    //   depth(to, ids, ahead)      see Surfaces::depth
    //   draw(to, ids, how)
    //   sky(to)                    behind the mirrored view
    // Returns what the camera depth holds afterwards, or `none` where the capture left it alone.
    template<class Packet, class Open, class Enter, class Depth, class Draw, class Sky>
    [[nodiscard]] mixed::Producer capture(const Packet& packet, Draws ordinary, std::span<const render::Draw> triangles,
                                          detail::ReceiverDraws& parts, visibility::Rounds& rounds, const CaptureOptions& has,
                                          Open&& open, Enter&& enter, Depth&& depth, Draw&& draw, Sky&& sky) const {
        const bool mirrored = packet.mirror.index != UINT32_MAX, some = packet.captureFront();
        // Nothing hides or stands for a draw in the mirror, which has a list of its own.
        const auto mirror = [&](auto& to) {
            enter(to, Target::mirror);
            rounds.leave();
            draw(to, Draws(packet.mirrorDraws), Capture::mirrored);
            rounds.camera();
            sky(to);
        };
        // Glass writes depth here, so the trace starts at the front surface.
        const auto front = [&](auto& to) {
            if (!some)
                return;
            enter(to, Target::front);
            if (has.split) {
                const auto plan = Front::prepare(parts, packet.opaque, packet.receivers, triangles, scene.draws.size(),
                                                 {packet.temporal.width, packet.temporal.height}, !has.joined && camera.hasDepth(),
                                                 has.always, [&](auto& ahead) { depth(to, Draws(packet.opaque), &ahead); });
                if (plan.fill) {
                    depth(to, Draws(parts.depth), nullptr);
                    if (plan.first)
                        depth(to, Draws(parts.behind), nullptr);
                }
                draw(to, Draws(parts.whole), Capture::whole);
                draw(to, Draws(parts.behind), plan.first ? Capture::behind : Capture::lean);
            } else
                draw(to, Draws(packet.opaque), Capture::whole);
            draw(to, Draws(packet.panes), Capture::whole);
        };
        if (mirrored && has.joined) {
            open(Target::mirror, [&](auto& to) { mirror(to), front(to); }, [] { return false; });
            return mixed::Producer::none;
        }
        if (mirrored)
            open(Target::mirror, mirror, [] { return false; });
        // The camera pass starts with the same depth, unless a blended surface or a thin one adds to it. Where nothing
        // draws, the depth that was there stays.
        std::optional<bool> covered; // It looks through all draws, and only where someone asks.
        const auto keeps = [&] {
            if (!some)
                return camera.hasDepth();
            if (!covered)
                covered = covers(has.covers, packet.opaque, ordinary, packet.panes);
            return *covered;
        };
        open(Target::front, front, keeps);
        if (!some)
            return mixed::Producer::none;
        // A light point needs the depth of its surface alone, which a whole draw does not leave.
        return (!has.points || parts.whole.empty()) && keeps() ? mixed::Producer::reflection : mixed::Producer::partial;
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
