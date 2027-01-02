#pragma once
#include "host/hud.hpp"
#include "host/upscaling.hpp"
#include "looks.hpp"

#include <engine/device/pipeline.hpp>

#include <algorithm>

namespace raster {
// Set true to reserve both profiles at startup and switch with Enter.
inline constexpr bool switchQuality = false;
inline constexpr engine::gpu::RasterProfile performance{1, 512}, fine{4, 2048};
// Bounce light, and less sky light in covered places, at Medium and High. Takes about 85 MB of graphics memory at Medium.
// To save that and part of the download, set false here and remove engine_stage_diffuse_grid from
// CMakeLists.txt. switchQuality turns it off too. Read rendering.bounceLight after a scene draw. See
// docs/indirect-light.md.
inline constexpr bool bounceLight = true;
inline bool bounces() { return bounceLight && !switchQuality && host::preset != host::Preset::low; }

// Renderer settings of each host::Preset: low, medium, high. Tune them for the game. host::preset is the active
// one. The host also limits the pixel count. See host/web/support.js and host/resolution.hpp.
struct Level {
    unsigned shadowMap; // Pixels along a side. Levels with cascades read their pages instead.
    float bloom;        // Strength of bloom from 0 to 1, as Finish::bloom of the pyramid filter. Zero skips the pass.
    // Metered exposure with temporal adaptation. Off uses Lighting::exposure. Compensation for new content: run
    // once at 0, then use pipeline->exposure()->metered - log2(1 / (1.2 * Lighting::exposure)). See
    // docs/exposure.md.
    bool autoExposure;
    // Sun shadows in cascades fitted to the camera, out to `sunDistance` metres. Zero cascades
    // keeps one sun map around the player. Each cascade holds a page of pageSize² × 4 bytes, and
    // a level without cascades keeps the pages at 128 to give the memory back.
    // High tries the larger tile pool first. See docs/sun-shadows.md.
    unsigned cascades = 0, pageSize = 512;
    float sunDistance = 0;
    // Volumetric fog in froxels of fogTile² pixels and 64 depth slices, lit by the sun through
    // its shadows. Zero builds no fog. fogExtinction is the share of light lost per metre: .01
    // keeps 37% of the light from 100 m away. See docs/fog.md in the RaySynapse repository.
    // Off by default: beam edges still widen while the camera pans (docs/fog.md#limits). To try
    // it, set fogTile to 16 for Medium or 8 for High.
    unsigned fogTile = 0;
    float fogExtinction = 0;
    // Reflections on glossy surfaces. They draw when a material in the scene is under the roughness cutoff of
    // .5 and cost nothing otherwise. False turns them off. The Paving material of the yard has roughness .92:
    // lower it to .3 for a wet floor. Read rendering.reflectionTechnique after a scene draw. See
    // docs/reflections.md for limits.
    bool reflections = false;
    // Ambient occlusion of sky and bounce light. Off by default to limit the frame time on small machines. To
    // enable it, end a level with {.enabled = true} (Medium) or {.enabled = true, .quality =
    // engine::gpu::OcclusionQuality::high} (High). Off skips the pass and its buffers. Add
    // engine_stage_ambient_occlusion(game) and OCCLUSION to each engine_stage_material in CMakeLists.txt. See
    // docs/ambient-occlusion.md.
    engine::gpu::AmbientOcclusion occlusion{};
    // Temporal resolution. native renders every pixel and keeps thin lines stable. percent67 and percent50
    // render a smaller scene and reconstruct the full image. off is the plain resolve. The history per view
    // takes 16 bytes a pixel for output, and 80 for automatic where that fits. Only the history of the active
    // level is in memory. See docs/lighting-motion.md.
    engine::gpu::TemporalScale detail = engine::gpu::TemporalScale::off;
    engine::gpu::TemporalHistory history = engine::gpu::TemporalHistory::automatic;
    // Screen-space contact shadows of the sun, for detail below the resolution of the shadow map. Read
    // rendering.contactShadows after a scene draw. See docs/contact-shadows.md.
    bool contactShadows = false;
    // Static objects cast sun shadows up to this distance from the camera, in metres. Two coarse maps beyond the
    // cascades hold them and take two more pages. Zero ends them at `sunDistance`. See docs/sun-shadows.md.
    float sunReach = 0;
    // Ray-traced shadows from the exact geometry. Adapters without ray tracing, and every browser, draw the
    // shadow maps and contact shadows above. Read rendering.rayShadows. See docs/ray-traced-shadows.md.
    bool rayShadows = false;
};
using Scale = engine::gpu::TemporalScale;
using History = engine::gpu::TemporalHistory;
// Low, medium and high. Write Scale::off in a row to draw it with the plain resolve. Write false
// after .01f in the last row to turn its reflections off. The last values are contact shadows, the
// metres that sun shadows reach, and shadows from rays.
inline constexpr Level levels[]{
    {512, 0, false, 0, 128},
    {1024, .06f, true, 3, 1024, 40, 0, .01f, false, {}, Scale::native, History::output, true, 320},
    {2048, .06f, true, 4, 1024, 80, 0, .01f, true, {}, Scale::native, History::automatic, true, 320, true}};
inline const Level& level() {
    return levels[unsigned(host::preset)];
}
inline bool cascades() { return level().cascades > 0; }
inline unsigned sunPoolMiB() {
    return host::preset == host::Preset::high && cascades() ? engine::render::shadows::SUN_POOL_MIB : 0;
}

// Resolution of the single sun map for levels without cascades.
inline unsigned sunMap() {
    unsigned side = 0;
    for (const auto& entry : levels)
        side = std::max(side, entry.cascades ? 0u : entry.shadowMap);
    return side ? side : levels[0].shadowMap;
}

// For a game that uses only the chosen level, including the recipe examples.
inline engine::gpu::Quality quality(const engine::materials::Environment& sky) {
    engine::gpu::Quality q{.shadowResolution = level().shadowMap, .photometric = true, .environment = &sky};
    q.outputPass = true; // Keep key 5 even without automatic exposure.
#ifdef GAME_UPSCALING
    q.upscale = engine::gpu::Upscale{}; // Prepared, off; the player's menu chooses the mode.
#endif
    q.focusBlur = true;  // No cost until a camera sets lens.stop. See docs/game-optics.md.
    q.temporalScale = level().detail;
    q.temporalHistory = level().history;
    q.bloomPyramid = level().bloom > 0;
    q.sunCascades = level().cascades;
    q.sunDistance = level().sunDistance;
    q.sunReach = level().sunReach;
    q.sunPoolMiB = sunPoolMiB();
    q.pageSize = level().pageSize;
    q.ambientOcclusion = level().occlusion.enabled;
    q.contactShadows = level().contactShadows;
    q.rayShadows = level().rayShadows;
    q.fogTile = level().fogTile;
#ifdef GAME_NO_VIRTUAL_GEOMETRY
    q.virtualGeometry = 0; // Disabled in CMakeLists.txt. By default the renderer draws detailed models from clusters.
#endif
    return q;
}
// Also draws glass, cloth, brushed metal, car paint, skin, eyes and hair when a material in the scene is
// one of them. switchQuality draws them as plain surfaces. A pipeline with lobes keeps a scene copy of
// about 10.7 bytes a pixel per view. See docs/surfaces.md#glass-cloth-and-brushed-metal.
inline bool wantsLobes(const engine::render::Scene& scene) {
    return !switchQuality &&
           std::ranges::any_of(scene.materials, [](const auto& m) { return m.lobes.active(); });
}
// True when a material in the scene has subsurface scattering, such as skin. Medium and High blur the scattered
// light in screen space; Low softens the shadow edge instead. See docs/skin.md.
inline bool wantsScatter(const engine::render::Scene& scene) {
    return wantsLobes(scene) &&
           std::ranges::any_of(scene.materials, [](const auto& m) { return m.lobes.scatter > 0; });
}
// Hosts with a fixed tier can enable scene lobes without reserving alternate profiles.
inline engine::gpu::Quality quality(const engine::materials::Environment& sky, const engine::render::Scene& scene) {
    auto q = quality(sky);
    q.lobes = wantsLobes(scene);
    q.scatterBlur = wantsScatter(scene) && host::preset != host::Preset::low;
    return q;
}
// True when a model saved while the game runs brings the first lobed or scattering material. The renderer is
// then recreated, as for a saved shader, so that the lobes draw. Removing them later keeps the scene copy until
// the next restart. For a pipeline made with prepared(), which holds every level.
inline bool needsLobes(const engine::gpu::Pipeline& pipeline, const engine::render::Scene& scene) {
    return (!pipeline.hasLobes() && wantsLobes(scene)) || (!pipeline.hasScatterBlur() && wantsScatter(scene));
}

// True when a level asks for reflections and the scene has a surface glossy enough to show them.
// A roughness map can hold glossy texels under any factor, so a mapped material counts.
// switchQuality prepares four samples beside one, which reflections cannot share.
inline bool wantsReflections(const engine::render::Scene& scene) {
    const float cutoff = engine::gpu::ScreenReflections{}.maxRoughness;
    return !switchQuality && std::ranges::any_of(levels, &Level::reflections) &&
           std::ranges::any_of(scene.materials, [&](const auto& m) {
               const bool coated = m.coat > 0 && m.lobes.coatRoughness >= 0 && m.lobes.coatRoughness < cutoff;
               return !m.unlit && (m.orm >= 0 || m.roughness < cutoff || coated);
           });
}
// Like needsLobes, for a material that a save made glossy.
inline bool needsReflections(const engine::gpu::Pipeline& pipeline, const engine::render::Scene& scene) {
    return !pipeline.hasScreenReflections() && wantsReflections(scene);
}

// Prepare the programs of every level once. select() then keeps only the chosen level's images,
// history and shadow pages in memory.
inline engine::gpu::Quality prepared(const engine::materials::Environment& sky, bool lobes = false, bool reflections = false,
                                     bool scatter = false) {
    auto q = quality(sky);
    q.lobes = lobes;
    q.scatterBlur = scatter;
    q.screenReflections = reflections;
    q.shaders = looks::shaders;
    q.diffuseGrid = bounceLight && !switchQuality;
#ifdef ENGINE_STUDIO_BENCHMARK
    q.benchmark = true;
#endif
    for (const auto& entry : levels) {
        q.shadowPages = std::max(q.shadowPages, entry.cascades + (entry.sunReach > 0 ? engine::render::shadows::WIDE_MAPS : 0u));
        q.pageSize = std::max(q.pageSize, entry.pageSize);
        q.bloomPyramid |= entry.bloom > 0;
        q.ambientOcclusion |= entry.occlusion.enabled;
        q.contactShadows |= entry.contactShadows;
        q.rayShadows |= entry.rayShadows;
        if (q.temporalScale == engine::gpu::TemporalScale::off)
            q.temporalScale = entry.detail;
        if (entry.fogTile)
            q.fogTile = q.fogTile ? std::min(q.fogTile, entry.fogTile) : entry.fogTile;
    }
    q.shadowResolution = sunMap();
    if (switchQuality) // Lobes, occlusion and fog refuse a second profile by name.
        q.alternateRaster = fine;
    return q;
}

inline engine::gpu::Quality prepared(const engine::materials::Environment& sky, const engine::render::Scene& scene) {
    return prepared(sky, wantsLobes(scene), wantsReflections(scene), wantsScatter(scene));
}

inline void select(engine::gpu::Pipeline& pipeline) {
    pipeline.selectViews({level().detail, level().history, level().reflections && pipeline.hasScreenReflections()});
    pipeline.selectRaster(pipeline.rasterProfile(), level().cascades, level().sunDistance, level().pageSize,
                          level().sunReach, sunPoolMiB());
}

inline engine::gpu::Effects effects() {
    engine::gpu::Effects fx;
    if (level().fogTile)
        fx.fog.extinction = level().fogExtinction;
    fx.reflections = level().reflections ? 1.f : 0.f;
    fx.ambientOcclusion = level().occlusion;
    fx.contactShadows.enabled = level().contactShadows;
    fx.rayShadows.enabled = level().rayShadows;
    fx.scatterBlur = host::preset != host::Preset::low; // Low softens the shadow edge on skin instead.
    return fx;
}
// Bloom of every frame. The pyramid filter is stable for small moving highlights. Key 4 (the motion filter)
// compares the older Finish::coverageBloom on the local filter, with guarded history. The pyramid spreads part
// of every light over the whole frame: at 0.06 near-black pixels rise by under 2 codes
// (docs/finish.md#bloom-pyramid). The local filter needs 2.5 times the strength for a similar glow.
inline constexpr float localBloom = 2.5f;
inline void bloom(engine::gpu::Effects& effects, bool motionFilter) {
    effects.finish.coverageBloom = effects.guardHistory = motionFilter;
    effects.finish.bloom = motionFilter ? std::min(1.f, level().bloom * localBloom) : level().bloom;
    if (level().bloom > 0 && !motionFilter)
        effects.finish.bloomFilter = engine::gpu::BloomFilter::pyramid;
}
inline engine::gpu::Lighting lighting(const host::World& world) {
    engine::gpu::Lighting light;
    light.clear = glm::vec4(world.sky, 1);
    light.direction = glm::normalize(world.sunToward);
    light.radiance = world.sunLight;
    return light;
}

inline engine::gpu::Effects frame(glm::vec3 player, bool motionFilter, host::OutputSwitch& output,
                                  engine::gpu::Pipeline& pipeline) {
    auto fx = effects();
    fx.center = player;
    fx.extent = 12;
    fx.bias = .01f;
    // The width of the sun in the shadow pages is the penumbra over the resolution of the single sun map.
    // Normalise to the map of the highest level so that every level has the same width.
    if (cascades())
        fx.penumbra *= float(pipeline.rasterProfile().shadowResolution) / float(levels[2].shadowMap);
    fx.indirect = fx.bounceRadius = 0;
    if (bounces()) {
        fx.indirect = 1;
        fx.diffuseLight = engine::gpu::DiffuseLight::probes;
    }
    fx.samples = 1;
    fx.environmentScale = .6f;
    fx.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = level().bloom};
    bloom(fx, motionFilter);
    // +1.8 EV compensation brings mean metering (EV100 1.57) to the authored exposure (EV100 -0.26).
    fx.exposure = output.exposure(level().autoExposure, 1.8f);
    output.apply(pipeline);
    return fx;
}

