// SPDX-License-Identifier: MIT
// Red and white emitters at 1.5 m and 3 m on either side of the eye axis.
// In absorbing fog their red channels follow the same attenuation law.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 0, 1}, .emissive = {1, 1, 1}, .unlit = true},
                       {.name = "card", .base = {0, 0, 0, 1}, .emissive = {1, 0, 0}, .unlit = true}};
    auto& card = scene.nodes[1].local;
    card = glm::mat4(1);
    card[0][0] = .18f;
    card[1][1] = .31f;
    card[3] = {.42f, 0, 1.5f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = samples == 4 ? 1u : 0u,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .fogTile = 8,
                            .fogSlices = 48,
                            .sunCache = false});
    if (samples == 4)
        pipeline.setSunCascades(1, 5);
    std::printf("Volumetric fog %ux on %s\n", samples, pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = {0, .25f, 1}, .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto capture = [&](const char* name) {
        pipeline.capture(output / ("fog-" + std::to_string(samples) + "-" + name + ".png"));
    };
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        capture(name);
    };
    draw("off");
    effects.fog = {.extinction = .24f, .albedo = glm::vec3(0), .distance = 6};
    draw("thin");
    effects.fog.extinction = .64f;
    draw("dense");
    const gpu::Fog blue{.extinction = .64f, .distance = 6};
    effects.fog = blue;
    draw("ambient");
    effects.fog.extinction = -.1f;
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Negative fog extinction was accepted");
    } catch (const std::invalid_argument&) {
        capture("rejected");
    }

    // Local density varies between froxels. The patch straddles the left
    // reference ray. A translating camera exercises world-space reprojection.
    gpu::Fog patch{.albedo = glm::vec3(0), .distance = 6, .volumeCount = 1};
    patch.volumes[0] = {.shape = gpu::FogShape::sphere,
                        .center = {-.56f, 0, 1},
                        .size = glm::vec3(.39f),
                        .extinction = 1.6f,
                        .falloff = .12f};
    effects.fog = patch;
    draw("patch");
    draw("hold");
    draw("warm");
    view.camera.eye.x = .18f;
    draw("move");
    view.camera.eye.x = 0;
    view.cut = true;
    draw("cut");
    view.cut = false;
    effects.fog = {};
    draw("clear");
    effects.fog = patch;
    draw("resumed");
    effects.fog = blue;
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized");
    pipeline.resize(config.width, config.height);
    view = gpu::test::camera(config);
    draw("restored");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], 1);
    check(config, argv[2], 4);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Fog test failed. %s\n", error.what());
    return 1;
}
