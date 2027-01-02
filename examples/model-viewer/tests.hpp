#pragma once

#include "scene_view.hpp"
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace model_viewer {
namespace test_detail {

inline void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

inline void requireNear(float actual, float expected, float eps, const char* message) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > eps)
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

inline raysynapse::render::Scene makeBoxScene(glm::vec3 offset, glm::vec3 scale, float rotYRad = 0.0f) {
    raysynapse::render::Scene scene;
    scene.nodes.push_back({.name = "Root", .parent = -1, .local = glm::translate(glm::mat4(1.0f), offset)});
    glm::mat4 childLocal = glm::rotate(glm::mat4(1.0f), rotYRad, glm::vec3(0.0f, 1.0f, 0.0f));
    childLocal = glm::scale(childLocal, scale);
    scene.nodes.push_back({.name = "Mesh", .parent = 0, .local = childLocal});
    scene.materials.push_back({.name = "Mat"});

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
    scene.updateWorld();
    return scene;
}

inline void testBudgetProfiles() {
    const auto low = budgetProfile(0);
    const auto stdTier = budgetProfile(1);
    const auto high = budgetProfile(2);
    require(low.maxRenderEdge == 960u && low.shadowResolution == 512u, "Low budget profile mismatch");
    require(stdTier.maxRenderEdge == 1440u && stdTier.shadowResolution == 1024u,
            "Standard budget profile mismatch");
    require(high.maxRenderEdge == 2048u && high.shadowResolution == 2048u, "High budget profile mismatch");
    require(budgetProfile(-5).maxRenderEdge == 960u && budgetProfile(99).maxRenderEdge == 2048u,
            "Budget profile clamping failed");

    require(parseQualityName("low") == 0 && parseQualityName("standard") == 1 &&
                parseQualityName("high") == 2,
            "parseQualityName failed for valid tiers");
    require(!parseQualityName("ultra").has_value() && !parseQualityName("").has_value(),
            "parseQualityName accepted invalid tier");

    require(fitExtent(800, 600, 960) == RenderExtent{800, 600}, "fitExtent changed in-budget extent");
    require(fitExtent(1920, 1080, 960) == RenderExtent{960, 540}, "fitExtent landscape clamp failed");
    require(fitExtent(1080, 1920, 960) == RenderExtent{540, 960}, "fitExtent portrait clamp failed");
    require(fitExtent(4000, 100, 1440) == RenderExtent{1440, 36}, "fitExtent extreme aspect failed");
    require(fitExtent(10000, 1, 960) == RenderExtent{960, 1}, "fitExtent minimum 1px height failed");
    requireThrows([] { (void)fitExtent(0, 100, 960); }, "fitExtent accepted zero width");
    requireThrows([] { (void)fitExtent(100, 0, 960); }, "fitExtent accepted zero height");
}

inline void testBoundsAndAutoFit() {
    const auto scene = makeBoxScene({2.0f, -1.0f, 3.0f}, {2.0f, 4.0f, 6.0f});
    const auto bounds = computeModelBounds(scene);
    requireNear(bounds.center.x, 2.0f, 1e-4f, "Bounds center X mismatch");
    requireNear(bounds.center.y, -1.0f, 1e-4f, "Bounds center Y mismatch");
    requireNear(bounds.center.z, 3.0f, 1e-4f, "Bounds center Z mismatch");
    const float expectedRadius = std::sqrt(1.0f * 1.0f + 2.0f * 2.0f + 3.0f * 3.0f);
    requireNear(bounds.radius, expectedRadius, 1e-4f, "Bounds sphere radius mismatch");

    // Default yaw=0, pitch=0 views from +Z toward center with +Y up.
    const auto zeroEye = orbitEye(bounds, 0.0f, 0.0f, 16.0f / 9.0f, 1.0f);
    requireNear(zeroEye.x, bounds.center.x, 1e-4f, "Yaw=0 eye X must match center");
    requireNear(zeroEye.y, bounds.center.y, 1e-4f, "Pitch=0 eye Y must match center");
    require(zeroEye.z > bounds.center.z, "Yaw=0 eye must lie on +Z");
    const auto zeroBasis = cameraBasis(0.0f, 0.0f);
    requireNear(zeroBasis.forward.z, -1.0f, 1e-4f, "Yaw=0 forward must point along -Z");
    requireNear(zeroBasis.right.x, 1.0f, 1e-4f, "Yaw=0 right must point along +X");
    requireNear(zeroBasis.up.y, 1.0f, 1e-4f, "Yaw=0 up must point along +Y");

    // Positive pitch places eye above center; start yaw +0.3, pitch +0.17 places eye in +X/+Y/+Z octant.
    const auto startEye = orbitEye(bounds, kDefaultYaw, kDefaultPitch, 16.0f / 9.0f, 1.0f);
    require(startEye.x > bounds.center.x && startEye.y > bounds.center.y && startEye.z > bounds.center.z,
            "Default start camera must be above and slightly right on +Z");

    // Larger zoomFactor zooms IN (smaller distance).
    const float dist1 = orbitDistance(bounds.radius, kDefaultFovY, 1.5f, 1.0f);
    const float dist2 = orbitDistance(bounds.radius, kDefaultFovY, 1.5f, 2.0f);
    requireNear(dist2, dist1 * 0.5f, 1e-4f, "Larger zoomFactor must zoom in proportionally");

    // Auto-fit at zoom=1 frames all box corners inside NDC for both landscape and portrait aspects.
    for (const float aspect : {16.0f / 9.0f, 9.0f / 16.0f, 1.0f}) {
        const auto eye = orbitEye(bounds, kDefaultYaw, kDefaultPitch, aspect, 1.0f);
        const auto cam = makePerspective(eye, kDefaultYaw, kDefaultPitch, aspect, bounds,
                                         orbitDistance(bounds.radius, kDefaultFovY, aspect, 1.0f));
        const glm::mat4 vp = cam.projection() * cam.view();
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 corner{
                (c & 1) ? bounds.maximum.x : bounds.minimum.x,
                (c & 2) ? bounds.maximum.y : bounds.minimum.y,
                (c & 4) ? bounds.maximum.z : bounds.minimum.z,
            };
            const glm::vec4 clip = vp * glm::vec4(corner, 1.0f);
            require(clip.w > 0.0f, "Auto-fitted corner fell behind camera");
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            require(std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f && ndc.z >= 0.0f && ndc.z <= 1.0f,
                    "Auto-fitted corner clipped outside frustum");
        }
        // Validate against raysynapse::render::Renderer<>::prepare.
        raysynapse::render::Renderer<> renderer(scene);
        const auto& packet = renderer.prepare({
            .camera = cam,
            .width = 640u,
            .height = static_cast<unsigned>(std::llround(640.0f / aspect)),
            .sampling = raysynapse::render::Sampling::single,
            .jitter = false,
        });
        require(!packet.opaque.empty(), "Auto-fitted model was culled by Renderer");
    }
}

