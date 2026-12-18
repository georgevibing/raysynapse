#include "clip-player.hpp"
#include "scene-fx.hpp"
#include <engine/render/bindings.hpp>
#include <engine/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

using model_viewer::ClipPlayer;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void requireNear(float actual, float expected, float eps, const char* message) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > eps)
        throw std::runtime_error(message);
}

void requireNearVec3(glm::vec3 actual, glm::vec3 expected, float eps, const char* message) {
    if (!model_viewer::isFiniteVec3(actual) || glm::length(actual - expected) > eps)
        throw std::runtime_error(message);
}

template <class Fn> void requireThrows(Fn&& fn, const char* message) {
    try {
        fn();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

struct StubLighting {
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
};

struct StubEffects {
    bool packedMotion = false;
    unsigned firstPackedDraw = UINT32_MAX;
};

struct StubPipeline {
    const engine::render::Scene* scene = nullptr;
    unsigned drawCalls = 0;
    bool lastCut = false;
    bool lastPackedMotion = false;
    unsigned firstPackedDraw = UINT32_MAX;
    uint64_t lastRevision = 0;
    bool reject = false;

    template <class Policy = engine::render::ScenePolicy>
    void draw(engine::render::ViewInput view, const StubLighting&, const StubEffects& effects,
              Policy&& = Policy{}) {
        if (reject)
            throw std::runtime_error("Draw failed");
        ++drawCalls;
        lastCut = view.cut;
        lastPackedMotion = effects.packedMotion;
        firstPackedDraw = effects.firstPackedDraw;
        lastRevision = scene ? scene->deform.revision : 0;
    }
};

engine::render::Scene makeStaticTriangleScene() {
    engine::render::Scene scene;
    scene.nodes.push_back({.name = "StaticRoot", .parent = -1, .local = glm::mat4(1.0f)});
    scene.materials.push_back({.name = "StaticMat"});
    scene.vertices.push_back({
        .position = {-2.0f, -0.5f, 0.0f},
        .normal = {0.0f, 0.0f, 1.0f},
        .uv = {0.0f, 0.0f},
        .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
        .color = {1.0f, 1.0f, 1.0f, 1.0f},
    });
    scene.vertices.push_back({
        .position = {-1.0f, -0.5f, 0.0f},
        .normal = {0.0f, 0.0f, 1.0f},
        .uv = {1.0f, 0.0f},
        .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
        .color = {1.0f, 1.0f, 1.0f, 1.0f},
    });
    scene.vertices.push_back({
        .position = {-1.5f, 0.5f, 0.0f},
        .normal = {0.0f, 0.0f, 1.0f},
        .uv = {0.5f, 1.0f},
        .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
        .color = {1.0f, 1.0f, 1.0f, 1.0f},
    });
    scene.indices = {0, 1, 2};
    scene.draws.push_back({
        .node = 0,
        .material = 0,
        .firstIndex = 0,
        .indexCount = 3,
        .minimum = {-2.0f, -0.5f, 0.0f},
        .maximum = {-1.0f, 0.5f, 0.0f},
    });
    scene.updateWorld();
    return scene;
}

engine::render::ViewInput makeDefaultView(const model_viewer::ModelBounds& bounds) {
    constexpr float kAspect = 16.0f / 9.0f;
    const auto eye =
        model_viewer::orbitEye(bounds, model_viewer::kDefaultYaw, model_viewer::kDefaultPitch, kAspect, 1.0f);
    const auto dist = model_viewer::orbitDistance(bounds.radius, model_viewer::kDefaultFovY, kAspect, 1.0f);
    return {
        .camera = model_viewer::makePerspective(eye, model_viewer::kDefaultYaw, model_viewer::kDefaultPitch,
                                                kAspect, bounds, dist),
        .width = 640u,
        .height = 360u,
        .sampling = engine::render::Sampling::single,
        .jitter = false,
        .cut = false,
    };
}

void testDefaultInactiveUnaffected() {
    ClipPlayer player;
    require(!player.active(), "Default ClipPlayer must be inactive");
    require(player.clipCount() == 0 && player.clipIndex() == -1 && player.clipName().empty(),
            "Inactive ClipPlayer clip metadata mismatch");
    require(player.duration() == 0.0 && player.time() == 0.0 && player.normalizedTime() == 0.0,
            "Inactive ClipPlayer timing mismatch");
    require(!player.playing() && player.looping() && !player.finished() && !player.pendingCut() &&
                !player.packedMotion(),
            "Inactive ClipPlayer flags mismatch");

    auto scene = makeStaticTriangleScene();
    require(!player.step(scene, 0.016), "Inactive step must return false");
    require(!player.publish(scene), "Inactive publish must return false");
    require(scene.deform.revision == 0, "Inactive ClipPlayer must not bump deform revision");

    StubPipeline pipeline{.scene = &scene};
    const auto bounds = model_viewer::computeModelBounds(scene);
    const auto view = makeDefaultView(bounds);
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{.packedMotion = false});
    require(pipeline.drawCalls == 1 && !pipeline.lastCut && !pipeline.lastPackedMotion &&
                pipeline.lastRevision == 0,
            "Inactive submit must forward static draw untouched");
}

void testRibbonFixtureSceneAndBounds(const std::filesystem::path& ribbon) {
    auto scene = makeStaticTriangleScene();
    ClipPlayer player;
    player.attachRig(scene, ribbon);

    require(player.active(), "Ribbon fixture must activate player");
    require(player.clipCount() == 1 && player.clipIndex() == 0 && player.clipName() == "bend",
            "Ribbon clip metadata mismatch");
    requireNear(static_cast<float>(player.duration()), 2.0f, 1e-5f, "Ribbon duration mismatch");
    require(player.actor() != nullptr && player.actor()->firstVertex == 3u && player.actor()->firstDraw == 1u,
            "Ribbon ranges must append after static geometry");
    require(scene.deform.firstVertex == 3u && scene.deform.firstDraw == 1u && scene.deform.revision == 1u,
            "Scene deformation tail not set for ribbon");
    require(scene.materials[1].name == "Green" && scene.materials[1].doubleSided,
            "Ribbon material mismatch");
    requireNear(scene.materials[1].roughness, 0.72f, 1e-5f, "Ribbon material roughness mismatch");
    requireNearVec3(player.actorLocalMinimum(), {-0.27f, -0.65f, 0.3f}, 1e-4f, "Rest local min mismatch");
    requireNearVec3(player.actorLocalMaximum(), {0.27f, 0.65f, 0.3f}, 1e-4f, "Rest local max mismatch");

    // Seek to peak bend (t = 1.0 s): top row shifts +0.84 X and +0.12 Y; static triangle stays intact.
    require(player.seek(1.0) && player.publish(scene), "Seek/publish to t=1.0 failed");
    requireNearVec3(scene.vertices[0].position, {-2.0f, -0.5f, 0.0f}, 1e-5f, "Static vertex corrupted");
    requireNearVec3(player.actorLocalMinimum(), {-0.27f, -0.65f, 0.3f}, 1e-4f, "Peak local min mismatch");
    requireNearVec3(player.actorLocalMaximum(), {1.11f, 0.77f, 0.3f}, 1e-4f, "Peak local max mismatch");
    requireNearVec3(scene.draws[1].maximum, {1.11f, 0.77f, 0.3f}, 1e-4f, "Scene draw bounds not updated");

    for (size_t i = 0; i < player.actor()->rig.vertices.size(); ++i) {
        const auto& rest = player.actor()->rig.vertices[i];
        const auto& live = scene.vertices[player.actor()->firstVertex + i];
        const glm::vec3 shift = rest.position.y > 0.0f ? glm::vec3(0.84f, 0.12f, 0.0f) : glm::vec3(0.0f);
        requireNearVec3(live.position, rest.position + shift, 1e-4f, "Ribbon peak vertex mismatch");
        require(live.color == rest.color, "Default skinning must preserve vertex color");
    }

    // Verify actorWorldBounds respects node transform.
    scene.nodes[player.actor()->node].local = glm::translate(glm::mat4(1.0f), {3.0f, 1.0f, -2.0f});
    scene.updateWorld();
    const auto worldBounds = player.actorWorldBounds(scene);
    requireNearVec3(worldBounds.minimum, {2.73f, 0.35f, -1.7f}, 1e-4f, "Translated actor world min mismatch");
    requireNearVec3(worldBounds.maximum, {4.11f, 1.77f, -1.7f}, 1e-4f, "Translated actor world max mismatch");

    // Verify full Renderer<> preparation succeeds on the deformed scene.
    (void)engine::render::bindMaterials(scene);
    const auto fullBounds = ClipPlayer::sceneBounds(scene);
    engine::render::Renderer<> renderer(scene);
    const auto& packet = renderer.prepare(makeDefaultView(fullBounds));
    require(packet.opaque.size() == 2u, "Deformed scene draws must remain visible to Renderer");
}

void testDeterministicLoopingAndOneShot(const std::filesystem::path& ribbon) {
    engine::render::Scene scene;
    ClipPlayer player;
    player.attachRig(scene, ribbon, {.loop = true, .autoplay = true});

    // 120 fixed ticks at 60 Hz must wrap deterministically to t == 0.0 (rest pose).
    for (int i = 0; i < 120; ++i)
        require(player.step(scene, 1.0 / 60.0), "Fixed-step loop tick failed");
    requireNear(static_cast<float>(player.time()), 0.0f, 1e-5f, "Loop did not wrap deterministically to 0");
    requireNearVec3(player.actorLocalMaximum(), {0.27f, 0.65f, 0.3f}, 1e-4f,
                    "Wrapped loop pose did not return to rest");

    // Stepping 10 x 0.25 s (2.5 s total) must match seek(0.5 s) identically.
    for (int i = 0; i < 10; ++i)
        require(player.step(scene, 0.25), "Multi-loop step failed");
    const glm::vec3 steppedMax = player.actorLocalMaximum();
    const double steppedTime = player.time();

    engine::render::Scene refScene;
    ClipPlayer refPlayer;
    refPlayer.attachRig(refScene, ribbon, {.loop = true, .autoplay = false});
    require(refPlayer.seek(0.5) && refPlayer.publish(refScene), "Reference seek(0.5) failed");
    requireNear(static_cast<float>(steppedTime), static_cast<float>(refPlayer.time()), 1e-5f,
                "Stepped loop time diverged from seek");
    requireNearVec3(steppedMax, refPlayer.actorLocalMaximum(), 1e-4f,
                    "Stepped loop bounds diverged from seek");

    // Speed scaling 2x: 0.25 s dt advances 0.5 s -> t = 1.0 s.
    require(player.setSpeed(2.0) && player.step(scene, 0.25), "Speed-scaled step failed");
    requireNear(static_cast<float>(player.time()), 1.0f, 1e-5f, "Speed scaling mismatch");

    // Pausing freezes time and avoids redundant scene.deform.revision increments.
    require(player.setPlaying(false), "Pause failed");
    const uint64_t pausedRev = scene.deform.revision;
    require(player.step(scene, 0.5), "Paused step should succeed as no-op");
    requireNear(static_cast<float>(player.time()), 1.0f, 1e-5f, "Paused player advanced time");
    require(scene.deform.revision == pausedRev, "Paused player bumped deform revision unnecessarily");

    // One-shot mode clamps at duration, reports finished(), and stops bumping revision.
    require(player.setLooping(false) && player.setSpeed(1.0) && player.setPlaying(true),
            "Switching to one-shot failed");
    require(player.step(scene, 5.0), "One-shot step past duration failed");
    require(player.finished(), "One-shot did not report finished");
    requireNear(static_cast<float>(player.time()), 2.0f, 1e-5f, "One-shot did not clamp to duration");
    const uint64_t finishedRev = scene.deform.revision;
    require(player.step(scene, 0.5), "Subsequent finished one-shot step failed");
    require(scene.deform.revision == finishedRev, "Finished one-shot bumped deform revision");
}

void testClipSwitchesAndScrub(const std::filesystem::path& ribbon) {
    engine::render::Scene scene;
    auto actor = engine::animation::appendActor(scene, ribbon);
    // Add a second clip ("lift", duration 1.0 s) that moves the tip +0.5 in Y.
    actor.rig.clips.push_back({
        .name = "lift",
        .duration = 1.0f,
        .tracks =
            {
                {
                    .channel = engine::animation::Channel::translation,
                    .target = 1u,
                    .interpolation = engine::animation::Interpolation::linear,
                    .times = {0.0f, 1.0f},
                    .values = {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f, 0.0f}},
                },
            },
    });

    ClipPlayer player;
    player.attachActor(scene, std::move(actor), {.loop = false, .autoplay = true});
    require(player.clipCount() == 2 && player.clipName(0) == "bend" && player.clipName(1) == "lift",
            "Two-clip actor metadata mismatch");
    (void)player.consumeCut();

    // Instant switch by name triggers cut flag and resets to t = 0.
    require(player.selectClip("lift", 0.0f), "Instant clip switch by name failed");
    require(player.clipIndex() == 1 && player.clipName() == "lift" && player.pendingCut(),
            "Instant clip switch did not set index or cut");
    require(player.step(scene, 1.0), "Stepping lift clip failed");
    requireNearVec3(player.actorLocalMaximum(), {0.27f, 1.15f, 0.3f}, 1e-4f, "Lift end pose mismatch");
    (void)player.consumeCut();

    // Crossfade switch back to "bend" does not flag a hard cut and blends smoothly.
    require(player.selectClip(0, 0.5f), "Crossfade clip switch failed");
    require(player.clipIndex() == 0 && !player.pendingCut(), "Crossfade must not set hard cut");
    require(player.step(scene, 0.25), "Mid-fade step failed");
    require(player.actorLocalMaximum().y > 0.70f && player.actorLocalMaximum().y < 1.10f,
            "Crossfade midpoint did not blend poses");

    // Scrubbing discards active fade, jumps to exact normalized pose, and sets cut.
    require(player.scrubNormalized(0.5) && player.publish(scene), "scrubNormalized(0.5) failed");
    require(player.pendingCut(), "Scrub must set cut flag");
    requireNear(static_cast<float>(player.time()), 1.0f, 1e-5f, "scrubNormalized(0.5) time mismatch");
    requireNearVec3(player.actorLocalMaximum(), {1.11f, 0.77f, 0.3f}, 1e-4f,
                    "Scrub did not discard active fade");

    // Continue blending even when the shorter incoming clip has reached its end.
    require(player.selectClip("lift", 2.0f) && player.step(scene, 1.0), "Long fade failed");
    require(!player.finished(), "Short incoming clip froze mid-blend");
    requireNearVec3(player.actorLocalMaximum(), {0.27f, 0.90f, 0.3f}, 1e-4f, "Long fade midpoint mismatch");
    require(player.step(scene, 1.0) && player.finished(), "Long fade did not finish");
    requireNearVec3(player.actorLocalMaximum(), {0.27f, 1.15f, 0.3f}, 1e-4f, "Long fade final pose mismatch");
    require(player.setLooping(true) && player.time() == 0.0 && player.pendingCut(),
            "End to looping transition must wrap with a cut");
    (void)player.consumeCut();
    require(player.selectClip("bend", 1.0f) && player.step(scene, 0.25) && player.setLooping(false) &&
                player.pendingCut(),
            "Cancelling a fade with a loop change must reset history");
}