// Compatibility helper for games that still fit their own pages.
inline void shadows(engine::gpu::Pipeline& pipeline) {
    if (cascades())
        pipeline.setSunCascades(level().cascades, level().sunDistance, level().sunReach);
}

inline void toggle(engine::gpu::Pipeline& pipeline) {
    const auto next = pipeline.rasterProfile() == performance ? fine : performance;
    // An unprepared request leaves the current profile active.
    (void)pipeline.selectRaster(next);
}
struct Controls {
    host::OutputSwitch output;
    bool motionFilter = false;
    host::Preset active = host::preset;

    void choose(engine::gpu::Pipeline& pipeline, std::string& problem) {
        try {
            select(pipeline);
            active = host::preset;
        } catch (const std::exception& error) {
            problem = error.what();
            host::preset = active;
            select(pipeline); // Roll back a partial change. The previous level keeps drawing.
        }
    }
    void update(const host::Input& input, float seconds, engine::gpu::Pipeline& pipeline) {
        if (switchQuality && input.pressed(host::Key::enter))
            toggle(pipeline);
        if (input.pressed(host::Key::digit4)) {
            motionFilter = !motionFilter;
            pipeline.reset();
        }
        output.update(input, seconds);
    }
    void reload(std::unique_ptr<engine::gpu::Pipeline>& pipeline, host::World& world, const engine::gpu::Config& config,
                const engine::materials::Environment& sky) {
        const auto upscale = pipeline->upscaleState().requested;
        host::restartRenderer(pipeline, world, config, [&] {
            auto q = prepared(sky, world.stage.scene());
            if (q.upscale) q.upscale = upscale;
            return q;
        });
        output.configured = nullptr;
        select(*pipeline);
    }
    std::string status(const engine::gpu::Pipeline& pipeline) const { return output.status(pipeline, level().autoExposure); }
};
} // namespace raster
