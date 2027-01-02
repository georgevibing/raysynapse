// SPDX-License-Identifier: MIT
// The same shapes on the window and in a camera feed, before the HUD.
#include "test-scene.hpp"
#include <cstdio>

namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    auto scene = gpu::test::receiverAndBlocker();
    for (auto& material : scene.materials) {
        material.unlit = true;
        material.base = {0, 0, 0, 1};
    }
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .debugDraw = true});
    std::printf("Debug shapes on %s\n", pipeline.adapter().c_str());
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    auto view = gpu::test::camera(config);
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        const auto stats = pipeline.debugDrawStats();
        if (effects.debugDraw ? stats.lines != 4 || stats.triangles != 1 : stats != render::DebugDrawStats{})
            throw std::runtime_error("Incorrect count of debug shapes");
        pipeline.capture(std::filesystem::path(argv[2]) / name);
    };
    draw("debug-off.png");

    // At four metres from this camera each metre spans 64 pixels. The
    // receiver hides the centre of each line and leaves the ends in the sky.
    render::DebugDraw shapes;
    shapes.line({-2.8f, .75f, -1}, {2.8f, .75f, -1}, {.color = {1, 0, 0, 1}, .width = 8});
    shapes.line({-2.8f, 0, -1}, {2.8f, 0, -1},
                {.color = {0, 1, 0, 1}, .width = 8, .depth = render::DebugDepth::tested});
    shapes.line({-2.8f, -.75f, -1}, {2.8f, -.75f, -1},
                {.color = {0, 0, 1, 1}, .width = 8, .depth = render::DebugDepth::always});
    shapes.triangle({-.85f, 0, 1}, {-.45f, 0, 1}, {-.65f, .3f, 1},
                    {.color = {0, 1, 0, 1}, .width = 0, .fill = 1});
    shapes.screenLine({20, 32}, {170, 32}, {.color = {1, 1, 1, 1}, .width = 8});
    effects.debugDraw = &shapes;
    gpu::Hud hud;
    hud.rect({48, 24, 32, 16}, {1, 0, 1, 1});
    pipeline.setHud(hud);
    draw("debug-on.png");

    const gpu::RenderTarget feed{config.width, config.height};
    pipeline.setTargets({&feed, 1});
    pipeline.renderTo(0, view, light, effects);
    gpu::Hud monitor;
    monitor.target(0, {0, 0, float(config.width), float(config.height)});
    pipeline.setHud(monitor);
    effects.debugDraw = nullptr;
    draw("debug-feed.png");
    pipeline.setHud({});
    pipeline.setTargets({});
    draw("debug-cleared.png");

    pipeline.setHud(hud);
    effects.debugDraw = &shapes;
    pipeline.resize(192, 128);
    view.width = 192;
    view.height = 128;
    draw("debug-resized.png");
    pipeline.resize(config.width, config.height);
    view = gpu::test::camera(config);
    draw("debug-restored.png");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Debug shape test failed. %s\n", error.what());
    return 1;
}
