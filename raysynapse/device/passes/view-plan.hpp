// SPDX-License-Identifier: MIT
#pragma once
#include "lighting.hpp"
#include "mixed.hpp"
#include "occlusion.hpp"
#include "rays.hpp"
#include "reflection.hpp"
#include "sky.hpp"
#include "view-constants.hpp"
#include "volume.hpp"
#include "weather.hpp"

namespace raysynapse::gpu {
enum class ScatterMode;

// Decides what a view draws and where it stores its light, before the first command. The backends allocate and record the
// result. Nothing here allocates. The packet and the settings are template arguments because a pass does not include the
// pipeline. transport.hpp holds the functions that read them.
namespace passes::view {

// The surface programs that a backend has.
struct Programs {
    int lobes = -1; // Index of the program for stock materials with lobes. See detail::LobeRoute.
    std::span<const uint8_t> lobedHosts, seeing;
    bool scatter = false; // The blur pass for subsurface scattering.
};
struct Surfaces {
    detail::LobeRoute route; // The program of a surface, with and without its lobes.
    bool inspect;            // Finish::layers counts surfaces.
    mixed::Copies copies;    // Glass, and host shaders that read what is behind them, sample a copy of the solid scene.
    ScatterMode scatter;
};
// `fits` tells whether the target has memory for the scattering images. Called only if a surface needs them.
template<class Packet, class Effects, class Fits>
[[nodiscard]] Surfaces surfaces(const render::Scene& scene, std::span<const unsigned> opaque, const Packet& packet,
                                const Effects& effects, const Programs& has, Fits&& fits) {
    const auto route = effects.disableLobes ? detail::LobeRoute{} : detail::LobeRoute{has.lobes, has.lobedHosts};
    const bool lobes = route.stock >= 0, inspect = effects.finish.debug == decltype(effects.finish)::layers;
    return {route, inspect, mixed::copies(scene, opaque, packet.transparent, has.seeing, route, lobes, lobes, inspect),
            selectScatter(scene, opaque, packet.transparent, route, effects, lobes, has.scatter, fits)};
}

// Whether the backend can run these passes for this camera.
struct LightPrograms {
    bool points, contacts, occlusion;
};
// Layout of the light buffer of a view after the probes: the light points, which need the depth first, then one coverage
// word per pixel.
struct Lights {
    AmbientOcclusion occlude;
    lighting::Points points;
    occlusion::Choice occluder;     // The occlusion that the camera reads.
    detail::ContactLights touching; // The lights whose contact shadows fit. Ray-traced shadows can still replace them.
    std::uint64_t first, shade;

