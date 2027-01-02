// SPDX-License-Identifier: MIT
// Synthetic panorama, baked environment lighting and atmospheric scattering.
#include "test-scene.hpp"
#include "../../../materials/sky.hpp"
#include "../../../render/atmosphere.hpp"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace materials = raysynapse::materials;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

render::Scene sample() {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes[0].local[0][0] = .6f;
    scene.nodes[0].local[1][1] = .6f;
    scene.nodes[1].visible = false;
    scene.updateWorld();
    return scene;
}

void panorama(const gpu::Config& config, const fs::path& output) {
    auto scene = sample();
    constexpr unsigned width = 64, height = 32;
    std::vector<glm::vec3> pixels(width * height);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            // Blue over orange when looking down -Z. Green when facing +X.
            pixels[y * width + x] = x >= 24 && x < 40 ? glm::vec3(.02f, 1, .05f)
                                    : y < height / 2  ? glm::vec3(.02f, .1f, 1)
                                                      : glm::vec3(1, .15f, .02f);
        }
    const auto env = materials::bakeEnvironment(width, height, pixels, 32, 32);
    const auto sky = materials::makeSkyPicture(width, height, pixels);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const auto check = [&](bool reversed) {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .photometric = true,
                                .reversedDepth = reversed,
                                .environment = &env,
                                .sky = &sky});
        std::printf("Panorama on %s, reversed depth %u\n", pipeline.adapter().c_str(), unsigned(reversed));
        auto view = gpu::test::camera(config);
        gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        const auto draw = [&](const char* name) {
            pipeline.draw(view, light, effects);
            pipeline.capture(output / (std::string("sky-") + name + ".png"));
        };
        draw(reversed ? "reversed" : "panorama");
        if (reversed)
            return;
        effects.environmentScale = 0;
        draw("off");
        effects.environmentScale = 1;
        view.camera.forward = {1, 0, 0};
        draw("turned");
        view.camera.forward = {0, 0, -1};
        draw("restored");
    };
    check(false);
    check(true);
}

void air(const gpu::Config& config, const fs::path& output) {
    auto scene = sample();
    const auto atlas = render::atmosphere::bake();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128, .photometric = true, .atmosphere = &atlas});
    std::printf("Atmosphere on %s\n", pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Effects effects{
        .indirect = 0, .reflections = 0, .shadows = false, .seaLevel = -2, .atmosphereSteps = 16};
    gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {1, 1, 1}, .radiance = glm::vec3(4)};
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        pipeline.capture(output / (std::string("sky-air-") + name + ".png"));
    };
    draw("day");
    light.direction.y = -.4f;
    draw("night");
    light.direction.y = 1;
    draw("restored");
}
} // namespace

int main(int argc, char** argv) try {
    auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    config.width = 288;
    config.height = 192;
    panorama(config, argv[2]);
    air(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Sky test failed. %s\n", error.what());
    return 1;
}
