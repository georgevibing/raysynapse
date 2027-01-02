#include "optics.hpp"
#include "scene_view.hpp"
#include <raysynapse/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void requireNear(float actual, float expected, float eps, const char* message) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > eps)
        throw std::runtime_error(message);
}

raysynapse::render::Scene makeBoxScene(glm::vec3 offset, glm::vec3 scale, bool addTransparent = false) {
    raysynapse::render::Scene scene;
    scene.nodes.push_back({.name = "Root", .parent = -1, .local = glm::translate(glm::mat4(1.0f), offset)});
    scene.nodes.push_back(
        {.name = "Mesh", .parent = 0, .local = glm::scale(glm::mat4(1.0f), scale)});
    scene.materials.push_back({.name = "Opaque", .blend = false});
    if (addTransparent)
        scene.materials.push_back({.name = "Glass", .blend = true});

    constexpr glm::vec3 corners[8]{
        {-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}, {-0.5f, 0.5f, -0.5f},
        {-0.5f, -0.5f, 0.5f},  {0.5f, -0.5f, 0.5f},  {0.5f, 0.5f, 0.5f},  {-0.5f, 0.5f, 0.5f},
    };
    for (const auto& p : corners) {
        scene.vertices.push_back({
            .position = p,
            .normal = {0.0f, 0.0f, 1.0f},
            .uv = {0.0f, 0.0f},
            .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
            .color = {1.0f, 1.0f, 1.0f, 1.0f},
        });
    }
    scene.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    scene.draws.push_back({
        .node = 1,
        .material = 0,
        .firstIndex = 0,
        .indexCount = static_cast<uint32_t>(scene.indices.size()),
        .minimum = {-0.5f, -0.5f, -0.5f},
        .maximum = {0.5f, 0.5f, 0.5f},
    });
    if (addTransparent) {
        scene.draws.push_back({
            .node = 1,
            .material = 1,
            .firstIndex = 0,
            .indexCount = 6u,
            .minimum = {-0.5f, -0.5f, -0.5f},
            .maximum = {0.5f, 0.5f, 0.5f},
        });
    }
    scene.updateWorld();
    return scene;
}

