// SPDX-License-Identifier: MIT
// Two adjacent ground materials share the stock layer program. Only the left
// one is repainted. At 4x a host-painted card also reads group 2 on the right.
#include "test-scene.hpp"
#include "../../../render/terrain.hpp"
#include "../../../render/terrain-layers.hpp"

#include <array>
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
using Pixel = std::array<uint8_t, 4>;

render::Terrain ground() {
    std::array<float, 17 * 9> heights{};
    std::array<uint8_t, 17 * 9 * 4> weights{};
    for (size_t sample = 0; sample < heights.size(); ++sample)
        weights[4 * sample + std::min<size_t>((sample % 17) / 2, 3)] = 255;
    return render::Terrain({.columns = 17,
                            .rows = 9,
                            .spacing = .25f,
                            .origin = {-2, 0, -1},
                            .metres = heights,
                            .weights = weights},
                           {.chunk = 8, .chunks = 2});
}

render::TerrainLayers stripes() {
    render::TerrainLayers layers;
    for (auto color :
         {Pixel{240, 16, 8, 255}, Pixel{8, 224, 16, 255}, Pixel{16, 8, 240, 255}, Pixel{240, 224, 8, 255}}) {
        std::vector<uint8_t> pixels;
        for (int i = 0; i < 5; ++i) // 2x2 and 1x1.
            pixels.insert(pixels.end(), color.begin(), color.end());
        const auto first = int(layers.textures.size());
        layers.textures.push_back({"colour", 2, 2, 2, render::Format::srgb8, std::move(pixels)});
        layers.textures.push_back({"normal", 1, 1, 1, render::Format::rgba8, {128, 128, 255, 255}});
        layers.textures.push_back({"orm", 1, 1, 1, render::Format::rgba8, {255, 228, 0, 255}});
        layers.layers.push_back({{.name = "stripe", .albedo = first, .normal = first + 1, .orm = first + 2}});
    }
    return layers;
}

void check(const gpu::Config& config, const std::filesystem::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "left", .shader = 0}, {.name = "right", .shader = 0}};
    const auto plane = [](float x, float height, float halfWidth) {
        return glm::mat4({halfWidth, 0, 0, 0}, {0, 0, -halfWidth, 0}, {0, 1, 0, 0}, {x, height, 0, 1});
    };
    scene.nodes[0].local = plane(-1, 0, 1);
    scene.nodes[1].local = plane(1, 0, 1);
    gpu::Quality quality{.shadowResolution = 256,
                         .sceneSamples = samples,
                         .photometric = true,
                         .shadowPages = samples == 4 ? 1u : 0u,
                         .pageSize = 512,
                         .virtualGeometry = 0,
                         .occlusionCulling = false,
                         .shaders = {gpu::terrainLayersShader},
                         .sunCache = false};
    if (samples == 4) {
        quality.shaders.push_back("painted");
        quality.hostPictures = {{4, 4, gpu::Picture::rgba8}, {4, 4, gpu::Picture::r8}};
        scene.materials.push_back({.name = "card", .unlit = true, .shader = 1});
        scene.nodes.push_back({"card", -1, plane(1, .25f, .25f)});
        scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, quality);
    if (samples == 4) {
        pipeline.setSunCascades(1, 5);
        std::array<uint8_t, 64> rgba{};
        for (size_t i = 0; i < rgba.size(); i += 4)
            rgba[i] = 255;
        std::array<uint8_t, 16> mask;
        mask.fill(255);
        pipeline.paint(0, {0, 0, 4, 4}, rgba);
        pipeline.paint(1, {0, 0, 4, 4}, mask);
    }
    auto view = gpu::test::camera(config);
    view.camera.eye = {0, 3, 0};
    view.camera.forward = {0, -1, 0};
    view.camera.up = {0, 0, -1};
    view.camera.orthoHeight = 8.f / 3;
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.08f), .direction = {0, 1, 0}, .radiance = glm::vec3(3)};
    const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    const auto profile = "terrain-" + std::to_string(samples) + "-";
    std::printf("%s on %s\n", profile.c_str(), pipeline.adapter().c_str());
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        pipeline.capture(output / (profile + name + ".png"));
    };
    draw("default");
    auto terrain = ground();
    render::TerrainLayers plain;
    plain.layers.push_back({{.name = "plain", .base = {.01f, .8f, .8f, 1}}});
    constexpr uint64_t baseBytes = 17 * 9 * 4 + 160;
    if (pipeline.setTerrainLayers(0, stripes(), terrain) != baseBytes + 4 * (20 + 4 + 4) ||
        pipeline.setTerrainLayers(1, plain, terrain) != baseBytes)
        throw std::runtime_error("Incorrect terrain layer upload count");
    draw("layers");

    const auto paint = [&](unsigned x, unsigned y, unsigned w, unsigned h, unsigned channel) {
        std::vector<uint8_t> rgba(4 * w * h);
        for (size_t i = channel; i < rgba.size(); i += 4)
            rgba[i] = 255;
        terrain.paint(x, y, w, h, rgba);
        if (pipeline.paintTerrainLayers(0, terrain, x, y, w, h) != rgba.size())
            throw std::runtime_error("Incorrect terrain paint byte count");
    };
    paint(2, 2, 5, 5, 1);
    paint(3, 3, 2, 3, 2);
    draw("paint");
    const auto reject = [](auto action) {
        try {
            action();
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("Accepted invalid terrain input");
    };
    reject([&] { pipeline.paintTerrainLayers(0, terrain, 16, 8, 2, 1); });
    auto invalid = stripes();
    invalid.textures.back().bytes.clear();
    reject([&] { pipeline.setTerrainLayers(0, invalid, terrain); });
    pipeline.edit({});
    draw("rejected");
    plain.layers.front().material.base = {.7f, .02f, .6f, 1};
    pipeline.setTerrainLayers(0, plain, terrain);
    draw("replaced");
    pipeline.setTerrainLayers(0, stripes(), ground());
    draw("restored");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], 1);
    check(config, argv[2], 4);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Terrain test failed. %s\n", error.what());
    return 1;
}
