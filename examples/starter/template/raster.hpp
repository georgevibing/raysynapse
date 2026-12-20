#pragma once
#include "host/game.hpp"

#include <engine/device/pipeline.hpp>

#include <algorithm>

namespace raster {
// Set true to reserve both profiles at startup and switch with Enter.
inline constexpr bool switchQuality = false;
inline constexpr engine::gpu::RasterProfile performance{1, 512}, fine{4, 2048};

// What each host::Preset asks of the renderer: low, medium, high. Tune them for your game.
// host::preset is the one in use.
// The host also limits pixel count. See host/web/support.js and host/resolution.hpp.
struct Level {
    unsigned shadowMap; // Pixels along a side.
    float bloom;        // Glow around bright things. Zero skips the pass.
    bool autoExposure;  // Meter the view and adapt like an eye. Off uses Lighting::exposure.
    // Compensation for new content: run once at 0, then use
    // pipeline->exposure()->metered - log2(1 / (1.2 * Lighting::exposure)). See docs/exposure.md.
    // Sun shadows in cascades fitted to the camera, out to `sunDistance` metres. Zero cascades
    // keeps one sun map around the player. Each cascade holds a page of pageSize² × 4 bytes.
    // See docs/sun-shadows.md in the RaySynapse repository.
    unsigned cascades = 0, pageSize = 512;
    float sunDistance = 0;
    // Volumetric fog in froxels of fogTile² pixels and 64 depth slices, lit by the sun through
    // its shadows. Zero builds no fog. fogExtinction is the share of light lost per metre: .01
    // keeps 37% of the light from 100 m away. See docs/fog.md in the RaySynapse repository.
    // Off by default: beam edges still widen while the camera pans (docs/fog.md#limits). To try
    // it, set fogTile to 16 for Medium or 8 for High.
    unsigned fogTile = 0;
    float fogExtinction = 0;
    // Screen-space reflections on glossy surfaces (roughness under 0.5), traced in the previous
    // frame. They cost a half-size image pyramid and 0.14 ms on a mirror floor, 0.48 ms on a
    // rough one, at 1672x941 on the RTX 4090 test machine (docs/reflections.md#cost). Off by
    // default: objects thinner than the 0.3 m thickness still draw a little wider in their
    // reflection, and the far tip of a mirror reflection can fall short by a few pixels
    // (docs/reflections.md#limits). The stock ground has roughness 0.9 (host/world.hpp), above
    // maxRoughness, so it shows no reflection: for a reflective floor set the Ground material's
    // .roughness to .3f there. To try it, set reflections to true for High and add
    // engine_stage_reflections(game) to CMakeLists.txt. Not with occlusion below yet: the pipeline
    // refuses the pair by name.
    bool reflections = false;
    // Darkens sky and bounce light in creases and under feet. Off by default: with history,
    // a moving occluder leaves a fading trail, and a moving character's contact shade lags a
    // frame. To try it, end a level with {.enabled = true} (Medium) or {.enabled = true,
    // .quality = engine::gpu::OcclusionQuality::high} (High). Off skips the pass and its
    // buffers. See docs/ambient-occlusion.md in the RaySynapse repository.
    engine::gpu::AmbientOcclusion occlusion{};
};
inline constexpr Level levels[]{
    {512, 0, false}, {1024, .15f, true, 3, 512, 40, 0, .01f}, {2048, .15f, true, 4, 1024, 80, 0, .01f}};
inline const Level& level() {
    return levels[unsigned(host::preset)];
}
// A pipeline has either a second raster profile or shadow pages.
inline bool cascades() {
    return !switchQuality && level().cascades > 0;
}

inline engine::gpu::Quality quality(const engine::materials::Environment& sky) {
    engine::gpu::Quality q{.shadowResolution = level().shadowMap, .photometric = true, .environment = &sky};
    // Automatic exposure and HDR output. See docs/exposure.md. Low has no automatic exposure but
    // keeps the pass so key 5 can turn on HDR. It builds the output pipelines and zeroes two small
    // buffers at startup: about 8 ms of a 320 ms start on the RTX 4090 test machine.
    q.outputPass = true;
    // Levels with bloom reserve the pyramid (Finish::bloomFilter): two compute programs at startup
    // and images from half the view size down. See docs/finish.md#bloom-pyramid.
    q.bloomPyramid = level().bloom > 0;
    if constexpr (switchQuality) {
        q.sceneSamples = performance.sceneSamples;
        q.shadowResolution = performance.shadowResolution;
        q.alternateRaster = fine;
    }
    if (cascades()) {
        q.shadowPages = level().cascades;
        q.pageSize = level().pageSize;
    }
    q.ambientOcclusion = !switchQuality && level().occlusion.enabled; // Refuses a second raster profile.
    q.fogTile = switchQuality ? 0 : level().fogTile; // Fog cannot be combined with a second profile.
    q.screenReflections = !switchQuality && level().reflections; // Nor can reflections.
    return q;
}
// Also draws glass, cloth and brushed metal at Medium and High when a model in the scene uses them.
// Low and switchQuality draw them as plain surfaces. A pipeline with lobes keeps a scene copy of
// about 8 bytes a pixel per view. See docs/meshes.md#glass-cloth-and-brushed-metal.
inline bool wantsLobes(const engine::render::Scene& scene) {
    return !switchQuality && host::preset != host::Preset::low &&
           std::ranges::any_of(scene.materials, [](const auto& m) { return m.lobes.active(); });
}
inline bool lobesBuilt = false; // Whether the last quality() turned them on.
inline engine::gpu::Quality quality(const engine::materials::Environment& sky, const engine::render::Scene& scene) {
    auto q = quality(sky);
    q.lobes = lobesBuilt = wantsLobes(scene);
    return q;
}
// True when a model saved while the game runs brings the first lobed material. The game then
// starts the renderer again, as for a saved shader, so the lobes draw. Removing them later keeps
// the scene copy until the next restart.
inline bool needsLobes(const engine::render::Scene& scene) {
    return !lobesBuilt && wantsLobes(scene);
}
// The effects a level asks for. main.cpp sets the rest each frame.
inline engine::gpu::Effects effects() {
    engine::gpu::Effects fx;
    if (!switchQuality && level().fogTile)
        fx.fog.extinction = level().fogExtinction;
    // Screen-space strength 0 to 1 when reserved. Effects::screenReflections keeps its defaults.
    fx.reflections = !switchQuality && level().reflections ? 1.f : 0.f;
    fx.ambientOcclusion = level().occlusion;
    fx.ambientOcclusion.enabled = fx.ambientOcclusion.enabled && !switchQuality;
    return fx;
}
// Bloom of every frame. The pyramid keeps the light of small moving highlights steady. Key 4 (the
// motion filter) compares the older Finish::coverageBloom on the local filter, with guarded history.
// The pyramid spreads a little of every light over the whole frame: at 0.06 near-black pixels rise
// by under 2 codes (docs/finish.md#bloom-pyramid). The local filter keeps the level's strength.
inline constexpr float pyramidBloom = .06f;
inline void bloom(engine::gpu::Effects& effects, bool motionFilter) {
    effects.finish.coverageBloom = effects.guardHistory = motionFilter;
    if (level().bloom > 0 && !motionFilter) {
        effects.finish.bloomFilter = engine::gpu::BloomFilter::pyramid;
        effects.finish.bloom = pyramidBloom;
    }
}
// Call after every new pipeline. Without cascades the sun map follows effects.center.
inline void shadows(engine::gpu::Pipeline& pipeline) {
    if (cascades())
        pipeline.setSunCascades(level().cascades, level().sunDistance);
}

inline void toggle(engine::gpu::Pipeline& pipeline) {
    const auto next = pipeline.rasterProfile() == performance ? fine : performance;
    // An unprepared request leaves the current profile active.
    (void)pipeline.selectRaster(next);
}
} // namespace raster