void testOpticsMathAndLimits() {
    using namespace model_viewer;

    // Default optics match 42-degree vertical FOV on a 24mm sensor: focal = 24 / (2 * tan(21 deg)).
    const OpticsSettings defaults{};
    const float expectedDefaultFocal =
        24.0f / (2.0f * std::tan(21.0f * std::numbers::pi_v<float> / 180.0f));
    requireNear(defaults.sensorHeightMm, 24.0f, 1e-6f, "Default sensor height must be 24mm");
    requireNear(defaults.focalMm, expectedDefaultFocal, 1e-5f,
                "Default focal length must equal 24 / (2 * tan(21 deg))");
    requireNear(verticalFovRad(defaults), kDefaultFovY, 1e-5f,
                "Default OpticsSettings must match 42-degree default vertical FOV");

    // Feed the lens through the runtime math path used by the players.
    // 2*atan(12/float32(31.26)) = 0.7330611583473721 before the final rounding.
    volatile float inputFocal = 31.26f;
    const OpticsSettings staged{inputFocal, 24.0f, 0.0f};
    require(verticalFovRad(staged) == 0x1.7753cap-1f, "Staged lens projection rounded early");
    require(verticalFovRad(defaults) == 0x1.7750ccp-1f, "Default Studio lens projection rounded early");

    // Physical thin-lens vertical FOV: 2 * atan(sensorHeight / (2 * focal)).
    const OpticsSettings lens50{50.0f, 24.0f, 0.0f};
    const float expected50 = 2.0f * std::atan(24.0f / 100.0f);
    requireNear(verticalFovRad(lens50), expected50, 1e-5f, "50mm on 24mm sensor FOV mismatch");

    const OpticsSettings lens24{24.0f, 24.0f, 0.0f};
    requireNear(verticalFovRad(lens24), 2.0f * std::atan(0.5f), 1e-5f, "24mm on 24mm sensor FOV mismatch");

    const OpticsSettings lens200{200.0f, 24.0f, 0.0f};
    requireNear(verticalFovRad(lens200), 2.0f * std::atan(12.0f / 200.0f), 1e-5f,
                "200mm on 24mm sensor FOV mismatch");
    require(verticalFovRad(lens200) < verticalFovRad(lens50) &&
                verticalFovRad(lens50) < verticalFovRad(lens24),
            "Longer focal length must narrow vertical FOV");

    // Horizontal FOV on 3:2 full-frame (36x24mm) with 50mm lens equals 2 * atan(36 / 100).
    const float fovX50 = horizontalFovRad(verticalFovRad(lens50), 1.5f);
    requireNear(fovX50, 2.0f * std::atan(36.0f / 100.0f), 1e-5f, "50mm full-frame horizontal FOV mismatch");

    // Clamping and non-finite sanitization.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    requireNear(horizontalFovRad(nan, 1.0f), kDefaultPhysicalFovY, 1e-5f,
                "NaN fovY in horizontalFovRad must fall back to default 42-degree FOV");
    requireNear(horizontalFovRad(0.0f, 1.0f), kMinPhysicalFovY, 1e-5f,
                "Low fovY in horizontalFovRad must clamp to kMinPhysicalFovY");
    requireNear(horizontalFovRad(10.0f, 1.0f), kMaxPhysicalFovY, 1e-5f,
                "High fovY in horizontalFovRad must clamp to kMaxPhysicalFovY");
    const auto clampedLow = sanitizeOptics(0.1f, -5.0f, -99.0f);
    requireNear(clampedLow.focalMm, kMinFocalMm, 1e-5f, "Low focal length clamp failed");
    requireNear(clampedLow.sensorHeightMm, kMinSensorHeightMm, 1e-5f, "Low sensor height clamp failed");
    requireNear(clampedLow.exposureEV, kMinExposureEV, 1e-5f, "Low exposure EV clamp failed");

    const auto clampedHigh = sanitizeOptics(5000.0f, 999.0f, 42.0f);
    requireNear(clampedHigh.focalMm, kMaxFocalMm, 1e-5f, "High focal length clamp failed");
    requireNear(clampedHigh.sensorHeightMm, kMaxSensorHeightMm, 1e-5f, "High sensor height clamp failed");
    requireNear(clampedHigh.exposureEV, kMaxExposureEV, 1e-5f, "High exposure EV clamp failed");

    const auto nonFinite = sanitizeOptics(nan, inf, -inf);
    require(nonFinite == OpticsSettings{}, "Non-finite optics must fall back to defaults");

    // Extreme sensor/focal ratios clamp FOV strictly inside safe (0, pi) bounds.
    const float ultraNarrow = verticalFovRad({kMaxFocalMm, kMinSensorHeightMm, 0.0f});
    const float ultraWide = verticalFovRad({kMinFocalMm, kMaxSensorHeightMm, 0.0f});
    requireNear(ultraNarrow, kMinPhysicalFovY, 1e-5f, "Minimum physical FOV clamp failed");
    requireNear(ultraWide, kMaxPhysicalFovY, 1e-5f, "Maximum physical FOV clamp failed");

    // EV stop compensation.
    requireNear(exposureGain(1.0f, 0.0f), 1.0f, 1e-6f, "0 EV must be identity");
    requireNear(exposureGain(1.0f, 1.0f), 2.0f, 1e-6f, "+1 EV must double gain");
    requireNear(exposureGain(1.0f, -1.0f), 0.5f, 1e-6f, "-1 EV must halve gain");
    requireNear(exposureGain(1.5f, 2.0f), 6.0f, 1e-5f, "+2 EV with 1.5 base gain mismatch");
    requireNear(exposureGain(1.0f, -3.0f), 0.125f, 1e-6f, "-3 EV gain mismatch");
    require(exposureGain(1.0f, 50.0f) == std::exp2(kMaxExposureEV), "Exposure gain must clamp extreme EV");
    require(exposureGain(1.0f, nan) == 1.0f, "NaN EV must fall back to 0 EV");
    require(exposureGain(-2.0f, 1.0f) == 2.0f, "Non-positive base exposure must fall back to 1.0");
}

