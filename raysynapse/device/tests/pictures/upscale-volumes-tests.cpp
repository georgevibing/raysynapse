// SPDX-License-Identifier: MIT
// Two pieces of tinted glass straddle the gas in depth. They must retain
// their individual coverage when a volume interrupts the blended pass.
#include "test-scene.hpp"
#include <chrono>
#include <cstdio>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
using Technique = gpu::VolumeTechnique;

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 0, 1}, .unlit = true},
                       {.name = "near pane", .base = {0, 1, 1, .5f}, .blend = true, .unlit = true},
                       {.name = "far pane", .base = {0, 0, 1, .5f}, .blend = true, .unlit = true}};
    auto& glass = scene.nodes[1].local;
    glass = glm::mat4(1);
    glass[0][0] = .055f;
    glass[1][1] = .45f;
    glass[3] = {.09f, 0, 1.5f, 1};
    scene.nodes.push_back({"behind", -1, glass});
    scene.nodes[2].local[3] = {-.26f, 0, .1f, 1};
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    const auto technique = reverse ? Technique::reduced : Technique::full;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .volumes = 1,
                            .volumeCells = 16384,
                            .volumeTechnique = technique,
                            .upscale = request});
    const std::string prefix = reverse ? "upscale-volumes-reverse-" : "upscale-volumes-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::VolumeSource burner{.a = {-.18f, -.21f, .6f},
                                   .b = {.18f, -.21f, .6f},
                                   .radius = .2f,
                                   .strength = 2,
                                   .fuel = .15f,
                                   .heat = 1.3f,
                                   .breakup = 0};
    gpu::Volume fire{.id = 7,
                     .lower = {-.4f, -.48f, .2f},
                     .upper = {.4f, 1.12f, 1},
                     .sources = std::span(&burner, 1),
                     .turbulence = 0,
                     .roll = 0,
                     .flame = {.haze = 0},
                     .steady = true};
    unsigned tick = 0;
    const auto draw = [&](const char* name, bool enabled, unsigned steps, bool cut) {
        view.cut = cut;
        view.time = float(++tick) / 60;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            const bool waits = pipeline.volumeState().waiting; // See test::drawVolumes. "cold" is a cut, so nothing is left of the frames before it.
            if (!state.preparing && stats.views && !waits) {
                if (state.heldLastPicture || state.active != gpu::UpscaleActive::fsr31 ||
                    state.requested != request || state.reason != gpu::UpscaleReason::none ||
                    state.width != 2 * view.width / 3 || state.height != 2 * view.height / 3 ||
                    state.outputWidth != view.width || state.outputHeight != view.height ||
                    state.reset != cut || !state.gpuBytes)
                    throw std::runtime_error(prefix + name + " wrong FSR path or history");
                break;
            }
            if ((!state.preparing && !waits) || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " could not finish preparation. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto v = pipeline.volumeState();
        std::printf("%s%s, %u drawn, %u steps, %ux%ux%u\n", prefix.c_str(), name, v.drawn, v.steps, v.cells.x,
                    v.cells.y, v.cells.z);
        if (v.technique != technique || v.drawn != unsigned(enabled) || v.steps != steps ||
            (enabled && !v.bytes))
            throw std::runtime_error(prefix + name + " wrong volume state");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    pipeline.setVolumes({}, 0);
    draw("off", false, 0, true);
    const auto list = std::span(&fire, 1);
    pipeline.setVolumes(list, 0);
    draw("cold", true, 1, true);
    pipeline.setVolumes(list, 1. / 60);
    draw("warm", true, 1, false);
    pipeline.setVolumes(list, 0);
    draw("hold", true, 0, false);
    fire.sparks.count = 128;
    fire.sparks.size = .007f;
    fire.reset = true;
    pipeline.setVolumes(list, 0);
    draw("sparks", true, 1, true);
    fire.reset = false;
    pipeline.setVolumes(list, 1. / 60);
    draw("rising", true, 1, false);
    pipeline.setVolumes({}, 0);
    draw("clear", false, 0, true);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscaled volumes failed. %s\n", e.what());
    return 1;
}
