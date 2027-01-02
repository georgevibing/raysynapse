// SPDX-License-Identifier: MIT
// A lit foreground occludes the lower sky. Widths around 256 exercise the
// switch from the shared panorama to a cloud history owned by this camera.
#include "test-sky.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
using Tier = render::SkyTier;

void check(const gpu::Config& config, const fs::path& output, unsigned samples, bool clearOnly) {
    auto scene = gpu::test::receiverAndBlocker();
    gpu::Quality quality{.shadowResolution = 128,
                         .sceneSamples = samples,
                         .photometric = true,
                         .reversedDepth = samples == 4,
                         .virtualGeometry = 0,
                         .occlusionCulling = false,
                         .openSky = true,
                         .outputPass = true};
    if (!clearOnly && samples == 1)
        quality.alternateRaster = gpu::RasterProfile{4, 128};
    gpu::Pipeline pipeline(scene, config, quality);
    auto view = gpu::test::camera(config);
    view.camera.forward = glm::normalize(glm::vec3(0, .4f, -1));
    const auto fixed = view;
    const auto prefix = (clearOnly ? "clear-sky-" : "open-sky-") + std::to_string(samples) + "-";
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.02f), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    auto& sky = effects.openSky;
    const auto capture = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const char* name, bool cut = true) {
        view.cut = cut;
        const auto start = std::chrono::steady_clock::now();
        unsigned pending = 0;
        for (;;) {
            pipeline.draw(view, light, effects);
            const auto& state = pipeline.openSkyState();
            if (state.asked != sky.tier || state.tier != sky.tier || !state.reason.empty() ||
                (sky.enabled() &&
                 (!state.bytes || !std::isfinite(state.lightAge) || !(state.light.radiance.g > 0) ||
                  glm::dot(state.light.direction, glm::normalize(sky.sun)) < .99f)))
                throw std::runtime_error(prefix + name + " wrong sky state " + state.reason);
            if (!state.cloudsComing)
                break;
            ++pending;
            // D3D12 creates cloud pipelines asynchronously. Keep the shot
            // and its clock fixed until their first completed sky.
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(90))
                throw std::runtime_error(prefix + name + " cloud programs not ready");
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        if (pending)
            std::printf("%s%s drew %u views while preparing clouds\n", prefix.c_str(), name, pending);
        capture(name);
    };
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    draw("off");
    const render::OpenSky day{.tier = Tier::low, .sun = {.6f, .8f, .5f}, .stars = 0};
    sky = day;
    draw("day");
    const auto clearBytes = pipeline.openSkyState().bytes;
    sky.sunlight = -1;
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Negative sunlight accepted");
    } catch (const std::invalid_argument&) {
        capture("rejected");
    }
    sky = day;
    sky.sun = {.8f, .065f, .4f};
    draw("sunset");
    sky = day;
    draw("noon");
    if (!clearOnly) {
        gpu::test::settleClearAir(pipeline, view, light, effects);
        sky.clouds = {.cover = .8f, .heaps = .45f, .height = 1200, .thickness = 1100};
        draw("clouds");
        const auto cloudBytes = pipeline.openSkyState().bytes;
        if (cloudBytes <= clearBytes)
            throw std::runtime_error("No additional storage for cloud simulation");
        std::printf("Sky bytes %llu clear, %llu with clouds\n", static_cast<unsigned long long>(clearBytes),
                    static_cast<unsigned long long>(cloudBytes));
        // The same clouds after a clear sky on this pipeline.
        const auto layer = sky.clouds;
        sky.clouds = {};
        draw("clouds-off");
        // The sky lets go of unused clouds after some 120 frames. New ones come at the same place in the cycle
        // of 64 frames that their samples follow, so they start like the first.
        for (unsigned i = 0; i < 190; ++i)
            pipeline.draw(view, light, effects);
        gpu::test::settleClearAir(pipeline, view, light, effects);
        sky.clouds = layer;
        draw("clouds-again");
        std::printf("State sky-clouds on %sclouds, off %sclouds-off, again %sclouds-again\n", prefix.c_str(),
                    prefix.c_str(), prefix.c_str());
        draw("held", false);
        view.camera.forward = glm::normalize(glm::vec3(.28f, .4f, -1));
        sky.time += .0625;
        sky.driftX += .5;
        draw("turn", false);
        view = fixed;
        // Six kilometres back. A ray that grazes a torn cloud edge falls on one side of it or the other as the last bits of its
        // way go, and each shader compiler rounds those differently. Nothing here or up to "odd" hangs on such a ray. See the
        // test log, also for how to find another place.
        sky.driftX -= 6000;
        draw("cut");
        for (const auto width : {255u, 256u, 257u}) {
            view.width = width;
            view.height = width == 256 ? 128u : 173u;
            view.camera.aspect = float(width) / float(view.height);
            pipeline.resize(view.width, view.height);
            draw(width == 255 ? "small" : width == 256 ? "boundary" : "odd");
        }
        if (quality.alternateRaster) {
            // The low clouds already cover this camera. Do not retry a cold
            // sky after either switch, even for one view.
            view.cut = false;
            for (const auto count : {4u, 1u}) {
                const gpu::RasterProfile profile{count, 128};
                if (!pipeline.selectRaster(profile))
                    throw std::runtime_error("Prepared sky raster profile unavailable");
                pipeline.draw(view, light, effects);
                const auto& state = pipeline.openSkyState();
                if (pipeline.rasterProfile() != profile || state.cloudsComing || state.tier != sky.tier ||
                    !state.reason.empty() || !std::isfinite(state.lightAge) || state.bytes <= clearBytes)
                    throw std::runtime_error("Raster switch lost the warmed sky at " +
                                             std::to_string(count) + " samples");
                std::printf("Warm clouds on first view at %ux, light age %.1f\n", count, state.lightAge);
            }
        }
        view = fixed;
        pipeline.resize(view.width, view.height);
        sky = day;
        sky.highClouds = {.cirrus = .6f, .veil = .45f};
        draw("high");
        sky = day;
        draw("clear");
        if (quality.alternateRaster) {
            gpu::test::settleClearAir(pipeline, view, light, effects);
            // Start one incremental update of the clear sky's light atlas.
            // A cut with the same settled sky keeps filling the next tiles.
            // SkyKey::same intentionally never holds for a cloudy view.
            view.cut = false;
            sky.sun.x += .02f;
            const auto refine = [&](unsigned count, unsigned expected, const char* picture) {
                const gpu::RasterProfile profile{count, 128};
                if (pipeline.rasterProfile() != profile && !pipeline.selectRaster(profile))
                    throw std::runtime_error("Prepared sky raster profile unavailable");
                pipeline.draw(view, light, effects);
                capture(picture);
                const auto& state = pipeline.openSkyState();
                std::printf("Sky light refinement at %ux, age %.1f (expected %u)\n", count,
                            state.lightAge, expected);
                if (state.lightAge != float(expected) || state.tier != sky.tier || state.cloudsComing ||
                    !state.reason.empty() || pipeline.rasterProfile() != profile)
                    throw std::runtime_error("Raster switch restarted sky lighting at " +
                                             std::to_string(count) + " samples");
            };
            refine(1, 1, "refine");
            refine(4, 2, "refine-4x");
            refine(1, 3, "refine-1x");
            sky = day;
        }
    }
    sky = {};
    draw("disabled");
}

