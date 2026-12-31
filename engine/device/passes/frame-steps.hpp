// SPDX-License-Identifier: MIT
#pragma once

#include "capture-steps.hpp"
#include "depth-steps.hpp"
#include "effect-set.hpp"
#include "effect-steps.hpp"
#include "frame-order.hpp"
#include "front-steps.hpp"
#include "scene-steps.hpp"
#include "world-steps.hpp"
#include <cstdint>
#include <span>

// The body of a frame: what each step of frame-order.hpp does, from the sky to the finished scene. output.hpp and
// picture-steps.hpp go on from there.
namespace engine::gpu::passes::frame {

// For a place of Body where an adapter has nothing to do.
struct Nothing {
    template<class... Given> constexpr void operator()(Given&&...) const {}
};

// What follows joints in this frame, and who lends its vertices. See scene::pose().
template<class Tail, class All>
struct Pose {
    bool skins, bends;
    Tail tail;
    All all;
};

// All that an adapter gives for it: the effects, what the view has decided before its first command, and by name what only
// one graphics API does or does in its own way. Nothing in it outlives the walk.
template<class Gpu, class Clusters, class Now, class Packet, class Effects, class Sky, class Rain, class Picks, class Trace, class Solids, class Thin,
         class Bounce, class Posing, class Before, class After, class DrawSky, class Strips, class Pages, class Above, class Reads, class Copied, class Copy,
         class Trees = Nothing, class Rays = Nothing, class Posed = Nothing, class Mirror = Nothing, class Tested = Nothing, class Behind = Nothing,
         class Covered = Nothing, class Clouds = Nothing, class Snapshot = Nothing, class Masks = Nothing, class Adjust = Nothing>
struct Body {
    const Now& now; // A view::Prepared.
    const Packet& packet;
    const Effects& effects;
    const mixed::Camera& camera;
    mixed::Recording& work;

    ViewEffects<Gpu>& parts;             // See effect-set.hpp.
    SceneEffects<Gpu, Clusters>& kept;
    Sky* sky;       // Null without an open one.
    Rain* rain;     // Null in a game without weather.
    Picks* picks;   // Null while no clusters draw.
    Trace* trace;   // Of reflections, with what it keeps for this view. Both can be null in a view without any.
    typename Trace::View* traced;
    unsigned turn;  // Of the two histories, the one that this frame writes.

    const scene::Shaders &shaders, &lobed; // For the sun, shadows and skin, and for what the camera shades.
    Solids& solids;
    const Thin& thin;
    bool overlay;                          // The strips of the thin parts draw over the finished picture instead.
    scene::Draws opaque;                   // Without the thin parts.
    std::span<const render::Draw> triangles;
    transparency::Lists& late;             // Empty but for the skin of an adapter that sorts it out beforehand.
    detail::ReceiverDraws& receivers;
    visibility::Rounds& rounds;
    scene::Early early;
    scene::Capture capture;
    scene::Blending blending;
    scene::Draws blended;
    std::span<const std::uint8_t> seeing;
    FrameStats::Totals* counts;

    const detail::VolumeFrame& smoke;      // It has asked for its memory.
    volume::Pending& gas;
    fog::Pending& mist;
    const Bounce& bounce;
    Posing pose;                           // A Pose.
    typename Gpu::Target picture;          // The colour of the camera, for effects that draw on it.
    Has has;                               // Lights, bounce light, pages and the sun. The rest follows from this view.

    rhi::Piece<Gpu> table{};               // Of the shadow pages, on an API that keeps it with the lights.
    const std::span<const typename Gpu::Source>* hits = nullptr; // Of hardware rays, for the probes and for occlusion.
    bool apart = false;                    // The pass of the camera ends behind the sky, and another one goes on.
    bool later = false;                    // Something of this API needs the camera depth after what stands in front.
    const char* all = "Opaque";            // Names a pass with the blended surfaces too, where time is measured by passes.

    // before(step) and after(step) stand around every step. The first says whether there is work after all, and the second
    // whether the view goes on.
    Before before;
    After after;
    DrawSky drawSky; // drawSky(mirrored): what stands behind the surfaces of an open place.
    Strips strips;   // strips(on), see scene::thin().
    Pages pages;     // pages(): scene::shadowPages() with the view of the pages.
    Above above;     // See scene::air().
    Reads reads;     // reads(behind) and copied(), see scene::front(). In the end nothing is behind.
    Copied copied;
    Copy copy;       // copy(distance): scene::copy() with the images of the copy.