    // The part of the buffer that the view needs. None if it reads only the local lights.
    template<class Packet>
    [[nodiscard]] std::uint64_t bytes(const Packet& packet, bool contact, const lighting::Bounce& bounce) const {
        if (!points.bytes && !contact && !packet.diffuseOffset)
            return 0;
        const auto marks = contact ? detail::contactBytes(packet.temporal.width, packet.temporal.height, touching.lamps) : 0;
        return (std::max)(shade + marks, first + bounce.scratch());
    }
    // Writes the camera constants, including the depth direction, and returns what the pass draws.
    template<class Constants, class Packet, class Effects>
    [[nodiscard]] detail::ContactPlan contact(Constants& frame, const Packet& packet, const Effects& effects, bool reverse) const {
        return contactView(frame, effects, touching, packet.lightWords, packet.shadowWords, packet.temporal.width,
                           packet.temporal.height, reverse, unsigned(shade / 4));
    }
};
// `holds` tells whether the camera draws the depth that light points are placed on. Called only for a view with light
// points. `address` is how the API binds the coverage.
template<class Packet, class Effects, class Constants, class Holds>
[[nodiscard]] Lights lights(const Packet& packet, const Effects& effects, const Constants& frame, const lighting::Room& room,
                            const LightPrograms& has, Holds&& holds,
                            mixed::CoverageAddress address = mixed::CoverageAddress::packed) {
    const glm::uvec2 size{packet.temporal.width, packet.temporal.height};
    const bool probes = packet.diffuseField != 0;
    const auto occlude = detail::supportedOcclusion(effects.ambientOcclusion, probes);
    const auto points = lighting::points(effects, size, occlude, has.points, probes, has.occlusion, room, holds);
    const auto shade = mixed::coverageStart(room.first + points.bytes, address);
    const auto touching = has.contacts ? mixed::contactLights(contactShown(effects, frame, packet.shadowWords), {size.x, size.y},
                                                              room.remaining(shade))
                                       : detail::ContactLights{};
    return {occlude, points, occlusion::choose(points, occlude, has.occlusion, packet.mirror.index != UINT32_MAX),
            touching, room.first, shade};
}

// Input from the open sky for the air of a view, after the sky planned the frame. Zero without one.
struct Sky {
    bool opened = false;
    glm::vec2 carried{0}; // See CloudWork::carried.
    glm::vec3 lightning{0};
    bool cloudy = false;
};
struct Air {
    weather::Camera camera;
    detail::AirTable table; // Offsets of the parts of the air in the buffer that surfaces read.
};
// `ambient` is that of the exposed view. The packet has the light of the sky image. `froxels`: bytes that the fog of this
// view takes, or 0 without its programs.
template<class Packet, class Effects, class Constants>
[[nodiscard]] Air air(const Packet& packet, const Effects& effects, const Constants& frame, const Sky& sky, glm::vec3 ambient,
                      bool falls, std::uint64_t froxels) {
    const auto camera = weather::prepare(
        effects.openSky, effects.fog,
        {.weather = falls ? &packet.weather : nullptr, .opened = sky.opened, .froxels = froxels != 0,
         .lit = passes::fog::lit(effects), .carried = sky.carried, .ambient = ambient, .environment = packet.distant.mean,
         .lightning = sky.lightning, .gain = frame.reserved[1].x, .scale = effects.environmentScale,
         .skyScale = frame.reserved[0].w}, packet.distant.lobes);
    return {camera, camera.layout(camera.fogged ? froxels : 0, sky.cloudy)};
}
// Inputs of ambient occlusion for this view. `last`: the view that was drawn before.
template<class Packet>
[[nodiscard]] occlusion::Seen seen(const Packet& packet, const History& last) {
    return {{packet.temporal.width, packet.temporal.height},
            detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)),
            last.cutsOcclusion(packet.effectCut), packet.view.reset, packet.view.sampling == render::Sampling::temporal};
}
// Inputs of the fog for a view with air. Refers to the packet and the settings.
template<class Packet, class Effects, class Constants>
[[nodiscard]] fog::Wanted fogOf(const Packet& packet, const Effects& effects, const Constants& frame, const Air& air) {
    return {effects.fog, packet.camera, {packet.temporal.width, packet.temporal.height}, frame.reserved[1].x,
            History::cutsFog(packet.effectCut), air.camera.ambient, air.table.bits,
            air.camera.work.misty ? air.camera.work.medium.air : detail::WeatherAirFrame{}};
}
// Plans the smoke simulation for this view. `reserve` allocates its cells, so call this after all required allocations. If
// it refuses, the view draws without smoke, and a later one tries fewer cells.
template<class Packet, class Effects, class Constants, class Reserve>
void smoke(detail::VolumeFrame& out, const Packet& packet, const Effects& effects, const Constants& frame, const Air& air,
           unsigned samples, const char* refused, Reserve&& reserve) {
    out.jobs.clear();
    if (!packet.volumes || packet.volumes->empty())
        return;
    packet.volumes->frame(out, volumeScene(frame, packet.camera, {packet.temporal.width, packet.temporal.height}, samples,
                                           air.camera.ambient, weather::affectsSmoke(air.camera.fogged, air.table.bits),
                                           volume::shown(effects), packet.volumes->reduced()), packet.lamps);
    if (!reserve()) {
        out.jobs.clear();
        packet.volumes->shrink(refused);
    }
}

// What a backend knows about a view before it is prepared. An effect without its program is left out.
struct Given {
    const render::Scene& scene;
    const detail::ViewState& state; // The constants came from it.
    Programs surfaces;
    LightPrograms lights;
    lighting::Room room; // Of the light buffer.
    lighting::Bounce bounce;
    mixed::CoverageAddress address = mixed::CoverageAddress::packed;
    sky::Sources behind; // `opened`: the view has an open sky.
    bool falls = false; // See air(), like the one below.
    std::uint64_t froxels = 0;
    // Reflection history of the last frame. Only Vulkan sets it, because its cameras switch their history themselves.
    reflection::Source last;
};