// A closed layer of cloud seen from above. The left half of the land below
// scatters light and draws in its own pass, the right half does not. The
// clouds must cover both.
void aboveClouds(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    for (auto& material : scene.materials)
        material.base = {.05f, .3f, .05f, 1};
    scene.materials[0].lobes.scatter = 1;
    for (unsigned i = 0; i < 2; ++i)
        scene.nodes[i].local = {{2000, 0, 0, 0}, {0, 0, -4000, 0}, {0, 1, 0, 0}, {i ? 2000 : -2000, 0, 0, 1}};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .openSky = true,
                            .outputPass = true,
                            .lobes = true,
                            .scatterBlur = true});
    auto view = gpu::test::camera(config);
    // One sample at a torn cloud edge can fall on either side of it, and DXIL and SPIR-V round it differently.
    // From here none does. See the test log for views where some do.
    view.camera.eye = {5.9f, 1613.3f, -8.3f};
    view.camera.forward = glm::normalize(glm::vec3(0, -1, -.25f));
    view.camera.nearClip = 1;
    view.camera.farClip = 10000;
    view.cut = true;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.02f), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.openSky = {.tier = Tier::low, .sun = {.05f, 1, .05f}, .stars = 0};
    const auto draw = [&](const char* name) {
        const auto start = std::chrono::steady_clock::now();
        for (;;) {
            pipeline.draw(view, light, effects);
            const auto& state = pipeline.openSkyState();
            if (state.tier != Tier::low || !state.reason.empty() || pipeline.scatterMode() != gpu::ScatterMode::blur)
                throw std::runtime_error("Unexpected sky or scatter mode above the clouds");
            if (!state.cloudsComing)
                break;
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(90))
                throw std::runtime_error("Cloud programs above the clouds not ready");
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        pipeline.capture(output / ("open-sky-above-" + std::string(name) + ".png"));
    };
    draw("clear");
    gpu::test::settleClearAir(pipeline, view, light, effects);
    effects.openSky.clouds = {.cover = 1, .heaps = 0, .height = 100, .thickness = 900, .density = 4};
    draw("clouds");
}
} // namespace

int main(int argc, char** argv) try {
    const bool clearOnly = argc > 3 && std::string_view(argv[argc - 1]) == "--clear-only";
    const auto config = gpu::test::captureConfig(argc - int(clearOnly), argv);
    for (const auto samples : {1u, 4u})
        check(config, argv[2], samples, clearOnly);
    if (!clearOnly)
        aboveClouds(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Open sky test failed. %s\n", e.what());
    return 1;
}
