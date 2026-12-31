// SPDX-License-Identifier: MIT
#pragma once
#include "../sky-work.hpp"
#include "../weather.hpp"

namespace engine::gpu::passes::sky {

// Where the light that an open sky gives to surfaces has the one from everywhere: in the unit of the scene, plain and for fog.
namespace shares {
inline constexpr unsigned everywhere = 64, fog = 80;
}

// What the open sky takes from a finished view. `frame` holds the depth direction that draws, since the clouds
// compare themselves with that depth. `size` is the drawn part of the picture in pixels.
// The settings are template arguments because a pass does not include the pipeline.
template<class Constants, class Lighting, class Effects>
[[nodiscard]] detail::SkyWork::Inputs inputs(const Constants& frame, const Lighting& light, const Effects& effects,
                                             const render::Perspective& camera, glm::uvec2 size, bool cut, unsigned samples) {
    return {.size = size, .jitter = glm::vec2(frame.jitter) * glm::vec2(size), .gain = frame.reserved[1].x,
            .dim = effects.environmentScale, .ambient = light.ambient, .fog = effects.fog.ambientScale, .cut = cut,
            .depth = detail::cloudDepth(frame.vp, camera.eye, camera.forward),
            .held = detail::rainInAir(effects.openSky, effects.weather), .many = samples == 4};
}

// The atlas holds light times a scale of its own, see SkyWork::stored. Surfaces read it with this one.
template<class Effects>
[[nodiscard]] float atlasScale(const Effects& effects, float stored) { return effects.environmentScale / stored; }

struct Sources {
    bool opened = false, panorama = false; // Effects::openSky draws, Quality::environment is ready.
    bool atmosphere = false, fsr = false;  // Only FSR needs the plain atmosphere drawn, for its motion.
};
// Whether a view draws a sky behind its surfaces. A picture at infinity has no parallel projection.
template<class Effects>
[[nodiscard]] bool pictured(const Sources& from, const render::Perspective& camera, const Effects& effects) {
    using Measurement = decltype(effects.measurement);
    return (from.opened || ((from.panorama || (from.fsr && from.atmosphere)) && !camera.orthographic())) &&
           effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
}

// Rebuilding the shared cloud data invalidates every view. A monitor
// recovering first must leave the window's cut pending until it also plans.
template <std::size_t Views>
struct Recovery {
    bool rebuild = false;
    std::array<bool, Views> cuts{};
    void abandon() noexcept {
        rebuild = true;
        cuts.fill(true);
    }
    bool arrives(unsigned slot) const { return slot < Views && cuts[slot]; }
    void prepare(unsigned slot, detail::SkyWork& work, detail::SkyWork::Inputs& in, unsigned& newest, bool& blank) {
        auto& pending = cuts.at(slot);
        if (rebuild) {
            work.clouds = detail::CloudWork(Views);
            work.track = detail::SkyTrack(Views);
            work.stored = 1;
            work.burned = false;
            newest = 0;
            blank = true;
            rebuild = false;
        }
        in.cut |= pending;
        pending = false;
    }
};

// Each scattering turn consumes the previous output. The cube reduction
// similarly reads one level and writes the next. The native recorder decides
// when the final scattering index can become the next frame's input.
enum class Air { through, scatter, galaxy, view };
struct AirStep {
    Air pass;
    glm::uvec3 groups;
    unsigned source = 0, target = 0;
};

enum class Light { table, whole, smaller, tile, lobes, blend, shine };
struct LightStep {
    Light pass;
    glm::uvec3 groups;
    unsigned input = 0, output = 0;
    unsigned snapshot = detail::skyTiles;
    bool first = true, last = true; // One transition around a run of disjoint writes.
};

// SkyWork owns the persistent cadence and per-view history. This translation
// is bounded and borrows no memory from the previous view or command slot.
class Schedule {
  public:
    // Demand includes clouds fading out of the picture. Query the adapter
    // only on demand and before taking a step that advances view history.
    template<class Ready>
    void plan(detail::SkyWork& work, unsigned slot, const render::OpenSky& sky,
              const render::Perspective& camera, detail::SkyWork::Inputs inputs, unsigned current,
              bool blank, Ready ready) {
        inputs.ready = work.clouds.wants(sky) && ready();
        work.plan(slot, sky, camera, inputs);
        prepare(work, current, blank);
    }