inline void testFreeFlightAndWebProtocol() {
    const auto scene = makeBoxScene({0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f});
    const auto bounds = computeModelBounds(scene);
    constexpr float aspect = 16.0f / 9.0f;

    // Native free flight: toggle detaches at exact pose, moves freely, restores exact orbit on return.
    CameraController nativeCtrl;
    const auto beforeFlight = nativeCtrl.currentNativePerspective(bounds, aspect);
    nativeCtrl.toggleNativeFlight(bounds, aspect);
    require(nativeCtrl.isFlying(), "Native flight toggle did not activate flight");
    const auto atToggle = nativeCtrl.currentNativePerspective(bounds, aspect);
    require(glm::length(atToggle.eye - beforeFlight.eye) < 1e-5f &&
                glm::length(atToggle.forward - beforeFlight.forward) < 1e-5f,
            "Entering native flight changed displayed pose");

    nativeCtrl.lookFlight(100.0f, -50.0f);
    const auto afterLook = nativeCtrl.currentNativePerspective(bounds, aspect);
    require(glm::length(afterLook.eye - atToggle.eye) < 1e-5f, "Mouse-look must rotate in place");
    require(afterLook.forward.y > atToggle.forward.y, "Mouse up (-dy) must pitch view upward");

    nativeCtrl.stepNative(0.05f, bounds, 0.0f, 0.0f, 1.0f, false, false);
    const auto afterMove = nativeCtrl.currentNativePerspective(bounds, aspect);
    require(glm::dot(afterMove.eye - afterLook.eye, afterLook.forward) > 0.0f,
            "Forward flight must translate along sightline");

    nativeCtrl.toggleNativeFlight(bounds, aspect);
    require(!nativeCtrl.isFlying(), "Second native flight toggle did not exit flight");
    const auto restored = nativeCtrl.currentNativePerspective(bounds, aspect);
    require(glm::length(restored.eye - beforeFlight.eye) < 1e-5f &&
                glm::length(restored.forward - beforeFlight.forward) < 1e-5f,
            "Exiting native flight did not restore exact orbit pose");

    // Web _rs_fly protocol: _rs_fly(0,0,0) toggles in both directions and resets offset;
    // yaw/pitch from _rs_draw rotates in place while flying, _rs_fly(dx,dy,dz) moves in radius fractions.
    CameraController webCtrl;
    const auto webOrbit = webCtrl.resolveWebPerspective(bounds, aspect, kDefaultYaw, kDefaultPitch, 1.0f);
    webCtrl.webFly(0.0f, 0.0f, 0.0f);
    require(webCtrl.isFlying(), "First _rs_fly(0,0,0) must enter flight");
    const auto webFlyStart = webCtrl.resolveWebPerspective(bounds, aspect, kDefaultYaw, kDefaultPitch, 1.0f);
    require(glm::length(webFlyStart.eye - webOrbit.eye) < 1e-5f, "Entering web flight jumped eye");

    // Turning yaw/pitch during web flight must rotate in place without orbiting.
    const auto webTurned = webCtrl.resolveWebPerspective(bounds, aspect, 0.0f, 0.0f, 1.0f);
    require(glm::length(webTurned.eye - webFlyStart.eye) < 1e-5f,
            "Changing yaw/pitch in web flight must turn in place");
    requireNear(webTurned.forward.z, -1.0f, 1e-4f, "Web flight forward must follow _rs_draw yaw/pitch");

    // Displace by (+0.5 right, +0.25 up, +1.0 forward) in fractions of model radius at yaw=0, pitch=0.
    webCtrl.webFly(0.5f, 0.25f, 1.0f);
    const auto webMoved = webCtrl.resolveWebPerspective(bounds, aspect, 0.0f, 0.0f, 1.0f);
    const glm::vec3 delta = webMoved.eye - webTurned.eye;
    requireNear(delta.x, 0.5f * bounds.radius, 1e-4f, "Web fly local right displacement mismatch");
    requireNear(delta.y, 0.25f * bounds.radius, 1e-4f, "Web fly local up displacement mismatch");
    requireNear(delta.z, -1.0f * bounds.radius, 1e-4f, "Web fly local forward displacement mismatch");

    // Toggle off with _rs_fly(0,0,0) restores orbit pose cleanly.
    webCtrl.webFly(0.0f, 0.0f, 0.0f);
    require(!webCtrl.isFlying(), "Second _rs_fly(0,0,0) must exit flight");
    const auto webRestored = webCtrl.resolveWebPerspective(bounds, aspect, kDefaultYaw, kDefaultPitch, 1.0f);
    require(glm::length(webRestored.eye - webOrbit.eye) < 1e-5f, "Exiting web flight did not restore orbit");
}

