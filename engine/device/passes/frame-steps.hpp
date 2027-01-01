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
#include <type_traits>

// The body of a frame: what each step of frame-order.hpp does, from the sky to the finished scene. output.hpp and
// picture-steps.hpp go on from there.
namespace engine::gpu::passes::frame {

// For a hook that an API has no use for.
struct Nothing {
    template<class... Given> constexpr void operator()(Given&&...) const {}
};

// What the camera shows.
template<class Now, class Packet, class Solids, class Thin>
struct Content {
    const Now& now; // A view::Prepared.
    const Packet& packet;
    const mixed::Camera& camera;
    mixed::Recording& work;
    const scene::Shaders &shaders, &lobed; // For the sun, shadows and skin, and for what the camera shades.

    Solids& solids;
    scene::Draws opaque;                   // Without the thin parts.
    const Thin& thin;
    bool overlay;                          // The strips of the thin parts draw over the finished picture instead.
    scene::Draws blended;
    std::span<const std::uint8_t> seeing;  // Which shaders of a game read what is behind them.

    // How it draws, as somebody has measured it on this API.
    scene::Early early;
    scene::Capture capture;
    scene::Blending blending;

    // Lists that the steps fill. An adapter keeps them, so that a frame allocates nothing.
    transparency::Lists& late;             // Empty but for the skin of an adapter that sorts it out beforehand.
    detail::ReceiverDraws& receivers;
    visibility::Rounds& rounds;
    FrameStats::Totals* counts;
};

// What follows joints in this frame, and who lends its vertices. See scene::pose().
template<class Tail, class All>
struct Pose {
    bool skins, bends;
    Tail tail;
    All all;
};

// The effects, and the work that the view has planned for them before its first command.
template<class Gpu, class Clusters, class Settings, class Sky, class Rain, class Picks, class Trace, class Bounce, class Posing>
struct Effects {
    const Settings& settings;
    ViewEffects<Gpu>& parts;               // See effect-set.hpp.
    SceneEffects<Gpu, Clusters>& kept;
    Has has;                               // Lights, bounce light, pages and the sun. The rest follows from this view.

    Sky* sky;                              // Null without an open one.
    Rain* rain;                            // Null in a game without weather.
    Picks* picks;                          // Null while no clusters draw.
    Trace* trace;                          // Of reflections, with what it keeps for this view. Both can be null in a view without any.
    typename Trace::View* traced;
    unsigned turn;                         // Of the two histories, the one that this frame writes.