void testCutAndSeekMotionResetThroughPipeline(const std::filesystem::path& ribbon) {
    engine::render::Scene scene;
    ClipPlayer player;
    player.attachRig(scene, ribbon, {.loop = true, .autoplay = true, .packedMotion = true});

    StubPipeline pipeline{.scene = &scene};
    const auto view = makeDefaultView(player.restBounds());

    // Frame 0: initial pose seeds zero motion (COLOR.xyz == position) and signals cut.
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(pipeline.lastCut && pipeline.lastPackedMotion, "Initial packedMotion submit must set cut");
    for (size_t i = 0; i < 6; ++i) {
        const auto& v = scene.vertices[i];
        requireNearVec3(glm::vec3(v.color), v.position, 1e-5f, "Initial motion pose must have zero velocity");
        require(v.color.w > 0.0f, "Packed RGB8 color channel must be populated");
    }

    // Frame 1: smooth advance from t = 0.0 -> 0.5 produces non-zero previous->current motion, no cut.
    const glm::vec3 prevTopPos = scene.vertices[4].position;
    require(player.advance(0.5), "Smooth advance failed");
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(!pipeline.lastCut && pipeline.lastPackedMotion, "Smooth frame must not signal cut");
    requireNearVec3(glm::vec3(scene.vertices[4].color), prevTopPos, 1e-4f,
                    "Smooth motion must store previous position in COLOR.xyz");
    require(glm::length(scene.vertices[4].position - glm::vec3(scene.vertices[4].color)) > 0.3f,
            "Smooth motion delta unexpectedly zero");

    require(player.step(scene, 0.0), "Stationary frame failed");
    requireNearVec3(glm::vec3(scene.vertices[4].color), scene.vertices[4].position, 1e-5f,
                    "Zero delta frame kept stale velocity");
    const auto revision = scene.deform.revision;
    require(player.step(scene, 0.0) && scene.deform.revision == revision,
            "Stationary frames repeated the motion reset");

    // Frame 2: seek(1.0) triggers cut + double-publish so COLOR.xyz == new position (zero motion).
    require(player.seek(1.0), "Seek failed");
    pipeline.reject = true;
    requireThrows([&] { player.submit(pipeline, scene, view, StubLighting{}, StubEffects{}); },
                  "Draw error swallowed");
    require(player.pendingCut(), "Failed draw consumed the cut");
    pipeline.reject = false;
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(pipeline.lastCut && pipeline.lastPackedMotion, "Seek submit must signal cut");
    requireNearVec3(glm::vec3(scene.vertices[4].color), scene.vertices[4].position, 1e-5f,
                    "Seek must seed zero local motion");

    // Frame 3: advance smoothly then trigger an external camera cut via view.cut = true.
    require(player.advance(0.25), "Advance before external cut failed");
    auto cutView = view;
    cutView.cut = true;
    player.submit(pipeline, scene, cutView, StubLighting{}, StubEffects{});
    require(pipeline.lastCut, "External view.cut must be preserved");
    requireNearVec3(glm::vec3(scene.vertices[4].color), scene.vertices[4].position, 1e-5f,
                    "External view.cut must seed zero local motion");

    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(!pipeline.lastCut, "External camera cut leaked into the next frame");

    // Pausing in packedMotion mode zeroes velocity on the next submit.
    require(player.advance(0.25), "Advance before pause failed");
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(glm::length(scene.vertices[4].position - glm::vec3(scene.vertices[4].color)) > 0.05f,
            "Expected non-zero motion before pause");
    require(player.setPlaying(false), "Pause failed");
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    requireNearVec3(glm::vec3(scene.vertices[4].color), scene.vertices[4].position, 1e-5f,
                    "Pausing must seed zero local motion");

    // Disabling packedMotion restores authored vertex RGBA colour.
    require(player.setPackedMotion(false), "Disabling packedMotion failed");
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(!pipeline.lastPackedMotion && pipeline.lastCut, "Disabling packedMotion must signal cut");
    require(scene.vertices[4].color == glm::vec4(1.0f, 1.0f, 1.0f, 1.0f),
            "Disabling packedMotion did not restore vertex RGBA");
}