inline void testLightingAndShadows() {
    const ModelBounds smallBounds{{-0.05f, -0.05f, -0.05f}, {0.05f, 0.05f, 0.05f}, {0.0f, 0.0f, 0.0f}, 0.05f};
    const ModelBounds bigBounds{
        {-500.0f, -500.0f, -500.0f}, {500.0f, 500.0f, 500.0f}, {10.0f, 20.0f, 30.0f}, 500.0f};

    const auto lightSmall = computeLightSetup(smallBounds, 0.0f);
    const auto lightBig = computeLightSetup(bigBounds, 0.0f);
    const auto lightRotated = computeLightSetup(smallBounds, 1.5f);

    // Visible almost-black graphite/dark-blue clear color (strictly positive, dark, cool tint).
    require(lightSmall.clear.r > 0.005f && lightSmall.clear.g > lightSmall.clear.r &&
                lightSmall.clear.b > lightSmall.clear.g && lightSmall.clear.b < 0.06f &&
                lightSmall.clear.a == 1.0f,
            "Background clear color must be a visible dark graphite/blue");
    requireNear(glm::length(lightSmall.direction), 1.0f, 1e-5f, "Key light direction must be unit length");
    require(lightSmall.direction.y > 0.3f, "Key light must have positive elevation");
    require(glm::length(lightRotated.direction - lightSmall.direction) > 0.5f,
            "lightAzimuthRad must rotate key direction");

    // Point fill irradiance at model center must be invariant to model scale.
    const float dSmall = glm::length(lightSmall.pointPosition - smallBounds.center);
    const float dBig = glm::length(lightBig.pointPosition - bigBounds.center);
    const glm::vec3 irrSmall = lightSmall.pointIntensity / (dSmall * dSmall);
    const glm::vec3 irrBig = lightBig.pointIntensity / (dBig * dBig);
    require(glm::length(irrSmall - irrBig) < 1e-4f, "Point fill irradiance must be scale-invariant");

    // Shadow volume wraps model tightly and bias scales with texel size.
    const auto shadowLow = computeShadowSetup(bigBounds, 512u);
    const auto shadowHigh = computeShadowSetup(bigBounds, 2048u);
    require(shadowLow.center == bigBounds.center && shadowLow.extent >= bigBounds.radius * 1.14f,
            "Shadow volume must enclose model bounds");
    require(shadowHigh.bias < shadowLow.bias, "Higher shadow resolution must reduce texel bias");
}

