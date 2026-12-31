// SPDX-License-Identifier: MIT
#pragma once
#include "lighting.hpp"
#include "mixed.hpp"
#include "occlusion.hpp"
#include "view-constants.hpp"
#include "volume.hpp"
#include "weather.hpp"

namespace engine::gpu {
enum class ScatterMode;

// What a view draws and where it keeps its light, decided before the first command. The adapters make room for the
// result and record it. Nothing here allocates. The packet and the settings are template arguments because a pass does
// not include the pipeline. transport.hpp holds the functions that read them.
namespace passes::view {

// The programs that an adapter has for surfaces.
struct Programs {
    int lobes = -1; // That of lobed stock materials. See detail::LobeRoute.
    std::span<const uint8_t> lobedHosts, seeing;
    bool scatter = false; // The pass that blurs the light below skin.
};
struct Surfaces {
    detail::LobeRoute route; // Which program draws a surface, with and without its lobes.
    bool inspect;            // Finish::layers counts surfaces.
    mixed::Copies copies;    // Glass shows a copy of the solid scene, and so do host shaders that look behind them.
    ScatterMode scatter;
};
// `fits` tells whether the target has memory for that blur. It is asked only when a surface needs it.
template<class Packet, class Effects, class Fits>
[[nodiscard]] Surfaces surfaces(const render::Scene& scene, std::span<const unsigned> opaque, const Packet& packet,
                                const Effects& effects, const Programs& has, Fits&& fits) {
    const auto route = effects.disableLobes ? detail::LobeRoute{} : detail::LobeRoute{has.lobes, has.lobedHosts};
    const bool lobes = route.stock >= 0, inspect = effects.finish.debug == decltype(effects.finish)::layers;
    return {route, inspect, mixed::copies(scene, opaque, packet.transparent, has.seeing, route, lobes, lobes, inspect),
            selectScatter(scene, opaque, packet.transparent, route, effects, lobes, has.scatter, fits)};
}

// Whether the adapter can run these passes for this camera.
struct LightPrograms {
    bool points, contacts, occlusion;
};
// Where a view keeps its light in the buffer of local lights, behind the probes: the points of smooth light, which need
// the depth first, then the shade of every pixel.
struct Lights {
    AmbientOcclusion occlude;
    lighting::Points points;
    occlusion::Choice occluder;     // What the camera reads as occlusion.
    detail::ContactLights touching; // The lights whose contact shadows fit. Traced shadows may still replace them.
    std::uint64_t first, shade;

    // What the view needs of the buffer. None when it reads only the local lights.
    template<class Packet>
    [[nodiscard]] std::uint64_t bytes(const Packet& packet, bool contact, const lighting::Bounce& bounce) const {
        if (!points.bytes && !contact && !packet.diffuseOffset)
            return 0;
        const auto marks = contact ? detail::contactBytes(packet.temporal.width, packet.temporal.height, touching.lamps) : 0;
        return (std::max)(shade + marks, first + bounce.scratch());
    }
    // Fills the constants of the camera, which hold the depth direction that draws, and returns what the pass draws.
    template<class Constants, class Packet, class Effects>
    [[nodiscard]] detail::ContactPlan contact(Constants& frame, const Packet& packet, const Effects& effects, bool reverse) const {
        return contactView(frame, effects, touching, packet.lightWords, packet.shadowWords, packet.temporal.width,
                           packet.temporal.height, reverse, unsigned(shade / 4));
    }
};
// `holds` tells whether the camera draws the depth that points stand on. It is asked only for a view that wants them.
// `address` is how the graphics API binds the shade.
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

// What the open sky gives to the air of a view once it has planned the frame. A closed one gives nothing.
struct Sky {
    bool opened = false;
    glm::vec2 carried{0}; // See CloudWork::carried.
    glm::vec3 lightning{0};
    bool cloudy = false;
};
struct Air {
    weather::Camera camera;
    detail::AirTable table; // Where the parts of the air lie in the buffer that surfaces read.
};
// `ambient` is that of the exposed view. `environment` is the mean of the picture that lights it, or black. `froxels` is
// what fog takes for this view in bytes, or 0 without its programs.
template<class Packet, class Effects, class Constants>
[[nodiscard]] Air air(const Packet& packet, const Effects& effects, const Constants& frame, const Sky& sky, glm::vec3 ambient,
                      glm::vec3 environment, const std::array<glm::vec3, 4>& around, bool falls, std::uint64_t froxels) {
    const auto camera = weather::prepare(
        effects.openSky, effects.fog,
        {.weather = falls ? &packet.weather : nullptr, .opened = sky.opened, .froxels = froxels != 0,
         .lit = passes::fog::lit(effects), .carried = sky.carried, .ambient = ambient, .environment = environment,
         .lightning = sky.lightning, .gain = frame.reserved[1].x, .scale = effects.environmentScale,
         .skyScale = frame.reserved[0].w}, around);
    return {camera, camera.layout(camera.fogged ? froxels : 0, sky.cloudy)};
}
// How the occlusion of a view sees it. `last` is what the view drew before.
template<class Packet>
[[nodiscard]] occlusion::Seen seen(const Packet& packet, const History& last) {
    return {{packet.temporal.width, packet.temporal.height},
            detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)),
            last.cutsOcclusion(packet.effectCut), packet.view.reset, packet.view.sampling == render::Sampling::temporal};
}
// What the fog of a view with air shows. It refers to the packet and the settings.
template<class Packet, class Effects, class Constants>
[[nodiscard]] fog::Wanted fogOf(const Packet& packet, const Effects& effects, const Constants& frame, const Air& air) {
    return {effects.fog, packet.camera, {packet.temporal.width, packet.temporal.height}, frame.reserved[1].x,
            History::cutsFog(packet.effectCut), air.camera.ambient, air.table.bits,
            air.camera.work.misty ? air.camera.work.medium.air : detail::WeatherAirFrame{}};
}
// Moves the smoke on to this view. `reserve` makes room for its cells, so call this after what cannot do without memory.
// When it refuses, the view draws without smoke and a later one tries fewer cells.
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

} // namespace passes::view
} // namespace engine::gpu