    Trees trees{};       // trees(): the ray structures of the camera and of traced shadows.
    Rays rays{};         // rays(): traced shadows, see scene::shadowRays().
    Posed posed{};       // posed(moved)
    Mirror mirror{};     // mirror(loans), see scene::reflections().
    Tested tested{};     // tested(): the solid surfaces have drawn, and the object test can end.
    Behind behind{};     // behind(keeps): the sky has drawn, and fog comes next. `keeps`: a later pass needs the depth.
    Covered covered{};   // covered(keeps): in the last place of what stands in front, and before it closes.
    Clouds clouds{};     // clouds(): over the solid scene.
    Snapshot snapshot{}; // snapshot() and masks(): what an upscaler takes before and after.
    Masks masks{};
    Adjust adjust{};     // adjust(numbers): the constants of light points and of occlusion.

    std::uint64_t solved = 0; // Returned: what scene::bounce() used behind its grid.
};

// Records a view up to its finished scene. False when it ends early, with every pass closed.
template<Api api, scene::RunsEffects View, class On>
[[nodiscard]] bool record(View& view, On& on) {
    using rhi::Look;
    const auto& now = on.now;
    const auto& packet = on.packet;
    const auto& numbers = now.frame;
    const auto& air = now.air.camera;
    const glm::uvec2 area{packet.temporal.width, packet.temporal.height};
    const bool copies = now.surfaces.copies.first, blurs = now.surfaces.scatter == ScatterMode::blur;
    const bool cloudy = now.opened && now.pictured && on.sky->marched();
    // Something reads the finished solid surfaces or covers them all.
    const bool split = copies || blurs || cloudy || on.smoke.any() || on.camera.view.upscale;
    const bool keeps = on.later || on.camera.keepsDepth(false); // The depth of the camera, until the end of the scene.
    const auto hits = [&] { return on.hits ? *on.hits : std::span<const typename View::Gpu::Source>(); }; // `before` fills them.
    auto* const counts = on.counts ? &on.counts->opaque : nullptr;
    auto has = on.has;
    has.sky = now.opened, has.clusters = on.picks, has.reflections = now.reflection.active, has.skin = blurs, has.clouds = cloudy;

    const auto act = [&](Step step) {
        switch (step) {
        case Step::sky: return scene::sky(view, *on.sky);
        case Step::lights: return scene::lights(view, on.parts.lightBuffer, packet, now.lights.first, numbers.reserved[0].w, on.table);
        case Step::smoke: return scene::smoke(view, on.parts.volumes, on.smoke, packet.volumes, on.gas);
        case Step::pose:
            return on.posed(scene::pose(view, on.kept.skins, on.pose.skins, on.pose.tail, on.kept.bends, on.pose.bends, on.pose.all));
        case Step::trees: return on.trees();
        case Step::bounce:
            on.solved = scene::bounce(view, on.parts.bounce, on.bounce, hits());
            return;
        case Step::pages: return on.pages();
        case Step::sun: return scene::sun(view, on.shaders, packet.shadows[0]);
        case Step::air:
            if (on.parts.air.ready())
                scene::air(view, on.shaders, on.parts.air, on.rain, now.air, on.rounds, now.opened ? on.sky->strike() : detail::FlashHead{},
                           packet.camera.eye, {numbers.temporal.z, numbers.eyeTime.w}, on.above);
            return;
        case Step::fog:
            if (air.fogged)
                scene::fog(view, on.parts.fog, view::fogOf(packet, on.effects, numbers, now.air), air.clear, on.mist);
            else if (on.parts.fog.ready())
                on.parts.fog.disable(view.slot(), on.mist);
            if (air.clear)
                scene::farAir(view, *on.sky, now.air.table);
            return;
        case Step::smokeLight: return scene::smokeLight(view, on.parts.volumes, on.smoke);
        case Step::clusters: return scene::clusters(view, *on.picks);
        case Step::visibility:
            return scene::visibleParts(view, on.work, on.rounds, on.kept.farthest, on.picks, on.kept.hiding,
                                       [&](bool before) { scene::firstDepth(view, on.solids, {on.opaque, on.late.skin}, before); });
        case Step::surfaces: {
            const auto made = scene::surfaces(view, on.lobed, on.solids, on.work, packet, on.opaque, on.triangles, on.receivers, on.rounds, on.capture,
                                              [&](auto&) {
                                                  if (now.pictured)
                                                      on.drawSky(true);
                                              });
            if (made != mixed::Producer::none)
                on.work.stored(view.inputs(), made);
            return;
        }
        case Step::reflections: return scene::reflections(view, *on.trace, *on.traced, now, packet, on.effects, on.turn, on.mirror);
        case Step::depth: return scene::cameraDepth(view, on.work, on.solids, {on.opaque, on.late.skin}, on.early, area);
        case Step::contacts: return scene::contactShadows(view, on.work, on.parts.contacts);
        case Step::rays: return scene::shadowRays(view, on.work, on.rays);
        case Step::points: {
            const auto& lights = now.lights;
            auto frame = detail::pointFrame(numbers.vp, glm::vec3(numbers.eyeTime), area.x, area.y, on.camera.view.reverse,
                                            lights.points.selected.probes ? packet.diffuseBegin() / 4 : 0, unsigned(lights.first / 4), lights.occlude,
                                            packet.shadeOffset);
            on.adjust(frame);
            return scene::lightPoints(view, on.work, on.parts.lightPoints, frame, lights.points);
        }
        case Step::ambient:
        case Step::nextAmbient: {
            auto& field = on.parts.occlusion;
            auto lens = field.pending().lens(numbers, on.camera.view.reverse, packet.lampMoved, now.lights.first, on.parts.lightBuffer.bytes());
            on.adjust(lens);
            return scene::ambientOcclusion(view, on.work, field, lens, hits());
        }
        case Step::opaque: {
            const auto kept = on.work.opaque(view.inputs(), view.binding(), split || on.apart);
            auto& to = scene::camera(view, split ? "Opaque" : on.all, kept, on.solids, on.opaque);
            material::solids(on.thin, on.overlay, air.fogged, air.work.misty,
                [&] {
                    scene::solid(view, to, on.solids, on.opaque, {on.late, copies, blurs}, counts);
                    on.tested();
                },
                [&](bool marked) {
                    auto list = view.draws();
                    list.counts = counts;
                    scene::thin(view, to, marked ? Look::thin : Look::whole, on.thin, list, on.strips);
                },
                [&] {
                    if (now.pictured)
                        on.drawSky(false);
                    on.behind(split || keeps);
                },
                [&] { on.parts.fog.background(view.scene(), on.camera.view.reverse); },
                [&] { on.rain->background(view.scene(), on.camera.view.reverse); });
            if (split) // Otherwise the blended surfaces go on in this pass.
                view.close();
            return;
        }
        case Step::skin: // Where something has read the depth of the camera, every one of these has written its own first.
            return scene::skin(view, on.shaders, on.late.skin, counts, on.parts.scatter, packet.scatter, numbers.vp, area, on.picture);
        case Step::snapshot: return on.snapshot();
        case Step::clouds: return on.clouds();
        case Step::front:
            scene::front(view,
                         {.camera = on.camera, .shaders = on.lobed, .sight = {on.lobed.scene, packet.instances, numbers.vp, area}, .eye = packet.camera,
                          .blended = on.blended, .smoke = on.smoke.any() ? &on.smoke : nullptr, .seeing = on.seeing, .copies = now.surfaces.copies,
                          .held = on.late, .place = on.camera.view.upscale ? rhi::Place::masks : rhi::Place::camera,
                          .keepsDepth = keeps, .how = on.blending, .counts = on.counts},
                         on.reads, on.copied, [&](transparency::Version, bool distance) { on.copy(distance); },
                         [&](std::size_t first, std::size_t last) { scene::gas(view, on.parts.volumes, on.parts.air.lit(), on.picture, first, last); },
                         [&] { on.parts.volumes.depthChanged(); });
            on.reads(scene::Behind{});
            on.covered(keeps);
            return view.close();
        case Step::masks: return on.masks();
        }
    };
    return record<api>(has, on.camera, [&](Step step) {
        if (on.before(step))
            act(step);
        if (on.after(step))
            return true;
        view.close();
        return false;
    });
}

} // namespace engine::gpu::passes::frame