void testFinishSanitizationAndApply() {
    using namespace model_viewer;

    static_assert(kMinTemperature == -1.0f && kMaxTemperature == 1.0f);
    static_assert(kMinContrast == 0.5f && kMaxContrast == 2.0f);
    static_assert(kMinSaturation == 0.0f && kMaxSaturation == 2.0f);
    static_assert(kMinBloom == 0.0f && kMaxBloom == 1.0f);
    static_assert(kMinFinishDebug == 0 && kMaxFinishDebug == 7);
    static_assert(cycleFinishDebug(5, false) == kShadedNormalDebug);
    static_assert(cycleFinishDebug(kShadedNormalDebug, false) == kAlbedoMipDebug);
    static_assert(cycleFinishDebug(kAlbedoMipDebug, false) == 0);
    static_assert(cycleFinishDebug(0, true) == kAlbedoMipDebug);
    static_assert(cycleFinishDebug(kAlbedoMipDebug, true) == kShadedNormalDebug);
    static_assert(usesTemporalSampling(true, 5) && !usesTemporalSampling(true, kShadedNormalDebug) &&
                  !usesTemporalSampling(true, kAlbedoMipDebug) && usesTemporalSampling(true, 0) &&
                  !usesTemporalSampling(false, 0));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto clampedLow = sanitizeFinish(false, -5.0f, 0.1f, -1.0f, -0.5f, -3);
    require(!clampedLow.filmic, "Filmic flag lost");
    requireNear(clampedLow.temperature, -1.0f, 1e-6f, "Temperature low clamp failed");
    requireNear(clampedLow.contrast, 0.5f, 1e-6f, "Contrast low clamp failed");
    requireNear(clampedLow.saturation, 0.0f, 1e-6f, "Saturation low clamp failed");
    requireNear(clampedLow.bloom, 0.0f, 1e-6f, "Bloom low clamp failed");
    require(clampedLow.debug == 0, "Debug low clamp failed");

    const auto clampedHigh = sanitizeFinish(true, 5.0f, 3.5f, 3.5f, 2.5f, 99);
    require(clampedHigh.filmic, "Filmic true flag lost");
    requireNear(clampedHigh.temperature, 1.0f, 1e-6f, "Temperature high clamp failed");
    requireNear(clampedHigh.contrast, 2.0f, 1e-6f, "Contrast high clamp failed");
    requireNear(clampedHigh.saturation, 2.0f, 1e-6f, "Saturation high clamp failed");
    requireNear(clampedHigh.bloom, 1.0f, 1e-6f, "Bloom high clamp failed");
    require(clampedHigh.debug == kAlbedoMipDebug, "Debug high clamp failed");

    const auto fallback = sanitizeFinish(true, nan, nan, nan, nan, 5);
    require(fallback.filmic && fallback.temperature == 0.0f && fallback.contrast == 1.0f &&
                fallback.saturation == 1.0f && fallback.bloom == 0.0f && fallback.debug == 5,
            "Finish non-finite fallback failed");

    // Verify applyStudioFinish requires Effects::finish with assignable fields (no silent fallback).
    struct MockFinish {
        bool filmic = false;
        float temperature = 0.0f;
        float contrast = 1.0f;
        float saturation = 1.0f;
        float bloom = 0.0f;
        int debug = 0;
    };
    struct MockEffectsWithFinish {
        MockFinish finish;
    };
    struct MockEffectsWithoutFinish {
        float feedback = 0.0f;
    };
    static_assert(StudioFinishEffects<MockEffectsWithFinish>,
                  "MockEffectsWithFinish must satisfy StudioFinishEffects");
    static_assert(!StudioFinishEffects<MockEffectsWithoutFinish>,
                  "Effects without finish must not satisfy StudioFinishEffects");
    constexpr auto acceptsFinish = []<class E>() constexpr {
        return requires(E& e, const FinishSettings& f) { applyStudioFinish(e, f, true); };
    };
    static_assert(!acceptsFinish.operator()<MockEffectsWithoutFinish>(),
        "applyStudioFinish must not silently accept Effects without finish");

    const FinishSettings custom{true, 0.25f, 1.15f, 0.85f, 0.35f, 2};
    MockEffectsWithFinish withFinish;
    applyStudioFinish(withFinish, custom, false);
    require(!withFinish.finish.filmic && withFinish.finish.temperature == 0.0f && withFinish.finish.debug == 0,
            "applyStudioFinish modified Effects::finish when disabled");

    applyStudioFinish(withFinish, custom, true);
    require(withFinish.finish.filmic == custom.filmic && withFinish.finish.temperature == custom.temperature &&
                withFinish.finish.contrast == custom.contrast &&
                withFinish.finish.saturation == custom.saturation && withFinish.finish.bloom == custom.bloom &&
                withFinish.finish.debug == custom.debug,
            "applyStudioFinish did not copy all finish fields when enabled");

    // Out-of-range FinishSettings passed directly to applyStudioFinish must degrade consistently.
    const FinishSettings rawOutOfRange{true, 9.0f, 0.1f, 9.0f, 4.0f, 12};
    applyStudioFinish(withFinish, rawOutOfRange, true);
    requireNear(withFinish.finish.temperature, 1.0f, 1e-6f, "applyStudioFinish did not clamp temperature");
    requireNear(withFinish.finish.contrast, 0.5f, 1e-6f, "applyStudioFinish did not clamp contrast");
    requireNear(withFinish.finish.saturation, 2.0f, 1e-6f, "applyStudioFinish did not clamp saturation");
    requireNear(withFinish.finish.bloom, 1.0f, 1e-6f, "applyStudioFinish did not clamp bloom");
    require(withFinish.finish.debug == kAlbedoMipDebug, "applyStudioFinish did not clamp debug");
}

