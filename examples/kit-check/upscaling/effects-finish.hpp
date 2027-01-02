#pragma once
// Everything that happens to the finished picture, and what is drawn over it.
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/thin.hpp>
#include <array>

namespace finish_effects {
inline raysynapse::stage::Object subject;
inline raysynapse::render::DebugDraw drawing;

inline raysynapse::stage::Object mesh(host::World& world, raysynapse::render::Geometry geometry,
                                 raysynapse::render::Material material, glm::vec3 at) {
    raysynapse::render::MeshBuilder builder;
    const auto finish = builder.material(std::move(material));
    builder.mesh(std::move(geometry), finish);
    return world.stage.spawn(world.stage.load(builder.finish(), "Finish fixture"),
                             glm::translate(glm::mat4(1), at));
}
inline void output(raysynapse::gpu::Quality& quality) { quality.outputPass = true; }
inline void lamp(host::World& world) {
    subject = mesh(world, raysynapse::render::box(.06f, .06f, .06f),
                   {.name = "Moving lamp", .base = {0, 0, 0, 1}, .emissive = {120, 55, 12}, .roughness = 1},
                   {-.7f, 1.3f, .4f});
}
inline void moveLamp(EffectFrame& frame) {
    const auto at = glm::vec3(-.7f + .3f * std::sin(float(frame.frame) * .06f), 1.3f, .4f);
    (void)frame.world.stage.move(subject, glm::translate(glm::mat4(1), at));
}
inline void focusObjects(host::World& world) {
    mesh(world, raysynapse::render::box(.18f, .75f, .18f),
         {.name = "Near focus marker", .base = {.9f, .25f, .08f, 1}, .roughness = .6f}, {1.15f, .75f, 1.4f});
    mesh(world, raysynapse::render::box(.18f, .75f, .18f),
         {.name = "Far focus marker", .base = {.1f, .35f, .8f, 1}, .roughness = .6f}, {-1.1f, .75f, -1.6f});
    mesh(world, raysynapse::render::box(.06f, .06f, .06f),
         {.name = "Far focus lamp", .base = {0, 0, 0, 1}, .emissive = {24, 16, 5}, .roughness = 1},
         {-.8f, 1.4f, -1.6f});
}
inline void focus(EffectFrame& frame) {
    frame.effects.finish.focusDistance = glm::dot(glm::vec3(0, .8f, 0) - glm::vec3(frame.view.camera.eye),
                                                 glm::normalize(glm::vec3(frame.view.camera.forward)));
    frame.effects.finish.defocus = 14;
    frame.effects.finish.maxBlurPixels = 24;
}
inline void movingObject(host::World& world) {
    subject = mesh(world, raysynapse::render::box(.22f, .5f, .22f),
                   {.name = "Moving blur subject", .base = {.95f, .22f, .04f, 1}, .roughness = .4f},
                   {-1.3f, .9f, .7f});
}
inline void moveSubject(EffectFrame& frame) {
    const auto at = glm::vec3(-1.3f + 2.6f * float(frame.frame - 1) / 39.f, .9f, .7f);
    (void)frame.world.stage.move(subject, glm::translate(glm::mat4(1), at));
}
inline void automaticExposure(EffectFrame& frame) {
    const float gain = std::exp2(-2.f + 5.f * float(frame.frame - 1) / 39.f);
    frame.light.radiance *= gain; frame.light.clear = glm::min(frame.light.clear * glm::vec4(glm::vec3(gain), 1), glm::vec4(1)); // A clear colour ends at 1.
    frame.effects.environmentScale *= gain; frame.effects.continuousLighting = true;
    frame.effects.exposure = {.mode = raysynapse::gpu::ExposureMode::automatic, .seconds = 1.f / 60.f};
}
inline void markThin(host::World& world, bool solid) {
    // Stage owns the starter scene; mark only this fixture's rigid material after all its meshes are loaded.
    // The test adds no more geometry after this point, so the vertex-width stream remains fixed.
    auto& scene = world.stage.scene();
    scene.thin.resize(scene.vertices.size());
    for (const auto& draw : scene.draws) {
        if (scene.materials[draw.material].name != (solid ? "Marked thin solid" : "Marked thin wire"))
            continue;
        for (const auto index : std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount)) {
            const auto p = scene.vertices[index].position;
            const auto radial = glm::vec3(p.x, 0, p.z);
            scene.thin[index].across = solid ? glm::vec4(glm::normalize(radial), 2 * glm::length(radial))
                                             : glm::vec4(0, p.y < 0 ? -1.f : 1.f, 0, .004f);
        }
    }
    raysynapse::render::validateThinFeatures(scene);
}
inline void thinObjects(host::World& world, bool solid) {
    for (unsigned i = 0; i != 5; ++i) {
        const auto color = i & 1 ? glm::vec4(.85f, .85f, .85f, 1) : glm::vec4(.025f, .025f, .025f, 1);
        mesh(world, solid ? raysynapse::render::box(.006f, 1.1f, .006f) : raysynapse::render::plane(1.7f, .004f),
             {.name = solid ? "Marked thin solid" : "Marked thin wire", .base = color, .roughness = .7f,
              .doubleSided = !solid},
             solid ? glm::vec3(-.9f + .18f * float(i), .75f, .7f) : glm::vec3(-.1f, .45f + .17f * float(i), .7f));
    }
    mesh(world, raysynapse::render::box(.18f, .65f, .18f),
         {.name = "Thin feature occluder", .base = {.2f, .25f, .3f, 1}, .roughness = 1}, {-.45f, .6f, .95f});
    markThin(world, solid);
}
inline void cappedThinSolids(host::World& world) {
    thinObjects(world, true);
    auto& scene = world.stage.scene();
    // box() splits vertices per face: the +/-Y cap triangles become ordinary geometry,
    // while the four side faces keep their radial thin markers within each same draw.
    for (const auto& draw : scene.draws) {
        if (scene.materials[draw.material].name != "Marked thin solid")
            continue;
        for (const auto index : std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount))
            if (std::abs(scene.vertices[index].normal.y) > .5f)
                scene.thin[index] = {};
    }
    raysynapse::render::validateThinFeatures(scene);
}
inline void uploadedThin(raysynapse::gpu::Pipeline&, host::World& world) {
    // The constructor has uploaded this complete static fixture. A normal first Stage::sync would
    // repeat that geometry upload, which marked foreground correctly refuses after construction.
    // Acknowledge only these initial edits; every later sync still goes to the real Pipeline.
    // Streamed images would need real upload work and do not belong to this static fixture.
    for (const auto& texture : world.stage.scene().textures)
        if (texture.finer)
            throw std::logic_error("The thin foreground fixture needs fully loaded textures");
    struct Uploaded {
        bool edit(const raysynapse::render::SceneEdit&) const { return true; }
    } uploaded;
    (void)world.stage.sync(uploaded);
}
} // namespace finish_effects

