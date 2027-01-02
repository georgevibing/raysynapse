// SPDX-License-Identifier: MIT
#pragma once

#include "mixed.hpp"
#include "scene-steps.hpp"
#include "visibility.hpp"

// The capture of surface attributes for reflections, and the trace. See frame-order.hpp.
namespace raysynapse::gpu::passes::scene {

// Differences between the backends in surfaces(), by name.
struct Capture {
    // Draws are split into those that only need depth and those that a trace starts from. See material::Front. Not enabled
    // on Vulkan, although its programs exist.
    bool parts = false;
    bool always = false; // Always use a depth prepass, independent of triangle size. See Front::prepare.
    bool covers = false; // material::separateDepth() holds, so the camera can continue with this depth.
    bool points = false; // Light points are placed on it. They need the depth of their surface only.
    // This step uses a separate depth, which starts empty and is not read later. On Vulkan the first depth of the view
    // follows this step and clears it.
    bool apart = false;
    // The object test of this view and its second cluster round come later, so every object is drawn, with the clusters of
    // the first round. See frame::captureLeads.
    bool early = false;
    // The surfaces are stored below the mirrored view and share its pass, with a separate depth. Saves a pass where a view
    // supports it. See JoinsPlaces.
    bool joined = false;
    // Surfaces that write their depth here also end before lighting, not only those of `parts`. In WebGPU this requires
    // more programs and is not enabled.
    bool brief = false;
    // Depth prepass in the mirrored view, and for front surfaces that the plan of `parts` leaves without one. Avoids
    // shading hidden surfaces. Enabled on Direct3D 12 only.
    Ahead mirror = Ahead::none, front = Ahead::none;
};

// The surfaces that a reflection trace starts from: the mirrored view with lighting, then the front surfaces of the camera.
// `ordinary`: opaque draws without thin parts. `sky(to)` draws the background of the mirrored view. Returns what the camera
// depth contains afterwards, or `none` if it was not changed.
template<SceneView View, class Holes, class Live, class Packet, class Sky>
[[nodiscard]] mixed::Producer surfaces(View& view, const Shaders& shaders, Solids<Holes, Live> solids, const mixed::Recording& camera, const Packet& packet,
                                       Draws ordinary, std::span<const render::Draw> triangles, detail::ReceiverDraws& parts, visibility::Rounds& rounds,
                                       const Capture& has, Sky&& sky) {
    using rhi::Look;
    constexpr Shading lit{}, traced{Look::record, Look::recordBehind};
    solids.inspect = false; // Reflections show shaded surfaces, also if the camera counts layers.
    const bool mirrored = packet.mirror.index != UINT32_MAX, some = packet.captureFront();
    const auto list = [&](auto& to, Draws ids, Ahead ahead, const Shading& with) {
        if (ahead == Ahead::cuts || ahead == Ahead::plane)
            depth(view, to, solids, ids, ahead, true);
        shaders.runs(ids, [&](Draws run, const material::Program& shader) {
            // WebGPU has this program for materials with lobes only with an existing depth, so a depth prepass comes first.
            if (with.whole != Look::record || !shader.lobed || view.programs(Look::record, shader, run))
                return shade(view, to, solids, shader, run, ahead, nullptr, with);
            if (ahead != Ahead::all)
                depth(view, to, solids, run, Ahead::all, true);
            draw(view, to, Look::recordBehind, shader, run);
        });
    };
    if (mirrored) {
        auto& to = view.open({.label = has.joined ? "Mirror and front surfaces" : "Mirrored view", .place = rhi::Place::mirror, .depth = {.after = false}});
        // The mirrored view has its own list, without occlusion culling or clusters.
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
    // The camera pass can start with the same depth, unless a blended or thin surface adds to it. If nothing is drawn, the
    // existing depth stays valid. Glass does not matter, because its program discards every pixel in this step.
    const bool keeps = !has.apart && (some ? solids.surfaces.covers(has.covers, packet.opaque, ordinary, packet.panes) : camera.hasDepth());
    auto& to = view.open({.label = "Reflection surfaces", .place = rhi::Place::capture, .depth = {!has.apart && camera.hasDepth(), keeps}});
    if (some)
        front(to);
    view.close();
    if (!some || has.apart)
        return mixed::Producer::none;
    // A light point needs the depth of its surface only, which a whole draw does not provide.
    return (!has.points || parts.whole.empty()) && keeps ? mixed::Producer::reflection : mixed::Producer::partial;
}

// Traces those surfaces. `kept`: state of the trace for this view. `turn`: index of the history that this frame writes. In
// a frame with a mirrored view `mirror(loans)` adds its images.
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

} // namespace raysynapse::gpu::passes::scene