void testOpticalAutoFrameAndDrawCounts() {
    using namespace model_viewer;

    const auto scene = makeBoxScene({1.5f, -0.75f, 2.25f}, {2.0f, 3.5f, 5.0f}, true);
    const auto bounds = computeModelBounds(scene);
    const auto counts = computeSceneDrawCounts(scene);
    require(counts.totalDraws == 2u && counts.opaqueDraws == 1u && counts.transparentDraws == 1u &&
                counts.totalTriangles == 6u,
            "computeSceneDrawCounts mismatch");

    // Verify default perspective remains unchanged when studio is off.
    CameraController ctrl;
    const auto defaultNative = ctrl.currentNativePerspective(bounds, 16.0f / 9.0f);
    requireNear(defaultNative.fovY, kDefaultFovY, 1e-6f, "Default native FOV changed");
    const auto defaultWeb =
        ctrl.resolveWebPerspective(bounds, 16.0f / 9.0f, kDefaultYaw, kDefaultPitch, kDefaultZoom);
    requireNear(defaultWeb.fovY, kDefaultFovY, 1e-6f, "Default web FOV changed");

    // Across physical focal lengths and aspect ratios, auto-frame keeps all 8 corners in NDC.
    constexpr float focals[] = {14.0f, 24.0f, 35.0f, 50.0f, 85.0f, 200.0f, 400.0f};
    constexpr float aspects[] = {16.0f / 9.0f, 1.0f, 9.0f / 16.0f};
    raysynapse::render::Renderer<> renderer(scene);

    for (float aspect : aspects) {
        float prevDist = 0.0f;
        for (float focal : focals) {
            const float fovY = verticalFovRad({focal, kDefaultSensorHeightMm, 0.0f});
            const auto cam = ctrl.currentNativePerspective(bounds, aspect, fovY);
            requireNear(cam.fovY, fovY, 1e-6f, "Optical perspective FOV mismatch");

            const float dist = glm::length(cam.eye - bounds.center);
            require(dist > prevDist, "Longer focal length must increase auto-frame distance");
            prevDist = dist;

            const glm::mat4 vp = cam.projection() * cam.view();
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 corner{
                    (c & 1) ? bounds.maximum.x : bounds.minimum.x,
                    (c & 2) ? bounds.maximum.y : bounds.minimum.y,
                    (c & 4) ? bounds.maximum.z : bounds.minimum.z,
                };
                const glm::vec4 clip = vp * glm::vec4(corner, 1.0f);
                require(clip.w > 0.0f, "Optical auto-frame corner fell behind camera");
                const glm::vec3 ndc = glm::vec3(clip) / clip.w;
                require(std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f && ndc.z >= 0.0f &&
                            ndc.z <= 1.0f,
                        "Optical auto-frame corner clipped outside frustum");
            }

            const auto& packet = renderer.prepare({
                .camera = cam,
                .width = 640u,
                .height = static_cast<unsigned>(std::llround(640.0f / aspect)),
                .sampling = raysynapse::render::Sampling::temporal,
                .jitter = true,
                .cut = true,
            });
            require(!packet.opaque.empty() && !packet.transparent.empty(),
                    "Optical auto-frame model was culled by Renderer");
        }
    }

    // Out-of-range and non-finite perspective inputs degrade to valid Renderer views.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto safeFromNan =
        ctrl.resolveWebPerspective(bounds, nan, nan, nan, nan, nan);
    requireNear(safeFromNan.fovY, kDefaultFovY, 1e-6f, "NaN fovY must degrade to kDefaultFovY");
    requireNear(safeFromNan.aspect, 1.0f, 1e-6f, "NaN aspect must degrade to 1.0");
    const auto safeFromLow =
        ctrl.resolveWebPerspective(bounds, -2.0f, 0.0f, 0.0f, -5.0f, -1.0f);
    requireNear(safeFromLow.fovY, kMinPhysicalFovY, 1e-6f, "Low fovY must clamp to kMinPhysicalFovY");
    const auto& safePkt = renderer.prepare({
        .camera = safeFromLow,
        .width = 640u,
        .height = 640u,
        .sampling = raysynapse::render::Sampling::single,
        .jitter = false,
    });
    require(!safePkt.opaque.empty(), "Degraded perspective must remain valid for Renderer");
}