void testValidationAndErrorRecovery(const std::filesystem::path& ribbon) {
    engine::render::Scene scene;
    ClipPlayer player;
    player.attachRig(scene, ribbon);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    require(!player.advance(-0.1) && !player.advance(nan) && !player.advance(inf),
            "Invalid dt was accepted");
    require(!player.seek(-0.01) && !player.seek(nan) && !player.seek(inf), "Invalid seek was accepted");
    require(!player.scrubNormalized(-0.01) && !player.scrubNormalized(1.01) && !player.scrubNormalized(nan),
            "Invalid scrubNormalized was accepted");
    require(!player.setSpeed(0.0) && !player.setSpeed(-1.0) && !player.setSpeed(nan),
            "Invalid speed was accepted");
    require(!player.selectClip(-1) && !player.selectClip(5) && !player.selectClip("missing") &&
                !player.selectClip(0, -0.5f) && !player.selectClip(0, static_cast<float>(nan)),
            "Invalid selectClip was accepted");

    // Failed loadRig must throw and preserve the previously active ClipPlayer.
    requireThrows([&] { (void)player.loadRig("nonexistent-model-viewer-test.rig"); },
                  "Missing .rig file did not throw");
    require(player.active() && player.clipName() == "bend",
            "Failed loadRig corrupted active ClipPlayer");

    auto stage = makeStaticTriangleScene();
    requireThrows([&] { player.attachRig(stage, ribbon, {.initialClipName = "missing"}); },
                  "Missing initial clip accepted");
    requireThrows([&] { player.attachRig(stage, ribbon, {.initialClipIndex = -1}); },
                  "Negative initial clip accepted");
    requireThrows([&] { player.attachRig(stage, ribbon, {.speed = inf}); }, "Infinite initial speed accepted");
    require(stage.nodes.size() == 1 && stage.draws.size() == 1 && stage.materials.size() == 1 &&
                stage.indices.size() == 3 && stage.vertices.size() == 3 &&
                stage.deform.firstDraw == UINT32_MAX && stage.deform.revision == 0,
            "Failed attach mutated the existing scene");
    require(player.actor()->firstVertex == 0 && player.step(scene, 0.5),
            "Failed attach invalidated original actor");
    require(player.setSpeed(2.0) && !player.advance(std::numeric_limits<double>::max()),
            "Overflowing playback increment accepted");

    // Move semantics preserve stable Rig address for Player::boundTo.
    ClipPlayer moved = std::move(player);
    require(!player.active() && moved.active(), "Move did not transfer active state");
    require(moved.seek(1.0) && moved.publish(scene), "Moved ClipPlayer failed to publish pose");

    // Broken scene range must be rejected without bumping scene.deform.revision.
    const uint64_t revBefore = scene.deform.revision;
    scene.draws[moved.actor()->firstDraw].node = 999u;
    require(moved.seek(0.5) && !moved.publish(scene) && scene.deform.revision == revBefore,
            "Broken scene draw range was not rejected");

    // clear() returns to inactive default state.
    moved.clear();
    require(!moved.active() && moved.clipCount() == 0, "clear() did not reset ClipPlayer");
}