// A view before its first command, independent of the API. The frame body reads it. Smoke, which allocates last, and the
// surface lists are not included. `Frame` is detail::Constants, which a pass does not include.
template<class Frame>
struct Prepared {
    Frame frame; // Constants of all camera shaders. A backend copies them to its buffer.
    Surfaces surfaces;
    bool opened = false, pictured = false; // `opened`: the open sky draws. `pictured`: any sky is drawn behind the surfaces.
    Air air{};
    bool linear = false; // Display effects read the resolved image before it is shown.
    Lights lights{};
    RayShadowState rays{};
    bool contact = false; // Contact shadows draw where rays do not.
    detail::ContactPlan contacts{};
    bool cut = false; // Reflections discard their history.
    reflection::Trace reflection{};

    // For a view with reflections: the constants of the mirrored camera and of the surfaces in front, which must not read
    // the reflections that they are drawn for.
    [[nodiscard]] Frame mirrored(const detail::Mirror& mirror, const reflection::History& past) const {
        return mirrorConstants(frame, mirror, past.source, cut);
    }
    [[nodiscard]] Frame front() const {
        auto plain = frame;
        plain.occlusion.y = -1;
        return plain;
    }
};

// Prepares a view. Each decision is made once and in the same order on every API. `frame` comes from detail::viewConstants,
// and `light` holds the display exposure. The other arguments are callbacks of the backend, called in this order. None of
// them records.
//   fits()              whether the target has memory for the scattering images. Only if a surface needs them
//   open(inputs)        plans the open sky and returns its pass. Only for a view that has one
//   display(view)       prepares the display effects, which write their gain, and returns whether there are any
//   holds(route, frame) whether the camera draws the depth of the light points. Only for a view that has them
//   trace(view)         prepares ray-traced shadows, which write their constants, and returns their state
//   reserve(view, bytes) allocates space in the light buffer. Always called, with 0 if the view needs none
//   occlude(view)       prepares ambient occlusion and returns its constant
//   past()              the previous reflections, or null without their programs
template<class Frame, class Packet, class Effects, class Fits, class Open, class Display, class Holds, class Trace, class Reserve,
         class Occlude, class Past>
[[nodiscard]] Prepared<Frame> prepare(const Frame& frame, const Packet& packet, const Lighting& light, const Effects& effects,
                                      const Given& has, Fits fits, Open open, Display display, Holds holds, Trace trace,
                                      Reserve reserve, Occlude occlude, Past past) {
    Prepared<Frame> view{.frame = frame, .surfaces = surfaces(has.scene, packet.opaque, packet, effects, has.surfaces, fits),
                         .opened = has.behind.opened};
    const glm::uvec2 size{packet.temporal.width, packet.temporal.height};
    Sky sky;
    if (view.opened) {
        const auto& pass = open(sky::inputs(view.frame, light, effects, packet.camera, size, packet.effectCut, has.state.samples));
        view.frame.reserved[0].w = sky::atlasScale(effects, pass.scale());
        sky = {true, pass.carried(), pass.lightning(), pass.cloudy()};
    }
    view.pictured = sky::pictured(has.behind, packet.camera, effects);
    view.air = air(packet, effects, view.frame, sky, light.ambient, has.falls, has.froxels);
    view.linear = display(view); // Before anything copies the constants.
    view.lights = lights(packet, effects, view.frame, has.room, has.lights, [&] { return holds(view.surfaces.route, view.frame); },
                         has.address);
    view.rays = trace(view);
    view.contact = rays::contact(view.lights.touching.any(), view.rays);
    reserve(view, view.lights.bytes(packet, view.contact, has.bounce));
    if (view.contact)
        view.contacts = view.lights.contact(view.frame, packet, effects, has.state.reversed);
    view.frame.occlusion = occlude(view); // Reflections add their mode to it.
    view.cut = reflection::cut(packet.effectCut, has.state.fsr, packet.view.reset, has.last);
    if (const reflection::History* before = past()) {
        view.reflection = reflection::prepare(*before, reflection::strength(effects), packet.camera, view.frame.reserved[1].x,
                                              has.state.output, view.cut, packet.mirror);
        if (view.reflection.active)
            enableReflections(view.frame, effects.screenReflections, packet.mirror.moving);
    }
    return view;
}

} // namespace passes::view
} // namespace raysynapse::gpu
