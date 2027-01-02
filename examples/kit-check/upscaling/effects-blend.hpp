#pragma once
// Everything that the scene mixes with what lies behind it, and reflections.
#include <raysynapse/render/fx.hpp>
#include <raysynapse/render/primitives.hpp>
#include <array>

namespace upscaleBlend {
using namespace raysynapse;

// Replaced before each Pipeline, including each of the three pictures of one scene.
inline std::vector<stage::Object> objects;
inline unsigned volumeFrame = 0;
inline unsigned reflectionFrame = 0;

inline glm::mat4 at(glm::vec3 position, float turn = 0) {
    return glm::rotate(glm::translate(glm::mat4(1), position), turn, glm::vec3(0, 1, 0));
}
inline void begin(host::World&) {
    objects.clear();
    volumeFrame = 0;
    reflectionFrame = 0;
}
inline stage::Model model(host::World& world, render::Geometry shape, render::Material material) {
    const auto name = material.name;
    render::MeshBuilder builder;
    const auto surface = builder.material(std::move(material));
    builder.mesh(std::move(shape), surface);
    return world.stage.load(builder.finish(), name);
}
inline void add(host::World& world, render::Geometry shape, render::Material material,
                glm::vec3 position, float turn = 0) {
    objects.push_back(world.stage.spawn(model(world, std::move(shape), std::move(material)), at(position, turn)));
}
inline void move(EffectFrame& frame) {
    const float t = frame.view.time;
    (void)frame.world.stage.move(objects.front(), at({.6f * std::sin(3 * t), 1.05f, .8f}, .55f + .3f * std::sin(t)));
}
inline void lobes(gpu::Quality& quality) { quality.lobes = true; }
inline void glass(host::World& world) {
    begin(world);
    add(world, render::sphere(.58f, 24, 12),
        {.name = "Blended glass", .base = {.35f, .7f, .9f, .3f}, .roughness = .08f,
         .blend = true, .doubleSided = true}, {0, 1.05f, .8f});
}
inline void panes(host::World& world) {
    begin(world);
    add(world, render::plane(1.7f, 1.8f),
        {.name = "Moving pane", .base = {.65f, .8f, .9f, .25f}, .roughness = .12f,
         .blend = true, .doubleSided = true}, {0, 1.05f, .8f}, .55f);
    add(world, render::plane(1.2f, 1.5f),
        {.name = "Rear pane", .base = {.9f, .55f, .3f, .4f}, .roughness = .25f,
         .blend = true, .doubleSided = true}, {-.45f, .9f, .25f}, .3f);
}

// A caller-owned soft sprite, with alpha at its corners rather than a texture download.
inline render::Geometry sprite() {
    render::Geometry shape;
    shape.vertices.push_back({{0, 0, 0}, {0, 0, 1}, {.5f, .5f}, {1, 0, 0, 1}, glm::vec4(1)});
    constexpr unsigned sides = 16;
    for (unsigned i = 0; i < sides; ++i) {
        const float angle = 2 * glm::pi<float>() * float(i) / float(sides);
        const glm::vec2 edge(std::cos(angle), std::sin(angle));
        shape.vertices.push_back({{edge, 0}, {0, 0, 1}, edge * .5f + .5f, {1, 0, 0, 1}, {1, 1, 1, 0}});
        shape.indices.insert(shape.indices.end(), {0, 1 + i, 1 + (i + 1) % sides});
    }
    return shape;
}
inline void sprites(host::World& world) {
    begin(world);
    const auto image = model(world, sprite(), {.name = "Sprite", .base = {.25f, .75f, 1, .7f},
                                              .blend = true, .doubleSided = true, .unlit = true});
    for (unsigned i = 0; i < 3; ++i)
        objects.push_back(world.stage.spawn(image, at({float(i) * .55f - .55f, 1, .8f})));
}
inline void faceSprites(EffectFrame& frame) {
    for (unsigned i = 0; i < objects.size(); ++i) {
        const float t = frame.view.time, phase = float(i) * 1.7f;
        const glm::vec3 center(.55f * (float(i) - 1) + .18f * std::sin(2 * t + phase),
                               1 + .3f * std::sin(3 * t + phase), .8f + .2f * float(i));
        const auto facing = render::Billboard::facing(frame.view.camera.eye - center);
        (void)frame.world.stage.move(objects[i], facing.transform(center, {.34f, .34f}));
    }
}
inline render::fx::EmitterSpec emitter() {
    return {.origin = {0, .35f, .8f}, .spawnExtent = {.3f, .15f, .2f},
            .velocityMin = {-.65f, 1.0f, -.3f}, .velocityMax = {.65f, 1.9f, .3f},
            .gravity = {0, -.45f, 0}, .emitRate = 0, .burstCount = 24,
            .minLifetime = 2, .maxLifetime = 2, .startSize = {.22f, .22f}, .endSize = {.4f, .4f},
            .startColor = {1, .7f, .2f, .8f}, .endColor = {.5f, .25f, .1f, 0}, .seed = 19};
}
inline void particles(host::World& world) {
    begin(world);
    const auto image = model(world, sprite(), {.name = "Particle", .base = {1, 1, 1, .85f},
                                              .blend = true, .doubleSided = true, .unlit = true});
    for (unsigned i = 0; i < emitter().burstCount; ++i)
        objects.push_back(world.stage.spawn(image, at({0, .5f, .8f})));
}
inline void flyParticles(EffectFrame& frame) {
    constexpr render::fx::ParticleBudget budget{24, 96, 144};
    const auto live = render::fx::evaluateParticles(emitter(), .2f + frame.view.time, budget);
    for (const auto& particle : live) {
        const auto object = objects.at(std::size_t(particle.id));
        const auto facing = render::Billboard::facing(frame.view.camera.eye - particle.position);
        (void)frame.world.stage.move(object, facing.transform(particle.position, particle.size * .5f));
        (void)frame.world.stage.tint(object, glm::vec3(particle.color));
        (void)frame.world.stage.opacity(object, particle.color.a);
    }
}

inline void additiveQuality(gpu::Quality& quality) { quality.shaders = {"upscale_blend_light"}; }
inline void additive(host::World& world) {
    begin(world);
    // The host shader adds light to the opaque picture. This is a scene-reading surface,
    // because Pipeline materials expose alpha blending, not an additive blend mode.
    add(world, render::plane(1.1f, 1.1f),
        {.name = "Added light", .base = {0, 0, 0, 1}, .emissive = {1.8f, .45f, .08f},
         .blend = true, .doubleSided = true, .unlit = true, .shader = 0}, {0, 1.05f, .8f}, .55f);
}
inline void volumeQuality(gpu::Quality& quality) {
    quality.volumes = 1;
    quality.volumeCells = 32768;
}
inline void volume(EffectFrame& frame, bool smoke) {
    gpu::VolumeSource source{.a = {-.12f, .12f, .7f}, .b = {.12f, .12f, .7f}, .radius = .14f,
                             .velocity = {0, 1.3f, 0}, .strength = 2,
                             .fuel = smoke ? 0.f : 1.f, .heat = smoke ? .15f : 1.f,
                             .soot = smoke ? 1.f : .2f};
    gpu::Volume gas{.id = 1, .lower = {-.6f, 0, .1f}, .upper = {.6f, 1.9f, 1.3f},
                    .cells = 32768, .scale = .75f, .sources = std::span(&source, 1),
                    .wind = {.25f + .2f * std::sin(2 * frame.view.time), 0, 0}, .steady = true};
    if (smoke) gas.smoke = {.albedo = {.3f, .34f, .38f}, .density = 2};
    // Compilation polls the same logical frame. Do not warm the gas for a different time
    // in the three techniques; an unsubmitted step is retained by setVolumes itself.
    const double seconds = frame.frame == volumeFrame ? 0. : 1. / 60.;
    frame.pipeline.setVolumes(std::span(&gas, 1), seconds);
    volumeFrame = frame.frame;
}
inline void smoke(EffectFrame& frame) { volume(frame, true); }
inline void fire(EffectFrame& frame) { volume(frame, false); }

inline void transmission(host::World& world) {
    begin(world);
    add(world, render::sphere(.6f, 24, 12),
        {.name = "Transmissive glass", .base = {.85f, .97f, 1, 1}, .roughness = .08f,
         .lobes = {.transmission = .95f, .ior = 1.45f, .thickness = .12f,
                   .attenuationColour = {.4f, .8f, .95f}, .attenuationDistance = .5f}}, {0, 1.05f, .8f});
}
inline void coated(host::World& world) {
    begin(world);
    add(world, render::sphere(.6f, 24, 12),
        {.name = "Coated paint", .base = {.45f, .025f, .015f, 1}, .roughness = .5f, .metallic = .5f,
         .coat = 1, .lobes = {.coatRoughness = .06f}}, {0, 1.05f, .8f});
}
inline void readerQuality(gpu::Quality& quality) { quality.shaders = {"upscale_behind"}; }
inline void reader(host::World& world) {
    begin(world);
    add(world, render::plane(1.7f, 1.8f),
        {.name = "Scene-reading pane", .base = {1, 1, 1, 1}, .blend = true, .doubleSided = true,
         .shader = 0, .parameters = {9, 0, 0, 0}, .displacement = .1f}, {0, 1.05f, .8f}, .55f);
}
inline void movingReader(EffectFrame& frame) {
    move(frame);
    (void)frame.world.stage.parameters(objects.front(), glm::vec4(9, frame.view.time, 0, 0));
}

inline void reflections(gpu::Quality& quality) {
    quality.screenReflections = true;
    quality.reflectionTechnique = gpu::ReflectionTechnique::screen;
}
inline gpu::ReflectionPlane reflectionPlane() {
    return {.center = {0, .015f, 0}, .halfExtent = {5, 4}, .maxRoughness = .3f};
}
inline void mirrors(gpu::Quality& quality) {
    static const std::array planes{reflectionPlane()};
    quality.screenReflections = true;
    quality.reflectionPlanes = planes;
}
enum class ReflectionFixture { screen, planar, moving };
inline const char* reflectionFixtureName(ReflectionFixture fixture) {
    return fixture == ReflectionFixture::screen ? "screen-reflections"
           : fixture == ReflectionFixture::planar ? "planar-mirrors" : "virtual-mirrors";
}
inline render::Perspective reflectionCamera(unsigned frame, float aspect) {
    const float turn = .04f * std::sin(float(frame) * .08f);
    const glm::vec3 focus(0, .35f, 0), eye(6 * std::sin(turn), 2.4f, 6 * std::cos(turn));
    return {eye, glm::normalize(focus - eye), 1.f, aspect, .05f, 80};
}
inline glm::vec3 reflectedPosition(unsigned frame, bool contained) {
    return contained ? glm::vec3(.6f * std::sin(float(frame) * .12f), .7f, .1f)
                     : glm::vec3(-6.5f + 13.f * float(std::clamp(frame, 1u, 40u) - 1) / 39.f, 1, .2f);
}
inline float reflectionExposure(unsigned frame) { return frame >= 25 && frame < 33 ? .5f : 1.f; }
inline void reflectingWorld(host::World& world) {
    begin(world);
    // The moving mirror requires every reflected solid to fit both views. The
    // surrounding starter yard is deliberately outside that compact footprint.
    (void)world.stage.show(world.ground, false);
    for (const auto& model : world.models) (void)world.stage.show(model.object, false);
    if (world.level)
        for (std::size_t node = 0; node < world.level->nodes().size(); ++node)
            (void)world.stage.show(world.level->object(node), false);
    add(world, render::sphere(.25f, 24, 12),
        {.name = "Reflected light", .base = {.5f, .06f, .02f, 1}, .emissive = {2, .3f, .04f}, .roughness = .3f},
        reflectedPosition(1, true));
    add(world, render::plane(10, 8),
        {.name = "Reflecting floor", .base = {.8f, .85f, .9f, 1}, .roughness = .12f, .metallic = .9f}, {0, 0, 0});
    (void)world.stage.move(objects.back(), glm::rotate(at({0, .015f, 0}), -.5f * glm::pi<float>(), glm::vec3(1, 0, 0)));
    // Its reflected image contains another reflection of the moving light.
    add(world, render::sphere(.25f, 24, 12),
        {.name = "Reflected polished object", .base = {.75f, .85f, .9f, 1}, .roughness = .07f, .metallic = 1},
        {-.6f, .45f, -.2f});
}
inline void planarWorld(host::World& world) {
    reflectingWorld(world);
    // Outside the physical view and inside the mirrored view throughout the
    // take: this keeps the ordinary planar tier observable while the light moves.
    add(world, render::box(.32f, .6f, .32f),
        {.name = "Offscreen reflected lamp", .base = {.02f, .08f, .3f, 1}, .emissive = {.08f, .5f, 3}, .roughness = .8f},
        {5.8f, 1.3f, .2f});
}
inline void checkReflection(const gpu::ReflectionState& state, ReflectionFixture fixture, bool expectMoving) {
    const bool screen = fixture == ReflectionFixture::screen;
    if (state.technique != (screen ? gpu::ReflectionTechnique::screen : gpu::ReflectionTechnique::planar) ||
        state.plane != (screen ? UINT32_MAX : 0u) || state.draws == 0)
        throw std::runtime_error(std::string(reflectionFixtureName(fixture)) +
            ": the reflection fixture did not draw its requested tier; inspect reflectionState(), plane placement and staged reflection programs");
    if ((expectMoving && !state.movingMirror) || (fixture != ReflectionFixture::moving && state.movingMirror))
        throw std::runtime_error(std::string(reflectionFixtureName(fixture)) +
            ": unexpected movingMirror state; keep the compact moving solids inside both views and the planar lamp outside the physical view");
}
inline void reflectedFrame(EffectFrame& frame, ReflectionFixture fixture) {
    // Callbacks run before drawing. Check only a preceding logical frame, never
    // an asynchronous preparation poll or the repeated warm-up at frame one.
    if (frame.frame > 1 && frame.frame != reflectionFrame) {
        const auto up = frame.pipeline.upscaleState();
        const bool superResolution = up.active == gpu::UpscaleActive::fsr31 ||
            up.active == gpu::UpscaleActive::dlss || up.active == gpu::UpscaleActive::fsr4 ||
            up.active == gpu::UpscaleActive::fsr31Runtime;
        const bool continuous = superResolution
            ? !up.reset && up.historyFrames > 1 : frame.pipeline.temporalState().historyFrames > 0;
        checkReflection(frame.pipeline.reflectionState(), fixture,
                        fixture == ReflectionFixture::moving && continuous && frame.pipeline.rasterProfile().sceneSamples == 1);
    }
    reflectionFrame = frame.frame;
    frame.view.camera = reflectionCamera(frame.frame, frame.view.camera.aspect);
    frame.view.cut |= frame.frame == 17;
    frame.light.exposure = reflectionExposure(frame.frame);
    frame.effects.screenReflections.quality = gpu::ReflectionQuality::high;
    (void)frame.world.stage.move(objects.front(), at(reflectedPosition(frame.frame, fixture == ReflectionFixture::moving)));
}
inline void screenReflection(EffectFrame& frame) { reflectedFrame(frame, ReflectionFixture::screen); }
inline void planarReflection(EffectFrame& frame) { reflectedFrame(frame, ReflectionFixture::planar); }
inline void movingReflection(EffectFrame& frame) { reflectedFrame(frame, ReflectionFixture::moving); }
inline void scatterQuality(gpu::Quality& quality) { quality.lobes = quality.scatterBlur = true; }
inline void scatter(host::World& world) {
    begin(world);
    add(world, render::sphere(.6f, 32, 16),
        {.name = "Wax", .base = {.8f, .38f, .22f, 1}, .roughness = .6f,
         .lobes = {.scatter = 1, .scatterDistance = {.025f, .01f, .005f}}}, {0, 1.05f, .8f});
    add(world, render::box(.08f, 1.5f, .08f), {.name = "Wax shadow", .base = {.08f, .08f, .08f, 1}}, {.45f, 1.2f, 1.1f});
}
} // namespace upscaleBlend

inline std::vector<EffectScene> blendEffects() {
    using namespace upscaleBlend;
    return {
        {"blended-glass", nullptr, glass, nullptr, move},
        {"blended-panes", nullptr, panes, nullptr, move},
        {"sprites", nullptr, sprites, nullptr, faceSprites},
        {"particles", nullptr, particles, nullptr, flyParticles},
        {"additive-light", additiveQuality, additive, nullptr, move},
        {"smoke-volumes", volumeQuality, begin, nullptr, smoke},
        {"fire-volumes", volumeQuality, begin, nullptr, fire},
        {"transmissive-lobes", lobes, transmission, nullptr, move},
        {"coated-lobes", lobes, coated, nullptr, move},
        {"scene-readers", readerQuality, reader, nullptr, movingReader},
        {"screen-reflections", reflections, reflectingWorld, nullptr, screenReflection},
        {"planar-mirrors", mirrors, planarWorld, nullptr, planarReflection},
        {"virtual-mirrors", mirrors, reflectingWorld, nullptr, movingReflection},
        {"scatter-blur", scatterQuality, scatter, nullptr, move},
    };
}