void testRestOnlyAndPackedLimits(const std::filesystem::path& ribbon) {
    engine::render::Scene scene;
    auto actor = engine::animation::appendActor(scene, ribbon);
    actor.rig.clips.clear();
    actor.rig.vertices[0].color.w = 0.5f;
    ClipPlayer player;
    requireThrows([&] { player.attachActor(scene, actor, {.initialClipName = "bend"}); },
                  "Rest-only actor accepted a named clip");
    requireThrows([&] { player.attachActor(scene, actor, {.packedMotion = true}); },
                  "Initial motion packing silently dropped alpha");
    player.attachActor(scene, std::move(actor));
    require(player.active() && !player.playing() && !player.setPlaying(true) && !player.seek(1.0) &&
                player.clipIndex() == -1 && player.clipCount() == 0 && player.duration() == 0.0,
            "Rest-only rig should stay at the bind pose");
    require(!player.setPackedMotion(true) && scene.vertices[0].color.w == 0.5f,
            "Runtime motion packing silently dropped alpha");
    const auto revision = scene.deform.revision;
    require(player.step(scene, 0.5) && revision == scene.deform.revision,
            "Rest-only rig was unnecessarily republished");
    requireThrows([&] { player.attachRig(scene, ribbon, {.packedMotion = true}); },
                  "Motion packing incompatible adjacent draws accepted");
}

