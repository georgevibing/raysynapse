// SPDX-License-Identifier: MIT
// Only the receiver is drawn. Supplied panels face it from the camera side.
// The sun and local lamp illuminate the panels from behind the receiver,
// so the coloured return cannot come from direct illumination.
#include "test-scene.hpp"

#include <array>
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
using Panel = gpu::IndirectSurface;

template <typename Call> void reject(const char* reason, Call&& call) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        if (std::string_view(error.what()).find(reason) != std::string_view::npos)
            return;
        throw;
    }
    throw std::runtime_error(std::string("Expected refusal for ") + reason);
}

void check(const gpu::Config& config, const std::filesystem::path& output, unsigned samples, bool pages) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.draws.resize(1);
    const bool occlusion = samples == 4;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = pages != occlusion,
                            .shadowPages = pages ? 1u : 0u,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .ambientOcclusion = occlusion,
                            .indirectSurfaces = true,
                            .sunCache = false});
    if (pages)
        pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {0, 0, -1}, .radiance = glm::vec3(0)};
    gpu::Effects effects{.bounceRadius = 1.65f,
                         .feedback = 0,
                         .reflections = 0,
                         .shadows = pages,
                         .lightPoints = gpu::LightPoints::everyPixel};
    effects.ambientOcclusion.enabled = occlusion;
    const auto prefix = "indirect-" + std::to_string(samples) + (pages ? "-pages-" : "-");
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        if (pipeline.diffuseLight() != gpu::DiffuseTechnique::off || pipeline.lightPoints().probes)
            throw std::runtime_error("Supplied panels unexpectedly enabled the scene-derived diffuse grid");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    const Panel left{.center = {-.82f, 0, 1.1f}, .u = {.5f, 0, 0}, .v = {0, -.5f, 0}, .emission = {3, 0, 0}};
    draw("empty");
    auto panel = left;
    pipeline.setIndirectSurfaces(std::array{panel});
    panel.center.x = -panel.center.x;
    draw("left");

    if (samples == 1 && !pages) {
        auto invalid = panel;
        invalid.v = invalid.u;
        reject("orthogonal", [&] { pipeline.setIndirectSurfaces(std::array{invalid}); });
        reject("32 rectangles", [&] { pipeline.setIndirectSurfaces(std::array<Panel, 33>{}); });
        auto fog = light;
        fog.fogDensity = .01f;
        reject("fogDensity", [&] { pipeline.draw(view, fog, effects); });
        draw("retained");
        effects.indirect = 0;
        draw("zero");
        effects.indirect = 1;
        effects.bounceRadius = .75f;
        draw("short");
        effects.bounceRadius = 1.65f;
        pipeline.setIndirectSurfaces(std::array{left, panel, left});
        effects.indirectGrid = 8; // 8 * 8 * 3 * 3 exceeds the 256-test bound.
        reject("exceeds 256", [&] { pipeline.draw(view, light, effects); });
        effects.indirectGrid = 4;
        pipeline.setIndirectSurfaces(std::array{left});
        draw("recovered");
    }
    // A black wall blocks the open segment in either orientation.
    const Panel wall{.center = {0, 0, .55f}, .u = {3, 0, 0}, .v = {0, 3, 0}};
    pipeline.setIndirectSurfaces(std::array{left, wall});
    draw("blocked");
    pipeline.setIndirectSurfaces(std::array{panel});
    draw("right");
    panel.v = -panel.v;
    pipeline.setIndirectSurfaces(std::array{panel});
    draw("back");

    panel = left;
    panel.emission = glm::vec3(0);
    panel.albedo = glm::vec3(1);
    pipeline.setIndirectSurfaces(std::array{panel});
    const render::lights::Light lamp{.position = {-.82f, 0, -.6f}, .intensity = {0, 30, 0}};
    pipeline.setLights(std::array{lamp});
    draw("lamp");
    pipeline.setLights({});
    light.radiance = {0, 0, 10};
    draw("sun");
    if (pages && !pipeline.shadowStats().sunCascades)
        throw std::runtime_error("Missing fitted sun page for indirect surfaces");
    light.radiance = glm::vec3(0);
    pipeline.setIndirectSurfaces({});
    draw("restored");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (unsigned samples : {1u, 4u})
        for (bool pages : {false, true})
            check(config, argv[2], samples, pages);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Indirect surface test failed. %s\n", error.what());
    return 1;
}
