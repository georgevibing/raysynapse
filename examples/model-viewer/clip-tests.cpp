#include "clip-player.hpp"
#include "motion-bounds.hpp"
#include "scene-fx.hpp"
#include <raysynapse/render/bindings.hpp>
#include <raysynapse/render/renderer.hpp>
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
    const raysynapse::render::Scene* scene = nullptr;
    unsigned drawCalls = 0;
    bool lastCut = false;
    bool lastPackedMotion = false;
    unsigned firstPackedDraw = UINT32_MAX;
    uint64_t lastRevision = 0;
    bool reject = false;

    template <class Policy = raysynapse::render::ScenePolicy>
    void draw(raysynapse::render::ViewInput view, const StubLighting&, const StubEffects& effects,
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

raysynapse::render::Scene makeStaticTriangleScene() {
    raysynapse::render::Scene scene;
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

raysynapse::render::ViewInput makeDefaultView(const model_viewer::ModelBounds& bounds) {
    constexpr float kAspect = 16.0f / 9.0f;
    const auto eye =
        model_viewer::orbitEye(bounds, model_viewer::kDefaultYaw, model_viewer::kDefaultPitch, kAspect, 1.0f);
    const auto dist = model_viewer::orbitDistance(bounds.radius, model_viewer::kDefaultFovY, kAspect, 1.0f);
    return {
        .camera = model_viewer::makePerspective(eye, model_viewer::kDefaultYaw, model_viewer::kDefaultPitch,
                                                kAspect, bounds, dist),
        .width = 640u,
        .height = 360u,
        .sampling = raysynapse::render::Sampling::single,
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
    (void)raysynapse::render::bindMaterials(scene);
    const auto fullBounds = ClipPlayer::sceneBounds(scene);
    raysynapse::render::Renderer<> renderer(scene);
    const auto& packet = renderer.prepare(makeDefaultView(fullBounds));
    require(packet.opaque.size() == 2u, "Deformed scene draws must remain visible to Renderer");
}

void testDeterministicLoopingAndOneShot(const std::filesystem::path& ribbon) {
    raysynapse::render::Scene scene;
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

    raysynapse::render::Scene refScene;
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
    raysynapse::render::Scene scene;
    auto actor = raysynapse::animation::appendActor(scene, ribbon);
    // Add a second clip ("lift", duration 1.0 s) that moves the tip +0.5 in Y.
    actor.rig.clips.push_back({
        .name = "lift",
        .duration = 1.0f,
        .tracks =
            {
                {
                    .channel = raysynapse::animation::Channel::translation,
                    .target = 1u,
                    .interpolation = raysynapse::animation::Interpolation::linear,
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

    // Blend bend at 0.5 s into lift. The outgoing joint and morph keep advancing.
    require(player.setPackedMotion(true) && player.selectClip(0) && player.step(scene, 0.5) &&
                player.consumeCut(), "Fast switch setup failed");
    const auto& tip = scene.vertices.at(player.actor()->firstVertex + 5);
    require(player.selectClip(1, 0.25f) && player.step(scene, 0.0625), "Fast switch failed");
    requireNearVec3(tip.position, {0.668671875f, 0.7118359375f, 0.3f}, 1e-4f, "Wrong quarter fade");
    const auto previous = tip.position;

    // Replace at 25% of the blend. Restoring only "lift" jumps to the unmixed tip.
    auto incoming = *player.actor();
    std::swap(incoming.rig.clips[0], incoming.rig.clips[1]);
    auto edited = scene;
    edited.vertices.back().position = {9, 8, 7}; // Unrelated history must never enter the first frame.
    ClipPlayer resumed;
    resumed.attachActor(edited, incoming, {.packedMotion = true}, &player);
    const auto& newTip = edited.vertices.at(resumed.actor()->firstVertex + 5);
    require(resumed.clipIndex() == 0 && resumed.clipName() == "lift" && !resumed.looping() && resumed.consumeCut(),
            "Reordered replacement lost the selected action or history cut");
    requireNearVec3(newTip.position, previous, 1e-6f, "Reload dropped the outgoing action");
    requireNearVec3(glm::vec3(newTip.color), previous, 1e-6f, "Reload retained unrelated motion");

    require(player.step(scene, 0.0625) && !player.pendingCut(), "Fast switch reset history");
    const glm::vec3 halfway{0.5325f, 0.71875f, 0.3f};
    requireNearVec3(tip.position, halfway, 1e-4f, "Wrong live midpoint at 125 ms");
    requireNearVec3(glm::vec3(tip.color), previous, 1e-4f, "Lost previous tip during fade");
    require(resumed.step(edited, .0625) && !resumed.pendingCut(), "First moving frame failed after reload");
    requireNearVec3(newTip.position, tip.position, 1e-6f, "Reload drifted on the first moving frame");
    requireNearVec3(glm::vec3(newTip.color), previous, 1e-6f, "First moving frame lost the previous tip");

    // Interrupt at the midpoint. The second fade starts from the visible blend.
    require(player.selectClip(0, 0.25f) && player.step(scene, 0), "Reverse switch failed");
    requireNearVec3(tip.position, halfway, 1e-4f, "Interrupted fade jumped");
    const auto revision = edited.deform.revision;
    requireThrows([&] { resumed.attachActor(edited, incoming, {}, &player); }, "Interrupted blend was resumed");
    require(edited.deform.revision == revision && resumed.clipName() == "lift" && resumed.time() == .125,
            "Rejected reload changed the destination");
    require(player.setPlaying(false) && player.step(scene, 0.5) && player.time() == 0,
            "Paused fade consumed playback time");
    requireNearVec3(tip.position, halfway, 1e-4f, "Paused blend moved");
    require(player.setPlaying(true) && player.step(scene, 0.125), "Resume interrupted fade failed");
    requireNearVec3(tip.position, {0.45375f, 0.691875f, 0.3f}, 1e-4f, "Wrong interrupted midpoint");
    requireNearVec3(glm::vec3(tip.color), halfway, 1e-4f, "Resume lost previous tip");
    require(player.step(scene, 0.125) && !player.pendingCut(), "Interrupted fade reset history");
    requireNearVec3(tip.position, {0.48f, 0.68f, 0.3f}, 1e-4f, "Failed to reach bend at 250 ms");
}

void testCutAndSeekMotionResetThroughPipeline(const std::filesystem::path& ribbon) {
    raysynapse::render::Scene scene;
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
    raysynapse::render::Scene scene;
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

void testNamedReload(const std::filesystem::path& ribbon) {
    ClipPlayer player;
    requireThrows([&] { (void)player.reloadOptions(); }, "Inactive player accepted named reload");
    auto original = player.loadRig(ribbon, {.speed = .5});
    require(player.seek(.5) && player.setPlaying(false) && player.publish(original), "Cannot pause at 25%");
    const auto keep = player.reloadOptions();
    auto stage = makeStaticTriangleScene();
    auto next = raysynapse::animation::appendActor(stage, ribbon);
    next.rig.clips.front().name = "Bend";
    requireThrows([&] { player.attachActor(stage, next, keep); }, "Case-insensitive match accepted");
    next.rig.clips.front().name = "bend";
    next.rig.clips.push_back(next.rig.clips.front());
    requireThrows([&] { player.attachActor(stage, next, keep); }, "Ambiguous replacement accepted");
    require(!player.playing() && player.time() == .5 && player.clipName() == "bend" && player.matches(original),
            "Rejected action replaced the working playback");

    // Plain reload accepts index zero even when names do not identify a unique source.
    for (const char* name : {"bend", "", "  "}) {
        auto copy = stage;
        auto actor = next;
        actor.rig.clips[0].name = name;
        ClipPlayer plain;
        plain.attachActor(copy, std::move(actor));
        require(plain.playing() && plain.clipIndex() == 0 && plain.time() == 0, "Plain reload changed");
        requireThrows([&] { (void)plain.reloadOptions(); }, "Ambiguous or blank source action accepted");
    }

    next.rig.clips[0].name = "other";
    auto& longer = next.rig.clips[1];
    longer.duration *= 2;
    for (auto& track : longer.tracks)
        for (auto& t : track.times) t *= 2;
    player.attachActor(stage, std::move(next), {}, &player);
    require(player.clipIndex() == 1 && player.clipName() == "bend" && !player.playing() && player.time() == 1,
            "Named reload lost phase, name or pause");
    requireNearVec3(stage.vertices.back().position, original.vertices.back().position, 1e-5f,
                    "Retimed action did not publish the same first pose");
    require(player.setPlaying(true), "Cannot resume reloaded clip");
    auto restored = player.loadRig(ribbon, {}, &player);
    require(player.playing() && player.time() == .5 && player.speed() == .5 &&
                player.step(restored, .25) && player.time() == .625,
            "Playing action did not resume after reload");
}

void testRestOnlyAndPackedLimits(const std::filesystem::path& ribbon) {
    raysynapse::render::Scene scene;
    auto actor = raysynapse::animation::appendActor(scene, ribbon);
    actor.rig.clips.clear();
    actor.rig.vertices[0].color.w = 0.5f;
    ClipPlayer player;
    requireThrows([&] { player.attachActor(scene, actor, {.initialClipName = "bend"}); },
                  "Rest-only actor accepted a named clip");
    requireThrows([&] { player.attachActor(scene, actor, {.packedMotion = true}); },
                  "Initial motion packing silently dropped alpha");
    player.attachActor(scene, std::move(actor));
    requireThrows([&] { (void)player.reloadOptions(); }, "Rest-only actor accepted named reload");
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
    using namespace raysynapse::render;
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
    auto actor = raysynapse::animation::appendActor(invalid, ribbon);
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
    (void)raysynapse::render::bindMaterials(scene);

    const auto bounds = ClipPlayer::sceneBounds(scene);
    raysynapse::render::Renderer<> renderer(scene);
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
                return track.channel == raysynapse::animation::Channel::weight &&
                       track.interpolation == raysynapse::animation::Interpolation::cubic;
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

void testMotionBoundsContainmentAndNoSideEffects(const std::filesystem::path& ribbon) {
    using namespace raysynapse::animation;
    raysynapse::render::Scene scene;
    scene.nodes.push_back({"Panel"});
    scene.materials.push_back({"Leather"});
    scene.draws.push_back({0, 0, 0, 6, {-.31f, -.2f, 0}, {.31f, .2f, 0}});
    for (glm::vec2 p : {glm::vec2{-.31f, -.2f}, {.31f, -.2f}, {.31f, .2f}, {-.31f, .2f}})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4{1}});
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.updateWorld();
    model_viewer::SceneEffects dust;
    dust.prepare(scene, {0, 0, 0}, {0, .5f, 1});
    const size_t dustEnd = scene.vertices.size();

    auto actor = appendActor(scene, ribbon);
    require(!actor.rig.bones.empty() && !actor.rig.morphs.empty(), "Ribbon fixture missing bones or morphs");
    const uint32_t tip = static_cast<uint32_t>(actor.rig.bones.size() - 1u);
    const glm::vec3 restT = actor.rig.bones[tip].rest.translation, peakDelta{2.4f, 0.6f, 0.0f};
    actor.rig.clips = {{.name = "pulse", .duration = 1.0f, .tracks = {{
        .channel = Channel::translation, .target = tip, .interpolation = Interpolation::linear,
        .times = {0.0f, 0.125f, 0.25f},
        .values = {glm::vec4(restT, 0.0f), glm::vec4(restT + peakDelta, 0.0f), glm::vec4(restT, 0.0f)},
    }}}};
    for (int i = 1; i < 8; ++i)
        actor.rig.clips.push_back({.name = "idle" + std::to_string(i), .duration = 1.0f});
    const glm::quat tipRot = glm::angleAxis(2.2f, glm::normalize(glm::vec3(1.0f, 0.0f, 0.5f)));
    actor.rig.clips.push_back({.name = "extreme", .duration = 1.0f, .tracks = {
        {.channel = Channel::translation, .target = tip, .interpolation = Interpolation::linear,
         .times = {0.0f, 0.5f, 1.0f},
         .values = {glm::vec4(restT, 0.0f), glm::vec4(restT + glm::vec3(-1.8f, -0.4f, -1.5f), 0.0f),
                    glm::vec4(restT, 0.0f)}},
        {.channel = Channel::weight, .target = 0u, .interpolation = Interpolation::cubic, .times = {0.0f, 1.0f},
         .values = {glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(40.0f, 0.0f, 0.0f, 0.0f),
                    glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)}},
        {.channel = Channel::rotation, .target = tip, .interpolation = Interpolation::linear,
         .times = {0.0f, 1.0f}, .values = {{0.0f, 0.0f, 0.0f, 1.0f}, {tipRot.x, tipRot.y, tipRot.z, tipRot.w}}},
    }});
    scene.nodes[actor.node].local =
        glm::rotate(glm::translate(glm::mat4(1.0f), {3.0f, -1.5f, 2.0f}), 0.6f, glm::vec3(0.0f, 1.0f, 0.0f));

    ClipPlayer player;
    player.attachActor(scene, std::move(actor), {.loop = true, .autoplay = false, .prefix = dust.range()});
    const auto beforeVerts = scene.vertices;
    const auto beforeIndices = scene.indices;
    const uint64_t beforeRev = scene.deform.revision;
    const bool wasCut = player.pendingCut();
    const auto bounds = model_viewer::motionBounds(std::as_const(player), std::as_const(scene));
    require(model_viewer::isFiniteVec3(bounds.minimum) && model_viewer::isFiniteVec3(bounds.maximum) &&
                model_viewer::isFiniteVec3(bounds.center) && std::isfinite(bounds.radius) &&
                bounds.radius >= model_viewer::kMinRadius && bounds.minimum.x <= bounds.maximum.x &&
                bounds.minimum.y <= bounds.maximum.y && bounds.minimum.z <= bounds.maximum.z,
            "motionBounds returned invalid bounds");
    require(player.active() && !player.playing() && player.looping() && player.clipIndex() == 0 &&
                player.time() == 0.0 && player.pendingCut() == wasCut && scene.deform.revision == beforeRev &&
                scene.indices == beforeIndices &&
                !std::memcmp(scene.vertices.data(), beforeVerts.data(),
                             beforeVerts.size() * sizeof(raysynapse::render::Vertex)),
            "motionBounds had side effects on player, scene, dust or revision");

    const auto& attached = *player.actor();
    const glm::mat4& world = scene.nodes[attached.node].world;
    auto requireContained = [&](const char* message) {
        for (size_t i = 0; i < attached.rig.vertices.size(); ++i) {
            const glm::vec3 p =
                glm::vec3(world * glm::vec4(scene.vertices[attached.firstVertex + i].position, 1.0f));
            require(model_viewer::isFiniteVec3(p) &&
                        p.x >= bounds.minimum.x - 1e-5f && p.x <= bounds.maximum.x + 1e-5f &&
                        p.y >= bounds.minimum.y - 1e-5f && p.y <= bounds.maximum.y + 1e-5f &&
                        p.z >= bounds.minimum.z - 1e-5f && p.z <= bounds.maximum.z + 1e-5f,
                    message);
        }
    };
    requireContained("Rest pose escaped motionBounds");

    // Pulse peak: preserve 0.1 mm / 0.5 deg peak gate and verify containment in fixed motionBounds.
    require(player.scrubNormalized(0.125) && player.publish(scene), "Peak scrub/publish failed");
    const glm::mat3 worldBasis(world);
    const float cosGate = std::cos(glm::radians(0.5f));
    glm::vec3 expLo(std::numeric_limits<float>::infinity()), expHi(-std::numeric_limits<float>::infinity());
    for (size_t i = 0; i < attached.rig.vertices.size(); ++i) {
        const auto& rest = attached.rig.vertices[i];
        const auto& live = scene.vertices[attached.firstVertex + i];
        const glm::vec3 expPos = rest.position + (rest.position.y > 0.0f ? peakDelta : glm::vec3(0.0f));
        const glm::vec3 expNorm = glm::normalize(rest.normal);
        expLo = glm::min(expLo, expPos);
        expHi = glm::max(expHi, expPos);
        requireNearVec3(live.position, expPos, 1e-4f, "Peak local position exceeded 0.1 mm gate");
        requireNearVec3(glm::vec3(world * glm::vec4(live.position, 1.0f)),
                        glm::vec3(world * glm::vec4(expPos, 1.0f)), 1e-4f, "Peak world position exceeded 0.1 mm gate");
        require(std::abs(glm::length(live.normal) - 1.0f) < 1e-4f && glm::dot(live.normal, expNorm) >= cosGate &&
                    glm::dot(glm::normalize(worldBasis * live.normal), glm::normalize(worldBasis * expNorm)) >= cosGate,
                "Peak normal exceeded 0.5 deg gate");
    }
    requireNearVec3(player.actorLocalMinimum(), expLo, 1e-4f, "Peak actor local min mismatch");
    requireNearVec3(player.actorLocalMaximum(), expHi, 1e-4f, "Peak actor local max mismatch");
    requireContained("Pulse peak escaped motionBounds");

    // Ninth clip: different extreme, cubic Hermite morph overshoot between keys, and linear tip rotation.
    require(player.selectClip(8), "Ninth clip select failed");
    for (const double t : {0.0, 0.2, 1.0 / 3.0, 0.5, 0.75, 0.9999}) {
        require(player.scrubNormalized(t) && player.publish(scene), "Ninth clip scrub failed");
        if (std::abs(t - 1.0 / 3.0) < 1e-9)
            require(player.player().weights()[0] > 5.0f, "Expected cubic Hermite morph interior overshoot");
        requireContained("Ninth clip pose escaped motionBounds");
    }

    // Crossfade pulse -> ninth clip and verify dust prefix stays intact.
    require(player.selectClip(0, 0.0f) && player.scrubNormalized(0.125) && player.publish(scene) &&
                player.setPlaying(true) && player.selectClip(8, 0.5f),
            "Crossfade setup failed");
    for (int s = 0; s < 10; ++s) {
        require(player.step(scene, 0.05), "Crossfade step failed");
        requireContained("Crossfade pose escaped motionBounds");
    }
    require(!std::memcmp(scene.vertices.data(), beforeVerts.data(), dustEnd * sizeof(raysynapse::render::Vertex)),
            "Dust vertices corrupted during motionBounds test");
    dust.update(scene, {0, 0, 3}, {0, 0, -1}, 0.5f);
}

void testClipBoundsArithmetic() {
    using namespace raysynapse::animation;
    auto check = [](const Rig& rig, const char* message) {
        const auto bounds = clipBounds(rig);
        Player player;
        auto vertices = rig.vertices;
        require(bounds && player.bind(rig) && player.play(0, false) && player.seek(1) &&
                    player.skin(vertices),
                "Failed to evaluate the final one-shot key");
        const auto p = vertices.front().position;
        require(glm::all(glm::greaterThanEqual(p, bounds->minimum)) &&
                    glm::all(glm::lessThanEqual(p, bounds->maximum)), message);
    };

    Rig rig;
    rig.bones.resize(1);
    rig.bindings.resize(1);
    rig.vertices.push_back({{1000, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)});
    rig.influences.push_back({{0, UINT32_MAX}, {1.0f}});
    rig.clips.push_back({.name = "end", .duration = 1.0f});
    auto& tracks = rig.clips.front().tracks;
    tracks.push_back({Channel::translation, 0, Interpolation::step, {0, 1}, {{0, 0, 0, 0}, {100, 0, 0, 0}}});
    rig.bindings[0].inverseBind[0].w = 5e-6f;
    check(rig, "Joint translation lost the inverse bind's homogeneous component");

    rig.vertices[0].position.x = 1e8f;
    rig.bindings[0].inverseBind = glm::translate(glm::mat4(1), {-1e8f, 0, 0});
    tracks[0].values[1].x = 5;
    check(rig, "Bounds missed cancellation in the float skin palette");

    tracks.clear();
    rig.vertices[0].position.x = 1;
    rig.bindings[0].inverseBind = glm::mat4(1);
    for (uint32_t i = 0; i < 96; ++i) {
        rig.morphs.push_back({.name = "lift", .deltas = {{0, {.001f, 0, 0}}}});
        tracks.push_back({Channel::weight, i, Interpolation::step, {0, 1}, {{0, 0, 0, 0}, {1, 0, 0, 0}}});
    }
    check(rig, "Sequential float morph additions escaped the clip bounds");

    tracks.clear();
    rig.morphs.clear();
    rig.vertices[0].position = {0, 0, 1};
    rig.bones.resize(16);
    rig.bindings[0].bone = 15;
    for (uint32_t i = 0; i < 16; ++i) {
        rig.bones[i].parent = static_cast<int>(i) - 1;
        tracks.push_back({Channel::rotation, i, Interpolation::step, {0, 1},
                          {{0, 0, 0, 1}, {.70710677f, .70710677f, 0, 0}}});
    }
    check(rig, "Accumulated joint rotation rounding escaped the clip bounds");
}

void testSurfaceFrames(const std::filesystem::path& ribbon) {
    // Split the ribbon into two interleaved index ranges in actor-local space.
    using namespace raysynapse;
    auto setup = [&](bool shared) {
        auto scene = makeStaticTriangleScene();
        auto actor = animation::appendActor(scene, ribbon);
        const auto first = actor.firstVertex;
        auto& draw = scene.draws[actor.firstDraw];
        const auto start = draw.firstIndex;
        const uint32_t ids[] = {0, 1, 4, 2, 3, shared ? 4u : 5u};
        for (size_t i = 0; i < 6; ++i)
            scene.indices[start + i] = first + ids[i];
        draw.indexCount = 3;
        auto second = draw;
        second.firstIndex += 3;
        scene.draws.push_back(second);
        ++actor.drawCount;
        return std::pair(std::move(scene), std::move(actor));
    };
    ClipPlayer p;
    auto [scene, actor] = setup(false);
    const auto first = actor.firstVertex;
    const auto before = scene.vertices;
    for (auto& vertex : actor.rig.vertices)
        vertex.normal = {0, 1, 0};
    p.attachActor(scene, std::move(actor), {.surfaceDraw = 0});
    require(p.surfaceSpan() == 5 && p.step(scene, 1. / 60.), "Surface publish");
    for (auto v : {0, 1, 4})
        requireNearVec3(scene.vertices[first + v].normal, {0, 0, 1}, 1e-5f, "Wrong surface normal");
    for (auto v : {2, 3, 5})
        requireNearVec3(scene.vertices[first + v].normal, {0, 1, 0}, 1e-5f, "Unselected normal changed");
    require(std::memcmp(before.data(), scene.vertices.data(), sizeof(render::Vertex) * first) == 0,
            "Surface modified static prefix");
    const auto old = p.actor();
    auto [badScene, badActor] = setup(true);
    const auto revision = badScene.deform.revision;
    requireThrows([&] { p.attachActor(badScene, std::move(badActor), {.surfaceDraw = 0}); },
                  "Surface leaked across draws");
    require(old == p.actor() && badScene.deform.revision == revision && p.step(scene, 1. / 60.),
            "Failed surface load corrupted active state");
    auto [other, index] = setup(false);
    requireThrows([&] { p.attachActor(other, std::move(index), {.surfaceDraw = 2}); }, "Missing surface draw");
    p.clear();
    require(p.surfaceSpan() == 0, "Surface leaked after clear");
}

void testMovingStamp(const std::filesystem::path& ribbon) {
    auto scene = makeStaticTriangleScene();
    ClipPlayer player;
    model_viewer::RigStamp ink{
        raysynapse::render::fx::DecalBox::fromNormal({0, .32f, .3f}, {0, 0, 1}, {.11f, .09f, .02f}),
        .001f, {.5f, .05f, .03f}, .4f};
    requireThrows([&] { player.attachRig(scene, ribbon, {.stamp = ink}); },
                  "Stamp without receiver accepted");
    player.attachRig(scene, ribbon, {.packedMotion = true, .surfaceDraw = 0, .stamp = ink});
    const auto& mark = scene.draws.back();
    const auto first = player.actor()->firstVertex + player.actor()->rig.vertices.size();
    require(scene.draws.size() == 3 && first < scene.vertices.size() &&
                mark.node == player.actor()->node && scene.materials.at(mark.material).roughness == ink.roughness,
            "Stamp draw or receiver lost");
    const auto rest = scene.vertices;
    const auto revision = scene.deform.revision;
    require(player.step(scene, 1.) && scene.deform.revision == revision + 1,
            "Stamp must share the actor upload");
    // The upper ribbon panel stretches linearly from its fixed centre seam
    // to the translated and morphed tip. The old projection box stays behind.
    for (auto i = first; i < rest.size(); ++i) {
        const auto& v = scene.vertices[i];
        const auto p = rest[i].position;
        requireNearVec3(v.position, p + glm::vec3(.84f, .12f, 0) * (p.y / .65f), 1e-5f,
                        "Stamp drifted across a deformed triangle");
        requireNear(v.position.z, .301f, 1e-5f, "Stamp lift changed");
        require(v.uv == rest[i].uv && glm::vec3(v.color) == p && v.color.w == 16777215.f,
                "Stamp UVs or packed motion changed");
        require(glm::all(glm::greaterThanEqual(v.position, mark.minimum)) &&
                    glm::all(glm::lessThanEqual(v.position, mark.maximum)),
                "Moving stamp left its draw bounds");
    }
    require(player.seek(.25) && player.publish(scene), "Stamp seek failed");
    for (auto i = first; i < rest.size(); ++i)
        require(glm::vec3(scene.vertices[i].color) == scene.vertices[i].position, "Stamp retained pre-cut motion");
    require(player.setPackedMotion(false) && player.publish(scene) &&
                scene.vertices.back().color == glm::vec4(1), "Stamp tint leaked packed motion");
    const auto held = scene.deform.revision;
    require(player.step(scene, 0.) && scene.deform.revision == held, "Stationary stamp uploaded");
    ink.box.center.y = 5.f;
    requireThrows([&] { (void)player.loadRig(ribbon, {.surfaceDraw = 0, .stamp = ink}); },
                  "Missed stamp accepted");
    require(player.matches(scene) && player.step(scene, .1), "Rejected stamp replaced live rig");
}

void testMotionBoundsRejectsNoActor(const std::filesystem::path& ribbon) {
    auto scene = makeStaticTriangleScene();
    ClipPlayer inactive, detached;
    requireThrows([&] { (void)model_viewer::motionBounds(std::as_const(inactive), std::as_const(scene)); },
                  "Inactive ClipPlayer without actor was accepted by motionBounds");
    detached.attachRig(scene, ribbon);
    require(detached.detach(scene), "Detach before motionBounds rejection test failed");
    requireThrows([&] { (void)model_viewer::motionBounds(std::as_const(detached), std::as_const(scene)); },
                  "Detached ClipPlayer without actor was accepted by motionBounds");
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
    testNamedReload(argv[1]);
    testRestOnlyAndPackedLimits(argv[1]);
    testMixedRanges(argv[1]);
    testSurfaceFrames(argv[1]);
    testMovingStamp(argv[1]);
    testMotionBoundsContainmentAndNoSideEffects(argv[1]);
    testClipBoundsArithmetic();
    testMotionBoundsRejectsNoActor(argv[1]);
    for (int i = 1; i < argc; ++i)
        testDiskRigFile(argv[i]);
    std::cout << "model-viewer-clip-tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "model-viewer-clip-tests failed: " << e.what() << '\n';
    return 1;
}