void testMixedRanges(const std::filesystem::path& ribbon) {
    using namespace engine::render;
    Scene scene;
    scene.nodes.push_back({"Panel"});
    scene.materials.push_back({"Leather"});
    scene.draws.push_back({0, 0, 0, 6, {-.31f, -.2f, 0}, {.31f, .2f, 0}});
    for (glm::vec2 p : {glm::vec2{-.31f, -.2f}, {.31f, -.2f}, {.31f, .2f}, {-.31f, .2f}})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4{1}});
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.updateWorld();
    model_viewer::SceneEffects dust;
    dust.prepare(scene, {0, 0, 0}, {0, .5f, 1});
    const auto dustOnly = scene;
    const auto d = scene.deform;
    const auto fxStart = d.firstVertex;
    const auto actorStart = scene.vertices.size();
    const auto update = [&](Scene& s, float t) { dust.update(s, {0, 0, 3}, {0, 0, -1}, t); };
    const auto equal = [](const Scene& a, const Scene& b, size_t start, size_t count) {
        return !std::memcmp(a.vertices.data() + start, b.vertices.data() + start, count * sizeof(Vertex));
    };
    ClipPlayer player;
    requireThrows([&] { player.attachRig(scene, ribbon, {.packedMotion = true}); },
                  "Undeclared dynamic prefix accepted");
    require(scene.vertices.size() == actorStart && scene.deform.revision == d.revision &&
                scene.indices == dustOnly.indices && !player.active(), "Failed attach mutated FX");
    requireThrows([&] { (void)model_viewer::DynamicRange(scene, d.firstDraw, SIZE_MAX, fxStart, SIZE_MAX); },
                  "Overflowing range accepted");
    auto invalid = scene;
    auto actor = engine::animation::appendActor(invalid, ribbon);
    auto overlap = actor;
    --overlap.firstVertex;
    const model_viewer::ClipOptions packed{.packedMotion = true, .prefix = dust.range()};
    requireThrows([&] { player.attachActor(invalid, overlap, packed); }, "Overlapping actor accepted");
    actor.rig.vertices[0].color.a = .5f;
    requireThrows([&] { player.attachActor(invalid, actor, packed); }, "Translucent vertex accepted");
    require(!player.active() && invalid.deform.revision == d.revision &&
                equal(dustOnly, invalid, 0, actorStart), "Failed validation partially published");

    player.attachRig(scene, ribbon, packed);
    require(scene.deform.firstDraw == d.firstDraw && scene.deform.firstVertex == fxStart &&
                player.firstPackedDraw() == d.firstDraw + 1 && player.actor()->firstVertex == actorStart &&
                dust.liveCount() == 256 && dust.range().vertexCount() == 1024, "Mixed ownership counters");
    auto second = dustOnly;
    ClipPlayer other;
    other.attachRig(second, ribbon, packed);
    auto control = dustOnly;
    const auto topology = scene.indices;
    for (unsigned i = 1; i <= 30; ++i) {
        const float t = float(i) / 60;
        update(scene, t);
        require(player.step(scene, 1. / 60) && other.step(second, 1. / 60), "Mixed skin failed");
        update(second, t);
        update(control, t);
        require(equal(scene, second, 0, scene.vertices.size()) && equal(scene, control, 0, actorStart) &&
                    scene.indices == topology && second.indices == topology,
                "Producer order changed rig, particle alpha or indices");
    }

    require(player.setPlaying(false) && player.publish(scene), "Mixed pause failed");
    const auto paused = scene;
    update(scene, 1.f);
    const auto revision = scene.deform.revision;
    require(player.step(scene, 0) && scene.deform.revision == revision &&
                equal(scene, paused, actorStart, scene.vertices.size() - actorStart) &&
                !equal(scene, paused, fxStart, dust.range().vertexCount()), "Paused rig changed during FX update");
    const auto saved = scene;
    StubPipeline pipeline{.scene = &scene};
    auto view = makeDefaultView(player.restBounds());
    view.cut = true;
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(pipeline.lastCut && pipeline.lastPackedMotion && pipeline.firstPackedDraw == d.firstDraw + 1 &&
                equal(scene, saved, 0, actorStart), "Packed camera cut touched earlier RGBA draws");

    auto stale = scene;
    stale.indices[stale.draws[d.firstDraw].firstIndex] = static_cast<std::uint32_t>(actorStart);
    requireThrows([&] { update(stale, 2); }, "FX accepted changed indices");
    require(!player.publish(stale) && stale.deform.revision == scene.deform.revision &&
                equal(scene, stale, 0, scene.vertices.size()), "Clean pose ignored stale topology");
    stale = scene;
    stale.draws.back().firstIndex = UINT32_MAX;
    require(!player.publish(stale) && !player.detach(stale) && player.active(), "Stale actor range accepted");
    stale = scene;
    stale.deform.firstVertex = static_cast<std::uint32_t>(actorStart);
    requireThrows([&] { update(stale, 2); }, "Shifted FX range accepted");
    require(!player.publish(stale), "Moved upload start accepted");

    const auto actorNode = player.actor()->node;
    require(player.detach(scene) && !player.active() && !scene.nodes[actorNode].visible &&
                scene.indices == topology && equal(scene, saved, 0, actorStart), "Detach damaged particles");
    view.cut = false;
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(pipeline.lastCut && !pipeline.lastPackedMotion && pipeline.firstPackedDraw == UINT32_MAX,
            "Detach left a packed suffix or stale history");
    update(scene, 0);
    update(control, 0);
    require(equal(scene, control, 0, actorStart), "Dust replay failed after detach");
}