    const detail::VolumeFrame& smoke;      // It has asked for its memory.
    volume::Pending& gas;
    fog::Pending& mist;
    const Bounce& bounce;
    Posing pose;                           // A Pose.
    typename Gpu::Target picture;          // The colour of the camera, for effects that draw on it.
    rhi::Piece<Gpu> pageTable{};           // Of the shadow pages. Direct3D 12 alone keeps it with the lights.
};

// What every API does in its own way.
template<class Before, class After, class DrawSky, class Strips, class Pages, class Above, class Reads, class Copied, class Copy, class Mirror,
         class Clouds, class Snapshot, class Masks>
struct Hooks {
    // before(step) and after(step) stand around every step. The first says whether there is work after all, and the second
    // whether the view goes on.
    Before before;
    After after;
    DrawSky drawSky;   // drawSky(mirrored): what stands behind the surfaces of an open place.
    Strips strips;     // strips(on), see scene::thin().
    Pages pages;       // pages(): scene::shadowPages() with the view of the pages.
    Above above;       // See scene::air().
    Mirror mirror;     // mirror(loans), see scene::reflections().
    Clouds clouds;     // clouds(): over the solid scene.
    Reads reads;       // reads(behind) and copied(), see scene::front(). In the end nothing is behind.
    Copied copied;
    Copy copy;         // copy(distance): scene::copy() with the images of the copy.
    Snapshot snapshot; // snapshot() and masks(): what an upscaler takes before and after what stands in front.
    Masks masks;
};

// What only some APIs do. A new one starts without all of it, and gives what it turns out to need.
//
//                        Direct3D 12   browser   Vulkan
//   hits                      x                            The probes and occlusion can follow hardware rays.
//   trees, rays, posed        x                    x       So can shadows, whose trees hold the pose of this frame.
//   adjust                    x                            Two experiments, off by default, hide a word in the constants.
//   tested                                         x       The object test ends inside the pass of the camera.
//   behind, apart                                  x       A card that blends all targets of a pass alike changes the pass
//   covered, later                                 x       behind the sky, and draws emitters in one more at the end.
//   all                                   x                It measures time by passes, so the name says all that one holds.
template<class Hits = Nothing, class Trees = Nothing, class Rays = Nothing, class Posed = Nothing, class Adjust = Nothing, class Tested = Nothing,
         class Behind = Nothing, class Covered = Nothing>
struct Own {
    Hits hits{};       // hits(): the three buffers of hardware rays for this step, or nothing. `before` can make them.
    Trees trees{};     // trees(): the ray structures of the camera and of traced shadows.
    Rays rays{};       // rays(): traced shadows, see scene::shadowRays().
    Posed posed{};     // posed(moved): the vertices of this frame are there.
    Adjust adjust{};   // adjust(numbers): the constants of light points and of occlusion.
    Tested tested{};   // tested(): the solid surfaces have drawn.
    Behind behind{};   // behind(keeps): the sky has drawn, and fog comes next. `keeps`: a later pass needs the depth.
    Covered covered{}; // covered(keeps): in the last place of what stands in front, and before it closes.
    bool apart = false; // The pass of the camera ends behind the sky, and another one goes on.
    bool later = false; // covered() needs the camera depth.
    const char* all = "Opaque"; // The pass of the camera when the blended surfaces share it.
};

// All that an adapter gives for the body, in four parts. Nothing in it outlives the walk.
template<class Content, class Effects, class Hooks, class Own = frame::Own<>>
struct Body {
    Content content;
    Effects effects;
    Hooks hooks;
    Own own{};
    std::uint64_t solved = 0; // Returned: what scene::bounce() used behind its grid.
};

// Records a view up to its finished scene and closes its last pass. False when it ends early.
template<Api api, scene::RunsEffects View, class On>
[[nodiscard]] bool record(View& view, On& on) {
    using rhi::Look;
    auto& content = on.content;
    auto& effects = on.effects;
    auto& hooks = on.hooks;
    auto& own = on.own;
    const auto& now = content.now;
    const auto& packet = content.packet;
    const auto& numbers = now.frame;
    const auto& air = now.air.camera;
    const glm::uvec2 area{packet.temporal.width, packet.temporal.height};
    const bool copies = now.surfaces.copies.first, blurs = now.surfaces.scatter == ScatterMode::blur;
    const bool cloudy = now.opened && now.pictured && effects.sky->marched();
    // Something reads the finished solid surfaces or covers them all.
    const bool split = copies || blurs || cloudy || effects.smoke.any() || content.camera.view.upscale;
    const bool keeps = own.later || content.camera.keepsDepth(false); // The depth of the camera, until the end of the scene.
    const auto hits = [&]() -> std::span<const typename View::Gpu::Source> {
        if constexpr (std::is_void_v<decltype(own.hits())>)
            return {};
        else
            return own.hits();
    };
    auto* const counts = content.counts ? &content.counts->opaque : nullptr;
    auto has = effects.has;
    has.sky = now.opened, has.clusters = effects.picks, has.reflections = now.reflection.active, has.skin = blurs, has.clouds = cloudy;

    const auto act = [&](Step step) {
        switch (step) {
        case Step::sky: return scene::sky(view, *effects.sky);
        case Step::lights: return scene::lights(view, effects.parts.lightBuffer, packet, now.lights.first, numbers.reserved[0].w, effects.pageTable);
        case Step::smoke: return scene::smoke(view, effects.parts.volumes, effects.smoke, packet.volumes, effects.gas);
        case Step::pose:
            return own.posed(scene::pose(view, effects.kept.skins, effects.pose.skins, effects.pose.tail,
                                         effects.kept.bends, effects.pose.bends, effects.pose.all));
        case Step::trees: return own.trees();
        case Step::bounce:
            on.solved = scene::bounce(view, effects.parts.bounce, effects.bounce, hits());
            return;
        case Step::pages: return hooks.pages();
        case Step::sun: return scene::sun(view, content.shaders, packet.shadows[0]);
        case Step::air:
            if (effects.parts.air.ready())
                scene::air(view, content.shaders, effects.parts.air, effects.rain, now.air, content.rounds,
                           now.opened ? effects.sky->strike() : detail::FlashHead{}, packet.camera.eye, {numbers.temporal.z, numbers.eyeTime.w}, hooks.above);
            return;
        case Step::fog:
            if (air.fogged)
                scene::fog(view, effects.parts.fog, view::fogOf(packet, effects.settings, numbers, now.air), air.clear, effects.mist);
            else if (effects.parts.fog.ready())
                effects.parts.fog.disable(view.slot(), effects.mist);
            if (air.clear)
                scene::farAir(view, *effects.sky, now.air.table);
            return;
        case Step::smokeLight: return scene::smokeLight(view, effects.parts.volumes, effects.smoke);
        case Step::clusters: return scene::clusters(view, *effects.picks);
        case Step::visibility:
            return scene::visibleParts(view, content.work, content.rounds, effects.kept.farthest, effects.picks, effects.kept.hiding,
                                       [&](bool before) { scene::firstDepth(view, content.solids, {content.opaque, content.late.skin}, before); });
        case Step::surfaces: {
            const std::span<const render::Draw> triangles = packet.ranges.empty() ? content.lobed.scene.draws : packet.ranges;
            const auto made = scene::surfaces(view, content.lobed, content.solids, content.work, packet, content.opaque, triangles, content.receivers,
                                              content.rounds, content.capture, [&](auto&) {
                                                  if (now.pictured)
                                                      hooks.drawSky(true);
                                              });
            if (made != mixed::Producer::none)
                content.work.stored(view.inputs(), made);
            return;
        }
        case Step::reflections:
            return scene::reflections(view, *effects.trace, *effects.traced, now, packet, effects.settings, effects.turn, hooks.mirror);
        case Step::depth: return scene::cameraDepth(view, content.work, content.solids, {content.opaque, content.late.skin}, content.early, area);
        case Step::contacts: return scene::contactShadows(view, content.work, effects.parts.contacts);
        case Step::rays: return scene::shadowRays(view, content.work, own.rays);
        case Step::points: {
            const auto& lights = now.lights;
            auto frame = detail::pointFrame(numbers.vp, glm::vec3(numbers.eyeTime), area.x, area.y, content.camera.view.reverse,
                                            lights.points.selected.probes ? packet.diffuseBegin() / 4 : 0, unsigned(lights.first / 4), lights.occlude,
                                            packet.shadeOffset);
            own.adjust(frame);
            return scene::lightPoints(view, content.work, effects.parts.lightPoints, frame, lights.points);
        }
        case Step::ambient:
        case Step::nextAmbient: {
            auto& field = effects.parts.occlusion;
            auto lens = field.pending().lens(numbers, content.camera.view.reverse, packet.lampMoved, now.lights.first, effects.parts.lightBuffer.bytes());
            own.adjust(lens);
            return scene::ambientOcclusion(view, content.work, field, lens, hits());
        }
        case Step::opaque: {
            const auto kept = content.work.opaque(view.inputs(), view.binding(), split || own.apart);
            auto& to = scene::camera(view, split ? "Opaque" : own.all, kept, content.solids, content.opaque);
            material::solids(content.thin, content.overlay, air.fogged, air.work.misty,
                [&] {
                    scene::solid(view, to, content.solids, content.opaque, {content.late, copies, blurs}, counts);
                    own.tested();
                },
                [&](bool marked) {
                    auto list = view.draws();
                    list.counts = counts;
                    scene::thin(view, to, marked ? Look::thin : Look::whole, content.thin, list, hooks.strips);
                },
                [&] {
                    if (now.pictured)
                        hooks.drawSky(false);
                    own.behind(split || keeps);
                },
                [&] { effects.parts.fog.background(view.scene(), content.camera.view.reverse); },
                [&] { effects.rain->background(view.scene(), view.samples(), content.camera.view.reverse); });
            if (split) // Otherwise the blended surfaces go on in this pass.
                view.close();
            return;
        }
        case Step::skin: // Where something has read the depth of the camera, every one of these has written its own first.
            return scene::skin(view, content.shaders, content.late.skin, counts, effects.parts.scatter, packet.scatter, numbers.vp, area,
                               effects.picture);
        case Step::snapshot: return hooks.snapshot();
        case Step::clouds: return hooks.clouds();
        case Step::front:
            scene::front(view,
                         {.camera = content.camera, .shaders = content.lobed, .sight = {content.lobed.scene, packet.instances, numbers.vp, area},
                          .eye = packet.camera, .blended = content.blended, .smoke = effects.smoke.any() ? &effects.smoke : nullptr,
                          .seeing = content.seeing, .copies = now.surfaces.copies, .held = content.late,
                          .place = content.camera.view.upscale ? rhi::Place::masks : rhi::Place::camera, .keepsDepth = keeps, .how = content.blending, .counts = content.counts},
                         hooks.reads, hooks.copied, [&](transparency::Version, bool distance) { hooks.copy(distance); },
                         [&](std::size_t first, std::size_t last) {
                             scene::gas(view, effects.parts.volumes, effects.parts.air.lit(), effects.picture, first, last);
                         },
                         [&] { effects.parts.volumes.depthChanged(); });
            hooks.reads(scene::Behind{});
            own.covered(keeps);
            return view.close();
        case Step::masks: return hooks.masks();
        }
    };
    const bool whole = record<api>(has, content.camera, [&](Step step) {
        if (hooks.before(step))
            act(step);
        return hooks.after(step);
    });
    view.close();
    return whole;
}

} // namespace engine::gpu::passes::frame