    void prepare(const detail::SkyWork& work, unsigned current, bool blank) {
        airCount = lightCount = 0;
        const auto& now = work.now;
        const auto& light = now.shine;
        const auto& clouds = work.clouds;
        if (current > 1 || now.turns > 3 || !work.tile || work.tile > 65535 * 2 ||
            light.first > detail::skyTiles || light.count > detail::skyTiles - light.first ||
            light.next >= 3 || light.older >= 3 || light.newer >= 3)
            throw std::invalid_argument("Invalid sky scattering or atlas interval");
        const auto strips = now.galaxy.y / detail::skyGalaxyStrip;
        if (now.strips && (!now.galaxy.x || now.strip > strips || now.strips > strips - now.strip ||
                           now.galaxy.x > 65535 * 8 || now.strips > 65535 * 8 / detail::skyGalaxyStrip))
            throw std::invalid_argument("Invalid sky galaxy strips");
        if (clouds.items.size() < detail::CLOUD_WHOLE + 3 || clouds.flashes > 1)
            throw std::invalid_argument("Incomplete cloud resources");
        for (const auto at : clouds.whole)
            if (at < detail::CLOUD_WHOLE || at >= detail::CLOUD_WHOLE + 3 ||
                (clouds.on && !clouds.items[at].wanted()))
                throw std::invalid_argument("Invalid sky history");
        if (const auto why = detail::skyListFault(clouds.list, detail::clouds::programs,
                                                  clouds.items, detail::CLOUD_GIVEN); !why.empty())
            throw std::invalid_argument("Invalid cloud passes: " + why);

        if (now.air)
            air[airCount++] = {Air::through, cells(detail::skyThroughSize)};
        for (unsigned i = 0; i < now.turns; ++i) {
            air[airCount++] = {Air::scatter, detail::skyAgainGroups, current, 1 - current};
            current = 1 - current;
        }
        if (now.strips)
            air[airCount++] = {Air::galaxy, cells({now.galaxy.x, now.strips * detail::skyGalaxyStrip})};
        air[airCount++] = {Air::view, cells(detail::skyViewSize), current};

        const auto tile = cells(glm::uvec2(work.tile));
        if (blank)
            for (unsigned i = 0; i < 3; ++i)
                lights[lightCount++] = {Light::table, tile, 0, i, detail::skyTiles, i == 0, i == 2};
        if (light.whole) {
            lights[lightCount++] = {Light::whole, cells(glm::uvec2(detail::skyCube), 6)};
            for (unsigned level = 1; level < detail::skyCubeLevels; ++level)
                lights[lightCount++] = {Light::smaller, cells(glm::uvec2(detail::skyCube >> level), 6),
                                        level - 1, level};
        }
        for (unsigned i = 0; i < light.count; ++i)
            lights[lightCount++] = {Light::tile, tile, 0, light.next, light.first + i,
                                    i == 0, i + 1 == light.count};
        if (light.whole)
            lights[lightCount++] = {Light::lobes, {1, 1, 1}};
        if (light.blend)
            lights[lightCount++] = {Light::blend, cells({4 * work.tile, 3 * work.tile})};
        lights[lightCount++] = {Light::shine, {1, 1, 1}};
    }

    [[nodiscard]] std::span<const AirStep> atmosphere() const { return std::span(air).first(airCount); }
    [[nodiscard]] std::span<const LightStep> lighting() const { return std::span(lights).first(lightCount); }
    [[nodiscard]] unsigned newest() const {
        if (!airCount)
            throw std::logic_error("Sky frame has not been prepared");
        return atmosphere().back().source;
    }

  private:
    static glm::uvec3 cells(glm::uvec2 size, unsigned depth = 1) {
        return {(size.x + 7) / 8, (size.y + 7) / 8, depth};
    }

    std::array<AirStep, 6> air{};
    std::array<LightStep, 3 + detail::skyCubeLevels + detail::skyTiles + 3> lights{};
    unsigned airCount = 0, lightCount = 0;
};

} // namespace engine::gpu::passes::sky