void testDiskRigFile(const std::filesystem::path& rigPath) {
    ClipPlayer player;
    auto scene = player.loadRig(rigPath);
    require(player.active(), "Disk .rig failed to activate ClipPlayer");
    (void)engine::render::bindMaterials(scene);

    const auto bounds = ClipPlayer::sceneBounds(scene);
    engine::render::Renderer<> renderer(scene);
    const auto view = makeDefaultView(bounds);
    const auto& packet = renderer.prepare(view);
    require(!packet.opaque.empty() || !packet.transparent.empty(), "Disk .rig produced no rendered draws");

    StubPipeline pipeline{.scene = &scene};
    player.submit(pipeline, scene, view, StubLighting{}, StubEffects{});
    require(pipeline.drawCalls == 1 && pipeline.lastCut, "Initial disk .rig submit failed");

    if (player.clipCount() > 0) {
        require(player.step(scene, 0.25), "Disk .rig step failed");
        if (player.clipName() == "bend" && player.actor()->rig.vertices.size() == 6u) {
            const bool cubic = std::ranges::any_of(player.actor()->rig.clips[0].tracks, [](const auto& track) {
                return track.channel == engine::animation::Channel::weight &&
                       track.interpolation == engine::animation::Interpolation::cubic;
            });
            // At a quarter second linear interpolation is 1/4 and the GLB's Hermite weight is 5/32.
            const float height = 0.65f + 0.12f * (cubic ? 0.15625f : 0.25f);
            requireNearVec3(player.actorLocalMaximum(), {0.48f, height, 0.3f}, 1e-4f,
                            "Disk ribbon interpolation mismatch");
            require(player.seek(1.0) && player.publish(scene), "Disk ribbon.rig seek(1.0) failed");
            requireNearVec3(player.actorLocalMaximum(), {1.11f, 0.77f, 0.3f}, 1e-4f,
                            "Disk ribbon.rig peak bounds diverged from fixture");
        }
    }
}

} // namespace

int main(int argc, char** argv) try {
    require(argc >= 2, "Usage: clip-tests ribbon.rig [compiled.rig ...]");
    testDefaultInactiveUnaffected();
    testRibbonFixtureSceneAndBounds(argv[1]);
    testDeterministicLoopingAndOneShot(argv[1]);
    testClipSwitchesAndScrub(argv[1]);
    testCutAndSeekMotionResetThroughPipeline(argv[1]);
    testValidationAndErrorRecovery(argv[1]);
    testRestOnlyAndPackedLimits(argv[1]);
    testMixedRanges(argv[1]);
    for (int i = 1; i < argc; ++i)
        testDiskRigFile(argv[i]);
    std::cout << "model-viewer-clip-tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "model-viewer-clip-tests failed: " << e.what() << '\n';
    return 1;
}