inline void testCliAndAssetFailure() {
    {
        const char* argv[] = {"model-viewer.exe"};
        const auto opts = parseCli(1, argv);
        require(opts.packPath.empty() && opts.capturePath.empty() && opts.qualityIndex == 1 && opts.shadows &&
                    !opts.benchmark && !opts.showHelp,
                "Default CLI options mismatch");
    }
    {
        const char* argv[] = {"model-viewer.exe", "hero.pack", "--capture", "out.png", "--quality", "high"};
        const auto opts = parseCli(6, argv);
        require(opts.packPath == "hero.pack" && opts.capturePath == "out.png" && opts.qualityIndex == 2 &&
                    opts.shadows && !opts.benchmark,
                "Full CLI parse mismatch");
    }
    {
        const char* argv[] = {"model-viewer.exe", "--quality", "low", "custom.pack", "--no-shadows"};
        const auto opts = parseCli(5, argv);
        require(opts.packPath == "custom.pack" && opts.qualityIndex == 0 && !opts.shadows && !opts.benchmark,
                "Reordered CLI options with --no-shadows parse failed");
    }
    {
        const char* argv[] = {"model-viewer.exe", "--benchmark", "--capture", "bench.png", "--no-shadows"};
        const auto opts = parseCli(5, argv);
        require(opts.capturePath == "bench.png" && opts.benchmark && !opts.shadows && opts.qualityIndex == 1,
                "--benchmark with --capture parse failed");
    }
    requireThrows(
        [] {
            const char* argv[] = {"model-viewer.exe", "--benchmark"};
            (void)parseCli(2, argv);
        },
        "--benchmark without --capture was accepted");
    requireThrows(
        [] {
            const char* argv[] = {"model-viewer.exe", "hero.pack", "--benchmark"};
            (void)parseCli(3, argv);
        },
        "--benchmark with pack only was accepted");
    requireThrows(
        [] {
            const char* argv[] = {"model-viewer.exe", "--quality", "bad"};
            (void)parseCli(3, argv);
        },
        "Invalid quality was accepted");
    requireThrows(
        [] {
            const char* argv[] = {"model-viewer.exe", "--capture"};
            (void)parseCli(2, argv);
        },
        "Missing --capture value was accepted");
    requireThrows(
        [] {
            const char* argv[] = {"model-viewer.exe", "--unknown"};
            (void)parseCli(2, argv);
        },
        "Unknown flag was accepted");
    requireThrows([] { (void)raysynapse::assets::loadScene("nonexistent-model-viewer-test-file.pack"); },
                  "Missing scene pack did not throw");

    // Benchmark percentile summary over 60 unsorted samples (1.0 .. 60.0 ms).
    std::vector<double> samples;
    samples.reserve(60);
    for (int i = 60; i >= 1; --i)
        samples.push_back(static_cast<double>(i));
    const auto summary = summarizeBenchmarkMs(samples);
    requireNear(static_cast<float>(summary.p50Ms), 30.0f, 1e-4f, "Benchmark p50 mismatch");
    requireNear(static_cast<float>(summary.p95Ms), 57.0f, 1e-4f, "Benchmark p95 mismatch");
    requireNear(static_cast<float>(summary.p99Ms), 60.0f, 1e-4f, "Benchmark p99 mismatch");

    const auto single = summarizeBenchmarkMs({2.5});
    requireNear(static_cast<float>(single.p50Ms), 2.5f, 1e-4f, "Single-sample benchmark summary failed");
    requireThrows([] { (void)summarizeBenchmarkMs({}); }, "Empty benchmark samples accepted");
    requireThrows([] { (void)summarizeBenchmarkMs({-0.1}); }, "Negative benchmark sample accepted");
    requireThrows([] { (void)summarizeBenchmarkMs({std::numeric_limits<double>::quiet_NaN()}); },
                  "NaN benchmark sample accepted");
}

} // namespace test_detail

inline int runTests() {
    try {
        test_detail::testBudgetProfiles();
        test_detail::testBoundsAndAutoFit();
        test_detail::testFreeFlightAndWebProtocol();
        test_detail::testLightingAndShadows();
        test_detail::testCliAndAssetFailure();
        std::cout << "model-viewer-tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "model-viewer-tests failed: " << e.what() << '\n';
        return 1;
    }
}

} // namespace model_viewer