inline std::vector<EffectScene> finishEffects() {
    using namespace finish_effects;
    return {
        {.name = "bloom-pyramid", .quality = [](raysynapse::gpu::Quality& q) { q.outputPass = q.bloomPyramid = true; },
         .build = lamp, .frame = [](EffectFrame& f) {
             moveLamp(f); f.effects.finish.bloom = .06f; f.effects.finish.bloomFilter = raysynapse::gpu::BloomFilter::pyramid;
         }},
        {.name = "bloom-local", .quality = output, .build = lamp, .frame = [](EffectFrame& f) {
             moveLamp(f); f.effects.finish.bloom = .15f;
         }},
        {.name = "bloom-local-rain", .quality = upscaling_air::weatherQuality, .build = lamp,
         .frame = [](EffectFrame& f) {
             upscaling_air::precipitation(f, false); moveLamp(f); f.effects.finish.bloom = .15f;
         }},
        {.name = "sharpen", .quality = output, .frame = [](EffectFrame& f) { f.effects.finish.sharpen = .5f; }},
        {.name = "focus-compact", .quality = output, .build = focusObjects, .frame = focus},
        {.name = "focus-compact-rain", .quality = upscaling_air::weatherQuality, .build = focusObjects,
         .frame = [](EffectFrame& f) { upscaling_air::precipitation(f, false); focus(f); }},
        {.name = "focus-layered", .quality = [](raysynapse::gpu::Quality& q) { q.outputPass = q.focusBlur = true; },
         .build = focusObjects, .frame = focus},
        {.name = "motion-blur", .quality = output, .build = movingObject, .frame = [](EffectFrame& f) {
             moveSubject(f); f.effects.finish.shutter = 2; f.effects.finish.maxBlurPixels = 24;
         }},
        {.name = "motion-blur-rain", .quality = upscaling_air::weatherQuality, .build = movingObject,
         .frame = [](EffectFrame& f) {
             upscaling_air::precipitation(f, false); moveSubject(f);
             f.effects.finish.shutter = 2; f.effects.finish.maxBlurPixels = 24;
         }},
        {.name = "automatic-exposure", .quality = output, .frame = automaticExposure},
        {.name = "hdr-output", .quality = output, .build = lamp,
         .ready = [](raysynapse::gpu::Pipeline& p, host::World&) { p.setOutput({.hdr = raysynapse::gpu::Hdr::always}); },
         .frame = moveLamp},
        {.name = "outlines", .quality = [](raysynapse::gpu::Quality& q) { q.outlineSamples = 4; },
         .build = [](host::World& w) { if (!w.models.empty()) (void)w.stage.outline(w.models.front().object, 1); },
         .frame = [](EffectFrame& f) {
             f.effects.outlines[0] = {.line = {1, .6f, .1f, 1}, .hiddenLine = {1, .6f, .1f, 1},
                                     .hiddenFill = {1, .6f, .1f, .2f}, .width = 3};
         }},
        {.name = "debug-drawing", .quality = [](raysynapse::gpu::Quality& q) { q.debugDraw = true; },
         .frame = [](EffectFrame& f) {
             drawing.clear(); drawing.sphere({0, .8f, 0}, .85f, {.color = {.2f, 1, .4f, 1}, .width = 3});
             drawing.arrow({-.9f, .05f, .8f}, {.8f, .7f, .8f}, {.color = {1, .45f, .1f, 1}, .width = 4});
             f.effects.debugDraw = &drawing;
         }},
        {.name = "world-text", .quality = [](raysynapse::gpu::Quality& q) { q.debugDraw = true; },
         .frame = [](EffectFrame& f) {
             drawing.clear(); drawing.text({0, 1.9f, 0}, "ROBOT\n100 HP", {.color = {1, .85f, .2f, 1}}, 24);
             drawing.text({0, .35f, -.7f}, "BEHIND", {.color = {.2f, .9f, 1, 1}}, 18);
             f.effects.debugDraw = &drawing;
         }},
        {.name = "hud-feed", .ready = [](raysynapse::gpu::Pipeline& p, host::World& w) {
             const std::array targets{raysynapse::gpu::RenderTarget{320, 320}}; p.setTargets(targets);
             if (p.upscaleState().support.fsr.reason != raysynapse::gpu::UpscaleReason::notPrepared)
                 p.setUpscale(0, p.upscaleState().requested);
             (void)w.sync(p);
             raysynapse::gpu::Hud hud; hud.rect({20, 20, 264, 264}, {.06f, .06f, .06f, 1});
             hud.target(0, {24, 24, 256, 256}); p.setHud(hud);
         }, .frame = [](EffectFrame& f) {
             auto view = f.view; view.width = view.height = 320; view.camera.aspect = 1;
             view.camera.eye = {-2.6f, 1.8f, 2.6f}; view.camera.forward = glm::normalize(glm::vec3(0, .8f, 0) - view.camera.eye);
             f.pipeline.renderTo(0, view, f.light, f.effects, f.world.stage.policy());
         }},
        {.name = "thin-wires", .build = [](host::World& w) { thinObjects(w, false); }, .ready = uploadedThin},
        {.name = "thin-solids", .build = [](host::World& w) { thinObjects(w, true); }, .ready = uploadedThin},
        {.name = "thin-capped-solids", .build = cappedThinSolids, .ready = uploadedThin,
         .fallback = "requiresNativeSize"},
        {.name = "bloom-local-automatic", .quality = output, .build = lamp, .frame = [](EffectFrame& f) {
             moveLamp(f); automaticExposure(f); f.effects.finish.bloom = .15f;
         }},
        {.name = "bloom-coverage", .quality = output, .build = lamp, .frame = [](EffectFrame& f) {
             moveLamp(f); f.effects.finish.bloom = .15f; f.effects.finish.coverageBloom = true;
         }, .fallback = "combinationUnsupported"},
        {.name = "thin-motion-blur", .quality = output,
         .build = [](host::World& w) { movingObject(w); thinObjects(w, false); }, .ready = uploadedThin,
         .frame = [](EffectFrame& f) { moveSubject(f); f.effects.finish.shutter = 2; f.effects.finish.maxBlurPixels = 24; },
         .fallback = "combinationUnsupported"},
    };
}
