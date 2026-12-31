// SPDX-License-Identifier: MIT
// Use the ambient and reflection controls at a lower, jittered camera extent.
// The metal floor's previous colour and physical depth must come from FSR.
#include "../tests/vulkan/reflection-scene.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace fs = std::filesystem;

void check(const gpu::Config& config, const fs::path& output, bool reverse, bool mirror) {
    auto scene = mirror ? gpu::test::markerOverFloor() : gpu::test::receiverAndBlocker();
    auto& marker = scene.nodes[1].local;
    if (!mirror) {
        marker = glm::mat4(1);
        marker[0][0] = .26f;
        marker[1][1] = .42f;
        marker[3] = {.12f, .12f, .2f, 1};
        scene.updateWorld();
    }
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .ambientOcclusion = !mirror,
                            .screenReflections = mirror,
                            .upscale = request,
                            .reflectionTechnique = gpu::ReflectionTechnique::screen});
    const std::string prefix = std::string("upscale-effects-") + (reverse ? "reverse-" : "forward-") +
                               (mirror ? "mirror-" : "ambient-");
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(mirror ? 0.f : 1.f), .radiance = glm::vec3(0)};
    // Without shadow pages only a browser would choose light points here. Compare one technique.
    gpu::Effects effects{
        .indirect = 0, .reflections = 0, .shadows = false, .lightPoints = gpu::LightPoints::everyPixel};
    unsigned tick = 0;
    const auto draw = [&](const char* name, unsigned count = 1) {
        for (unsigned i = 0; i < count; ++i) {
            view.time = float(++tick) / 60;
            const auto deadline = gpu::test::preparationLimit(config);
            for (;;) {
                gpu::FrameStats::Totals stats{};
                pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
                const auto state = pipeline.upscaleState();
                if (!state.preparing && stats.views) {
                    if (state.heldLastPicture || state.active != gpu::UpscaleActive::fsr31 ||
                        state.requested != request || state.reason != gpu::UpscaleReason::none ||
                        state.width != 2 * view.width / 3 || state.height != 2 * view.height / 3 ||
                        state.outputWidth != view.width || state.outputHeight != view.height ||
                        !state.historyFrames || (view.cut && !state.reset) || !state.gpuBytes)
                        throw std::runtime_error(prefix + name + " did not render with FSR 3.1");
                    break;
                }
                if (!state.preparing || std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error(prefix + name + " could not finish preparation. " +
                                             state.detail);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            const auto reflection = pipeline.reflectionState();
            const auto technique =
                effects.reflections ? gpu::ReflectionTechnique::screen : gpu::ReflectionTechnique::off;
            if (reflection.technique != technique || pipeline.occlusionTraced())
                throw std::runtime_error(prefix + name + " selected unexpected depth effects");
            view.cut = false;
        }
        pipeline.capture(output / (prefix + name + ".png"));
    };
    if (!mirror) {
        draw("off", 3);
        effects.ambientOcclusion = {.enabled = true, .radius = .6f, .quality = gpu::OcclusionQuality::high};
        draw("on", 3);
        effects.ambientOcclusion.enabled = false;
        draw("reset", 3);
        return;
    }
    draw("off");
    effects.reflections = 1;
    effects.screenReflections.quality = gpu::ReflectionQuality::high;
    draw("cold");
    draw("warm");
    marker[3].x = .52f;
    scene.updateWorld();
    draw("move");
    draw("settled");
    view.cut = true;
    draw("cut");
    draw("recovered");
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resize");
    draw("resized");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        for (bool mirror : {false, true})
            check(config, argv[2], reverse, mirror);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscaling depth effects failed. %s\n", e.what());
    return 1;
}
