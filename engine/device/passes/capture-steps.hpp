// SPDX-License-Identifier: MIT
#pragma once

#include "mixed.hpp"
#include "scene-steps.hpp"
#include "visibility.hpp"

// The step of frame-order.hpp that a trace for reflections starts from, and the trace.
namespace engine::gpu::passes::scene {

// What differs between the adapters in surfaces(), by name.
struct Capture {
    // The draws fall into those that need a depth alone and those that a trace starts from. See material::Front. Vulkan has
    // the programs for it too, but nobody has measured it there yet.
    bool parts = false;
    bool always = false; // Their depth goes first whatever the size of the triangles. See Front::prepare.
    bool covers = false; // material::separateDepth() holds, so the camera may go on with this depth.
    bool points = false; // Light points will stand on it. They need the depth of their surface alone.
    // The depth here is not that of the camera. It starts empty, and nobody reads it later: on Vulkan the first depth of the
    // view comes after this step and clears it.
    bool apart = false;
    // The object test of this view and the second look at its clusters come later. So every object draws, with the clusters
    // of the first look. See frame::captureLeads. Nobody has measured the other order on Vulkan yet.
    bool early = false;
    // The surfaces have their place below the mirrored view and share its pass, with a depth that is not the camera's. It
    // saves a pass where a view can do that. See JoinsPlaces.
    bool joined = false;
    // Surfaces that write their depth here end before the light too, not only those of `parts`. In a browser that would
    // compile more programs, and nobody has measured it there yet.
    bool brief = false;
    // Whose depth goes first in the mirrored view, and in front among the surfaces that the plan of `parts` leaves without
    // one. It spares the light of what is hidden. Only Direct3D 12 does it, and nobody has measured the others with it yet.
    Ahead mirror = Ahead::none, front = Ahead::none;
};

// The surfaces that a trace for reflections starts from: the mirrored view with its light, and then what stands in front of
// the camera. `ordinary` are the opaque draws without thin pieces, and `sky(to)` draws behind the mirrored view.
// Returns what the camera depth holds afterwards, or `none` where this left it alone.
template<SceneView View, class Holes, class Live, class Packet, class Sky>
[[nodiscard]] mixed::Producer surfaces(View& view, const Shaders& shaders, Solids<Holes, Live> solids, const mixed::Recording& camera, const Packet& packet,
                                       Draws ordinary, std::span<const render::Draw> triangles, detail::ReceiverDraws& parts, visibility::Rounds& rounds,
                                       const Capture& has, Sky&& sky) {
    using rhi::Look;
    constexpr Shading lit{}, traced{Look::record, Look::recordBehind};
    solids.inspect = false; // A reflection shows the surfaces, whatever the camera counts.
    const bool mirrored = packet.mirror.index != UINT32_MAX, some = packet.captureFront();
    const auto list = [&](auto& to, Draws ids, Ahead ahead, const Shading& with) {
        if (ahead == Ahead::cuts || ahead == Ahead::plane)
            depth(view, to, solids, ids, ahead, true);
        shaders.runs(ids, [&](Draws run, const material::Program& shader) {
            // A browser has such a program for lobes only where their depth is there. So that goes first.
            if (with.whole != Look::record || !shader.lobed || view.programs(Look::record, shader, run))
                return shade(view, to, solids, shader, run, ahead, nullptr, with);
            if (ahead != Ahead::all)
                depth(view, to, solids, run, Ahead::all, true);
            draw(view, to, Look::recordBehind, shader, run);
        });
    };
    if (mirrored) {
        auto& to = view.open({.label = has.joined ? "Mirror and front surfaces" : "Mirrored view", .place = rhi::Place::mirror, .depth = {.after = false}});
        // Nothing hides or stands for a draw in the mirror, which has a list of its own.
        rounds.leave();
        list(to, packet.mirrorDraws, has.mirror, lit);
        rounds.camera();
        sky(to);
    }
    const auto front = [&](auto& to) {
        if (has.early) {
            rounds.camera(clusters::Current::Rounds::first);
            rounds.untested();
        }
        const auto& with = has.brief ? traced : lit;
        if (!has.parts)
            list(to, packet.opaque, has.front, with);
        else {
            const bool there = !has.joined && !has.apart && camera.hasDepth();
            const auto plan = material::Front::prepare(parts, packet.opaque, packet.receivers, triangles, shaders.scene.draws.size(),
                                                       {packet.temporal.width, packet.temporal.height}, there, has.always,
                                                       [&](auto& ahead) { depth(view, to, solids, packet.opaque, Ahead::all, true, &ahead); });
            if (plan.fill) {
                depth(view, to, solids, parts.depth, Ahead::all, true);
                if (plan.first)
                    depth(view, to, solids, parts.behind, Ahead::all, true);
            }
            list(to, parts.whole, has.front, with);
            list(to, parts.behind, plan.first ? Ahead::all : has.front, traced);
        }
        // Blended panes write depth here, so the trace starts at the front surface.
        list(to, packet.panes, has.front, with);
    };
    if (has.joined && mirrored) {
        if constexpr (JoinsPlaces<View>) {
            if (some)
                front(view.next(rhi::Place::capture));
            view.close();
            return mixed::Producer::none;
        } else
            throw std::logic_error("The mirrored view has no place beside it");
    }
    // The camera pass starts with the same depth, unless a blended surface or a thin one adds to it. Where nothing draws,
    // the depth that was there stays. Glass is no exception: its program leaves no pixel in this step, so it is in no depth.
    const bool keeps = !has.apart && (some ? solids.surfaces.covers(has.covers, packet.opaque, ordinary, packet.panes) : camera.hasDepth());
    auto& to = view.open({.label = "Reflection surfaces", .place = rhi::Place::capture, .depth = {!has.apart && camera.hasDepth(), keeps}});
    if (some)
        front(to);
    view.close();
    if (!some || has.apart)
        return mixed::Producer::none;
    // A light point needs the depth of its surface alone, which a whole draw does not leave.
    return (!has.points || parts.whole.empty()) && keeps ? mixed::Producer::reflection : mixed::Producer::partial;
}

// What those surfaces reflect. `kept` is what the trace has of this view, and `turn` the history that this frame writes. In a
// frame with a mirrored view `mirror(loans)` lends that one too.
template<RunsEffects View, class Trace, class Now, class Packet, class Effects, class Mirror>
void reflections(View& view, const Trace& pass, typename Trace::View& kept, const Now& now, const Packet& packet, const Effects& effects, unsigned turn,
                 Mirror&& mirror) {
    auto numbers = now.reflection.constants(kept.past, packet.camera, effects.screenReflections, {packet.temporal.width, packet.temporal.height},
                                            kept.before.levels, packet.view.sampling == render::Sampling::temporal, now.air.camera.work.ground);
    typename Trace::Loans loans{view.lent(Image::colour), view.lent(Image::motion), view.lent(Image::history)};
    if (packet.mirror.index != UINT32_MAX) {
        mirrorTrace(numbers, packet.mirror, now.frame, effects.reflections);
        mirror(loans);
    }
    auto recorder = view.recorder();
    pass.record(view.gpu(), recorder, kept, loans, numbers, turn);
}

} // namespace engine::gpu::passes::scene
