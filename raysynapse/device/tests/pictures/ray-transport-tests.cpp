// SPDX-License-Identifier: MIT
// Full inline tracing. A two-tone cutout casts through one half only. The
// same triangles remain visible to reflected light when casting is disabled.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

struct Casters : render::ScenePolicy {
    bool enabled = true;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = enabled && id == 1;
    }
};

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.textures = {{"coverage", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
    scene.materials[0].roughness = .04f;
    scene.materials[0].metallic = .25f;
    scene.materials[1] = {
        .name = "cutout", .base = {1, .02f, .01f, 1}, .cutoff = .5f, .albedo = 0, .unlit = true};
    auto& card = scene.nodes[1].local;
    card[0] = {.28f, 0, 0, 0};
    card[1] = {0, .27f, 0, 0};
    card[3].x = .62f;
    scene.updateWorld();
    Casters casters;
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .penumbra = 0, .indirect = 0, .reflections = 0, .samples = 8};
    gpu::Quality quality{.shadowResolution = 256,
                         .tracing = gpu::Tracing::automatic,
                         .sceneSamples = samples,
                         .photometric = true,
                         .virtualGeometry = 0,
                         .occlusionCulling = false,
                         .sampleCutouts = samples == 4 && !config.softwareAdapter};
    const auto prefix = "ray-transport-" + std::to_string(samples) + "-";
    {
        gpu::Pipeline automatic(scene, config, quality);
        automatic.draw(view, light, effects, casters);
        std::printf("Automatic transport %ux on %s, tracing %d\n", samples, automatic.adapter().c_str(),
                    int(automatic.tracing()));
        if (automatic.tracing() == config.softwareAdapter)
            throw std::runtime_error("Unexpected automatic ray transport selection");
        automatic.capture(output / (prefix + "auto.png"));
    }
    quality.tracing = gpu::Tracing::required;
    if (config.softwareAdapter) {
        bool rejected = false;
        try {
            gpu::Pipeline unsupported(scene, config, quality);
        } catch (const std::runtime_error& error) {
            rejected = true;
            std::printf("Required transport unavailable. %s\n", error.what());
        }
        if (!rejected)
            throw std::runtime_error("Required ray transport accepted an unsupported adapter");
        quality.tracing = gpu::Tracing::raster;
        gpu::Pipeline raster(scene, config, quality);
        raster.draw(view, light, effects, casters);
        raster.capture(output / (prefix + "fallback.png"));
        return;
    }
    gpu::Pipeline pipeline(scene, config, quality);
    std::printf("Required transport %ux on %s\n", samples, pipeline.adapter().c_str());
    const auto save = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects, casters);
        if (!pipeline.tracing() || pipeline.shadowTechnique() != gpu::ShadowTechnique::rayTraced ||
            pipeline.editable() || pipeline.rayShadows().drawn)
            throw std::runtime_error(std::string("Expected full ray transport for ") + name);
        save(name);
    };
    effects.shadows = false;
    draw("off");
    effects.shadows = true;
    draw("on");
    draw("held");
    effects.channel = 3;
    try {
        pipeline.draw(view, light, effects, casters);
        throw std::runtime_error("Invalid meter channel accepted");
    } catch (const std::invalid_argument&) {
        save("rejected");
    }
    effects.channel = 0;
    casters.enabled = false;
    draw("unmasked");
    effects.reflections = 1;
    draw("reflection");
    effects.reflections = 0;
    effects.indirect = 1;
    draw("bounce");
    effects.indirect = 0;
    casters.enabled = true;
    card[3].x = -.1f;
    draw("moved");
    card[3].x = .62f;
    draw("restored");
    const auto resize = [&](unsigned width, unsigned height) {
        pipeline.resize(width, height);
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    resize(307, 209);
    draw("resized");
    resize(config.width, config.height);
    draw("recovered");

    // The transport belongs to the construction of a pipeline. The same scene on maps, then on rays again.
    std::printf("State ray-transport on %srecovered: %s\n", prefix.c_str(),
                pipeline.tracing() ? "ray-transport" : "portable-fallback");
    const auto rebuild = [&](const char* step, const char* name, gpu::Tracing tracing) {
        quality.tracing = tracing;
        gpu::Pipeline other(scene, config, quality);
        other.draw(view, light, effects, casters);
        const bool rays = tracing != gpu::Tracing::raster;
        if (other.tracing() != rays || (other.shadowTechnique() == gpu::ShadowTechnique::rayTraced) != rays)
            throw std::runtime_error(std::string("Unexpected transport for ") + name);
        other.capture(output / (prefix + name + ".png"));
        std::printf("State ray-transport %s %s%s: %s\n", step, prefix.c_str(), name,
                    other.tracing() ? "ray-transport" : "portable-fallback");
    };
    rebuild("off", "raster", gpu::Tracing::raster);
    rebuild("again", "again", gpu::Tracing::required);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (unsigned samples : {1u, 4u})
        check(config, argv[2], samples);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Ray transport test failed. %s\n", error.what());
    return 1;
}
