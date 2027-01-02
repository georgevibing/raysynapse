// SPDX-License-Identifier: MIT
// Compare the same two opaque surfaces with maps that can share a texture
// and maps that must stay independent. A second view checks coat maps and
// which frame of the scene reaches a transmissive surface.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

gpu::Quality quality(unsigned samples) {
    return {.shadowResolution = 128,
            .sceneSamples = samples,
            .photometric = true,
            .fixedMaterials = samples == 4,
            .lobes = true};
}

void checkState(const gpu::Pipeline& pipeline) {
    if (!pipeline.hasLobes() || pipeline.plainLobes() || pipeline.coatMapsLimited())
        throw std::runtime_error("Expected all authored material lobes and maps");
}

void pairs(const gpu::Config& config, const fs::path& output, unsigned samples, bool independent) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.textures = {{"red", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 0}},
                      {"blue", 1, 1, 1, render::Format::srgb8, {0, 0, 255, 0}},
                      {"strength", 1, 1, 1, render::Format::rgba8, {0, 0, 0, 224}}};
    if (independent)
        scene.textures[2] = {"wide", 2, 1, 1, render::Format::rgba8, {0, 0, 0, 224, 0, 0, 0, 224}};
    scene.materials = {{.name = "sheen", .base = {.02f, .02f, .02f, 1}, .roughness = .6f},
                       {.name = "specular", .base = {.02f, .02f, .02f, 1}, .roughness = .45f}};
    scene.materials[0].lobes = {
        .sheenColour = glm::vec3(1), .sheenRoughness = 1, .sheenColourMap = 0, .sheenRoughnessMap = 2};
    scene.materials[1].lobes = {.specularMap = 2, .specularColourMap = 1};
    for (unsigned i = 0; i < 2; ++i) {
        auto& transform = scene.nodes[i].local;
        transform = glm::mat4(1);
        transform[0][0] = .7f;
        transform[3].x = i ? .8f : -.8f;
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, quality(samples));
    const auto profile = "lobe-" + std::to_string(samples) + (independent ? "-independent-" : "-packed-");
    std::printf("%s on %s\n", profile.c_str(), pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.8f), .direction = {0, 0, 1}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name, bool enabled) {
        effects.disableLobes = !enabled;
        pipeline.draw(view, light, effects);
        checkState(pipeline);
        pipeline.capture(output / (profile + name + ".png"));
    };
    draw("off", false);
    draw("on", true);
    draw("restored", false);
}

void glass(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    // Red supplies coat strength, while green comes from a distinct map.
    // Two otherwise symmetric halves meet at the centre of the highlight.
    scene.textures = {{"strength",
                       4,
                       1,
                       1,
                       render::Format::rgba8,
                       {255, 0, 0, 255, 255, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255}},
                      {"roughness",
                       4,
                       1,
                       1,
                       render::Format::rgba8,
                       {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255}}};
    scene.materials = {{.name = "wall", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "coat", .base = {.02f, .02f, .02f, 1}, .roughness = .9f, .coat = 1},
                       {.name = "pane", .roughness = .05f}};
    scene.materials[1].lobes = {.coatRoughness = .35f, .coatMap = 0, .coatRoughnessMap = 1};
    scene.materials[2].lobes = {.transmission = 1};
    auto& coat = scene.nodes[1].local;
    coat = glm::mat4(1);
    coat[0][0] = 1.2f;
    coat[1][1] = .9f;
    coat[3].z = .6f;
    scene.nodes.push_back({"pane", -1, coat});
    scene.nodes[2].visible = false;
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, quality(samples));
    const auto prefix = "lobe-" + std::to_string(samples) + "-";
    const auto view = gpu::test::camera(config);
    gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {0, 0, 1}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name, bool enabled) {
        effects.disableLobes = !enabled;
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        checkState(pipeline);
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("plain", false);
    draw("coat", true);
    scene.nodes[1].visible = false;
    light.radiance = glm::vec3(0);
    draw("wall", true);
    scene.nodes[2].visible = true;
    draw("opaque", false);
#ifdef RAYSYNAPSE_VULKAN
    const auto before = pipeline.memory().bytes;
#endif
    draw("pane", true);
#ifdef RAYSYNAPSE_VULKAN
    if (pipeline.memory().bytes < before + uint64_t(config.width) * config.height * 8)
        throw std::runtime_error("Expected the first visible pane to allocate its scene copy");
#endif
    scene.materials[0].base = {0, 1, 0, 1};
    draw("green", true);
    scene.materials[0].base = {1, 0, 0, 1};
    draw("red", true);
    draw("pane-off", false);
    draw("pane-again", true);
    std::printf("State transmission on %spane, off %spane-off, again %spane-again\n", prefix.c_str(), prefix.c_str(),
                prefix.c_str());
}

// Hair reads its own thickness from the sun map. With this extent the default
// format keeps depth in steps of 62.5 mm. The card lies 45% of a step behind
// one, which would count as 12.5 mm of hair in front of it.
void hair(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[0] = {.name = "hair", .base = {.45f, .3f, .2f, 1}, .roughness = .6f};
    scene.materials[0].lobes = {.ior = 1.55f, .hair = .004f};
    scene.nodes[0].local[3].z = -.028125f;
    scene.nodes[1].visible = false;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 2048, .sceneSamples = samples, .photometric = true, .lobes = true});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {0, 0, 1}, .radiance = glm::vec3(2)};
    gpu::Effects effects{.extent = 32, .bias = 0, .indirect = 0, .reflections = 0};
    for (const bool precise : {false, true}) {
        effects.preciseShadowDepth = precise;
        pipeline.draw(view, light, effects);
        checkState(pipeline);
        pipeline.capture(output / ("lobe-" + std::to_string(samples) + (precise ? "-hair-precise" : "-hair") + ".png"));
    }
}
} // namespace

int main(int argc, char** argv) try {
    auto config = gpu::test::captureConfig(argc, argv);
    config.trackMemory = true;
    for (unsigned samples : {1u, 4u}) {
        pairs(config, argv[2], samples, false);
        pairs(config, argv[2], samples, true);
        glass(config, argv[2], samples);
        hair(config, argv[2], samples);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Lobe test failed. %s\n", error.what());
    return 1;
}
