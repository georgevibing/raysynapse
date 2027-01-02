// SPDX-License-Identifier: MIT
// Output-size depth consumers must see the current physical surface, even
// after switching between FSR and the ordinary colour/depth history.
#include "test-scene.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

struct Selected : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id == 0)
            style.outline = gpu::maxOutlines;
    }
};

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "marked", .base = glm::vec4(1), .unlit = true},
                       {.name = "occluder", .base = {0, 0, 0, 1}, .unlit = true}};
    auto& card = scene.nodes[0].local;
    card[0][0] = card[1][1] = .75f;
    card[1][0] = .140625f;
    auto& cover = scene.nodes[1].local;
    cover = glm::mat4(1);
    cover[0][0] = .6f;
    cover[1][1] = 1.1f;
    cover[3] = {-.6f, 0, .65f, 1};
    scene.updateWorld();
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    const auto samples = reverse ? 4u : 1u;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .outputPass = true,
                            .focusBlur = true,
                            .outlineSamples = samples,
                            .debugDraw = true,
                            .upscale = request});
    const std::string prefix = reverse ? "upscale-display-reverse-" : "upscale-display-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned tick = 0;
    const auto draw = [&](const char* name, bool enabled = true) {
        view.time = float(++tick) / 60;
        view.cut = true;
        view.sampling = enabled ? render::Sampling::temporal : render::Sampling::single;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, Selected{}, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (!state.preparing && stats.views) {
                const auto active = enabled ? gpu::UpscaleActive::fsr31 : gpu::UpscaleActive::off;
                if (state.heldLastPicture || state.active != active ||
                    state.reason != gpu::UpscaleReason::none ||
                    state.width != (enabled ? 2 * view.width / 3 : view.width) ||
                    state.height != (enabled ? 2 * view.height / 3 : view.height) ||
                    state.outputWidth != view.width || state.outputHeight != view.height ||
                    (enabled && (!state.reset || !state.gpuBytes)))
                    throw std::runtime_error(prefix + name + " selected unexpected reconstruction");
                break;
            }
            if (!state.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " could not finish preparation. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto focus =
            effects.finish.defocus > 0 ? gpu::FocusTechnique::layered : gpu::FocusTechnique::none;
        if (pipeline.outlineState().draws != (effects.outlines.back().shows() ? 1u : 0u) ||
            pipeline.outlineState().samples != samples ||
            pipeline.debugDrawStats().lines != (effects.debugDraw ? 1u : 0u) || pipeline.focusBlur() != focus)
            throw std::runtime_error(prefix + name + " selected unexpected depth effects");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("sharp");
    const gpu::Outline style{.line = {1, 1, 0, 1},
                             .hiddenLine = {1, 0, 1, 1},
                             .fill = {0, 1, 0, .5f},
                             .hiddenFill = {1, 0, 0, .5f},
                             .width = 6};
    effects.outlines.back() = style;
    draw("outline");
    effects.outlines.back() = {};
    render::DebugDraw shapes;
    shapes.line({-2.8f, 0, -1}, {2.8f, 0, -1},
                {.color = {0, 1, 0, 1}, .width = 8, .depth = render::DebugDepth::tested});
    effects.debugDraw = &shapes;
    draw("debug");
    effects.debugDraw = nullptr;
    effects.finish.focusDistance = 3;
    effects.finish.defocus = 32;
    draw("focus");
    effects.debugDraw = &shapes;
    effects.outlines.back() = style;
    draw("combined");
    pipeline.setUpscale({gpu::UpscaleMode::off, gpu::UpscaleTechnique::fsr});
    draw("stock", false);
    pipeline.setUpscale(request);
    draw("restored");
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscale depth consumers failed. %s\n", e.what());
    return 1;
}