void testTemporalCutsAndRendererJitter() {
    using namespace model_viewer;

    TemporalCutDetector detector;
    const TemporalFrameKey base{
        .width = 1280u,
        .height = 720u,
        .eye = {0.0f, 0.0f, 4.0f},
        .forward = {0.0f, 0.0f, -1.0f},
        .fovY = verticalFovRad({50.0f, 24.0f, 0.0f}),
        .lightAzimuth = 0.68f,
        .flying = false,
        .studio = true,
    };

    // First frame cuts; identical subsequent frame accumulates.
    require(detector.shouldCut(base, 1.0f), "Initial frame must cut");
    detector.commit(base);
    require(!detector.shouldCut(base, 1.0f), "Identical frame must not cut");

    // Smooth small orbit step with fixed light accumulates.
    TemporalFrameKey smooth = base;
    smooth.eye = {0.05f, 0.0f, 3.99f};
    smooth.forward = glm::normalize(glm::vec3{-0.012f, 0.0f, -1.0f});
    require(!detector.shouldCut(smooth, 1.0f), "Small smooth motion with fixed light must not cut");

    // Large translation relative to model radius cuts on both tiny and huge models.
    TemporalFrameKey jump = base;
    jump.eye.x += 0.5f;
    require(detector.shouldCut(jump, 1.0f), "Large translation jump must cut");

    TemporalFrameKey tinyJump = base;
    tinyJump.eye.x += 0.01f; // > 0.35 * 0.01 = 0.0035
    require(detector.shouldCut(tinyJump, 0.01f), "Scale-relative jump on tiny model must cut");
    require(!detector.shouldCut(tinyJump, 500.0f), "Tiny step on huge model must not cut");

    // Rotation jump cuts.
    TemporalFrameKey turn = base;
    turn.forward = glm::normalize(glm::vec3{0.6f, 0.0f, -0.8f}); // dot = 0.8 < 0.94
    require(detector.shouldCut(turn, 1.0f), "Large camera rotation jump must cut");

    // FOV change cuts.
    TemporalFrameKey zoomLens = base;
    zoomLens.fovY = verticalFovRad({85.0f, 24.0f, 0.0f});
    require(detector.shouldCut(zoomLens, 1.0f), "Optical FOV change must cut");

    // Resize cuts.
    TemporalFrameKey resized = base;
    resized.width = 1440u;
    require(detector.shouldCut(resized, 1.0f), "Viewport resize must cut");

    // Flight mode toggle cuts.
    TemporalFrameKey flight = base;
    flight.flying = true;
    require(detector.shouldCut(flight, 1.0f), "Flight toggle must cut");

    // Studio toggle cuts.
    TemporalFrameKey studioOff = base;
    studioOff.studio = false;
    require(detector.shouldCut(studioOff, 1.0f), "Studio toggle must cut");

    // Moving lights must cut (no shadow or specular smearing), including across +/-pi wrap.
    TemporalFrameKey movedLight = base;
    movedLight.lightAzimuth += 0.005f;
    require(detector.shouldCut(movedLight, 1.0f), "Moving light must invalidate history");

    TemporalFrameKey nearSeam = base;
    nearSeam.lightAzimuth = std::numbers::pi_v<float> - 0.001f;
    detector.commit(nearSeam);
    TemporalFrameKey acrossSeam = nearSeam;
    acrossSeam.lightAzimuth = -std::numbers::pi_v<float> + 0.001f;
    require(detector.shouldCut(acrossSeam, 1.0f), "Moving light across pi seam must invalidate history");

    // Explicit invalidation (control change / resetHistory).
    detector.commit(base);
    require(!detector.shouldCut(base, 1.0f), "Steady frame after commit must not cut");
    detector.invalidate();
    require(detector.shouldCut(base, 1.0f), "invalidate() must force cut on next frame");

    // Verify Renderer temporal jitter vs disabled single-sample path.
    const auto scene = makeBoxScene({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    const auto bounds = computeModelBounds(scene);
    CameraController ctrl;
    const auto cam = ctrl.currentNativePerspective(bounds, 16.0f / 9.0f, base.fovY);
    raysynapse::render::Renderer<> renderer(scene);

    // Disabled (studio off): single-sample, no jitter, sample stays 0.
    const auto& singlePkt = renderer.prepare({
        .camera = cam,
        .width = 640u,
        .height = 360u,
        .sampling = raysynapse::render::Sampling::single,
        .jitter = false,
        .cut = false,
    });
    require(singlePkt.view.sample == 0u && singlePkt.view.jitter.x == 0.0f && singlePkt.view.jitter.y == 0.0f,
            "Disabled single-sample mode must not apply temporal jitter");

    // Studio on: temporal sampling advances Halton samples and resets on cut.
    // Renderer::prepare returns a borrowed reference to its internal packet, so copy before the next draw.
    const auto t1View = renderer
                            .prepare({
                                .camera = cam,
                                .width = 640u,
                                .height = 360u,
                                .sampling = raysynapse::render::Sampling::temporal,
                                .jitter = true,
                                .cut = true,
                                .period = kStudioJitterPeriod,
                            })
                            .view;
    require(t1View.reset && t1View.sample == 1u, "First studio temporal frame must reset to sample 1");
    const glm::vec2 h1 = raysynapse::render::haltonJitter(1u);
    requireNear(t1View.jitter.x, -h1.x / 640.0f, 1e-6f, "Sample 1 Halton jitter X mismatch");
    requireNear(t1View.jitter.y, h1.y / 360.0f, 1e-6f, "Sample 1 Halton jitter Y mismatch");
    requireNear(t1View.jitter.z, 0.0f, 1e-6f, "Reset frame jitter delta X must be 0");
    requireNear(t1View.jitter.w, 0.0f, 1e-6f, "Reset frame jitter delta Y must be 0");

    const auto t2View = renderer
                            .prepare({
                                .camera = cam,
                                .width = 640u,
                                .height = 360u,
                                .sampling = raysynapse::render::Sampling::temporal,
                                .jitter = true,
                                .cut = false,
                                .period = kStudioJitterPeriod,
                            })
                            .view;
    require(!t2View.reset && t2View.sample == 2u, "Second steady studio frame must accumulate to sample 2");
    require(t2View.jitter.x != t1View.jitter.x || t2View.jitter.y != t1View.jitter.y,
            "Consecutive studio temporal frames must advance Halton jitter");
    const glm::vec2 h2 = raysynapse::render::haltonJitter(2u);
    requireNear(t2View.jitter.x, -h2.x / 640.0f, 1e-6f, "Sample 2 Halton jitter X mismatch");
    requireNear(t2View.jitter.y, h2.y / 360.0f, 1e-6f, "Sample 2 Halton jitter Y mismatch");
    requireNear(t2View.jitter.z, t2View.jitter.x - t1View.jitter.x, 1e-6f,
                "Sample 2 jitter delta X mismatch");
    requireNear(t2View.jitter.w, t2View.jitter.y - t1View.jitter.y, 1e-6f,
                "Sample 2 jitter delta Y mismatch");

    const auto t3View = renderer
                            .prepare({
                                .camera = cam,
                                .width = 640u,
                                .height = 360u,
                                .sampling = raysynapse::render::Sampling::temporal,
                                .jitter = true,
                                .cut = true,
                                .period = kStudioJitterPeriod,
                            })
                            .view;
    require(t3View.reset && t3View.sample == 1u, "Explicit cut must reset studio sample counter to 1");
    requireNear(t3View.jitter.x, -h1.x / 640.0f, 1e-6f, "Post-cut sample 1 Halton jitter X mismatch");
    requireNear(t3View.jitter.y, h1.y / 360.0f, 1e-6f, "Post-cut sample 1 Halton jitter Y mismatch");

    // Smooth fixed-zoom orbit keeps clip planes bitwise stable so Renderer accumulates without spurious resets.
    {
        raysynapse::render::Renderer<> orbitRenderer(scene);
        TemporalCutDetector orbitDetector;
        CameraController orbitCtrl;
        float firstNear = 0.0f;
        float firstFar = 0.0f;
        for (unsigned i = 0; i < 8u; ++i) {
            const float yaw = kDefaultYaw + static_cast<float>(i) * 0.02f;
            const auto orbitCam =
                orbitCtrl.resolveWebPerspective(bounds, 16.0f / 9.0f, yaw, kDefaultPitch, 1.0f, base.fovY);
            if (i == 0u) {
                firstNear = orbitCam.nearClip;
                firstFar = orbitCam.farClip;
            } else {
                require(orbitCam.nearClip == firstNear && orbitCam.farClip == firstFar,
                        "Fixed-zoom orbit must keep clip planes bitwise constant");
            }
            const TemporalFrameKey key{
                .width = 640u,
                .height = 360u,
                .eye = orbitCam.eye,
                .forward = orbitCam.forward,
                .fovY = orbitCam.fovY,
                .lightAzimuth = kDefaultLightAzimuth,
                .flying = false,
                .studio = true,
            };
            const bool cut = orbitDetector.shouldCut(key, bounds.radius);
            const auto view = orbitRenderer
                                  .prepare({
                                      .camera = orbitCam,
                                      .width = 640u,
                                      .height = 360u,
                                      .sampling = raysynapse::render::Sampling::temporal,
                                      .jitter = true,
                                      .cut = cut,
                                      .period = kStudioJitterPeriod,
                                  })
                                  .view;
            orbitDetector.commit(key);
            require(view.reset == (i == 0u), "Smooth orbit frame must not reset temporal history");
            require(view.sample == i + 1u, "Smooth orbit frame must increment temporal sample");
        }
    }

    // Multi-instance isolation: two Renderers sharing an immutable Scene maintain independent temporal state.
    {
        raysynapse::render::Renderer<> rendererA(scene);
        raysynapse::render::Renderer<> rendererB(scene);
        const raysynapse::render::ViewInput step{
            .camera = cam,
            .width = 640u,
            .height = 360u,
            .sampling = raysynapse::render::Sampling::temporal,
            .jitter = true,
            .cut = false,
            .period = kStudioJitterPeriod,
        };
        const auto a1 = rendererA.prepare(step).view;
        const auto b1 = rendererB.prepare(step).view;
        const auto a2 = rendererA.prepare(step).view;
        const auto a3 = rendererA.prepare(step).view;
        rendererB.reset();
        const auto bReset = rendererB.prepare(step).view;
        require(a1.sample == 1u && b1.sample == 1u && a2.sample == 2u && a3.sample == 3u,
                "Renderer A must advance independently of Renderer B");
        require(bReset.reset && bReset.sample == 1u,
                "Resetting Renderer B must not affect Renderer A and must reset B to sample 1");
        const auto a4 = rendererA.prepare(step).view;
        require(!a4.reset && a4.sample == 4u, "Renderer A must continue accumulating after Renderer B reset");
    }
}

void testNormalizedPathSampler() {
    using namespace model_viewer;

    // Empty path returns finite defaults.
    CapturePath emptyPath;
    require(emptyPath.empty(), "Default CapturePath must be empty");
    const auto emptyPose = emptyPath.sample(0.5f);
    require(std::isfinite(emptyPose.yaw) && std::isfinite(emptyPose.focalMm), "Empty path pose must be finite");

    // Turntable: full 360 deg yaw, constant light, no mid-path cuts.
    const auto turntable = makeTurntablePath(0.3f, 0.17f, 1.0f, 0.68f, 50.0f, 0.5f);
    const auto pStart = turntable.sample(-0.5f);
    const auto pMid = turntable.sample(0.5f);
    const auto pEnd = turntable.sample(1.5f);
    requireNear(pStart.yaw, 0.3f, 1e-5f, "Turntable start clamp mismatch");
    requireNear(pMid.yaw, 0.3f + std::numbers::pi_v<float>, 1e-4f, "Turntable midpoint yaw mismatch");
    requireNear(pEnd.yaw, 0.3f + 2.0f * std::numbers::pi_v<float>, 1e-4f, "Turntable end yaw mismatch");
    requireNear(pMid.lightAzimuth, 0.68f, 1e-6f, "Turntable must hold light fixed");
    requireNear(pMid.focalMm, 50.0f, 1e-5f, "Turntable focal length mismatch");
    requireNear(pMid.exposureEV, 0.5f, 1e-5f, "Turntable exposure EV mismatch");

    for (unsigned i = 0; i < 16u; ++i) {
        const auto pose = turntable.sampleFrame(i, 16u);
        require(pose.cut == (i == 0u), "Turntable should cut only on frame 0");
    }

    // Light sweep: fixed camera, full 360 deg light azimuth.
    const auto sweep = makeLightSweepPath(0.3f, 0.17f, 1.0f, 0.0f, 35.0f, 0.0f);
    const auto sMid = sweep.sample(0.5f, false);
    requireNear(sMid.yaw, 0.3f, 1e-6f, "Light sweep must hold camera yaw fixed");
    requireNear(sMid.lightAzimuth, std::numbers::pi_v<float>, 1e-4f, "Light sweep midpoint mismatch");

    // Cut reel: explicit hard cuts at t=0.34 and t=0.67, no blending across cuts.
    const auto reel = makeCutReelPath(0.68f, 0.0f);
    const auto beforeCut1 = reel.sample(0.335f);
    requireNear(beforeCut1.focalMm, 35.0f, 1e-5f, "Sampler must not blend focal length across a cut boundary");
    require(!beforeCut1.cut, "Pre-cut hold sample must not cut");

    const auto atCut1 = reel.sample(0.34f);
    requireNear(atCut1.focalMm, 85.0f, 1e-5f, "Cut keyframe must snap to new lens");
    require(atCut1.cut, "Exact landing on cutBefore keyframe must report cut=true");

    unsigned cutCount = 0;
    for (unsigned i = 0; i < 60u; ++i) {
        const auto pose = reel.sampleFrame(i, 60u);
        if (pose.cut)
            ++cutCount;
    }
    // Frame 0 + two hard shot cuts = 3 cuts total.
    require(cutCount == 3u, "Cut reel over 60 frames must report exactly 3 cuts (start + 2 shot cuts)");

    // Unsorted keyframes are sorted deterministically and non-finite inputs sanitized.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CapturePath unsorted({
        {.t = 1.0f, .yaw = 2.0f, .focalMm = 85.0f},
        {.t = 0.0f, .yaw = 0.0f, .focalMm = 35.0f},
    });
    const auto uMid = unsorted.sample(0.5f, false);
    requireNear(uMid.yaw, 1.0f, 1e-5f, "Unsorted CapturePath did not sort keyframes");
    requireNear(uMid.focalMm, 60.0f, 1e-5f, "Unsorted CapturePath focal interpolation failed");
    const auto uNan = unsorted.sample(nan);
    requireNear(uNan.yaw, 0.0f, 1e-5f, "NaN sample parameter must fall back to t=0");
}

} // namespace

int main() {
    try {
        testOpticsMathAndLimits();
        testFinishSanitizationAndApply();
        testOpticalAutoFrameAndDrawCounts();
        testTemporalCutsAndRendererJitter();
        testNormalizedPathSampler();
        std::cout << "optics-tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "optics-tests failed: " << e.what() << '\n';
        return 1;
    }
}
