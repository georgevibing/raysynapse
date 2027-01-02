// SPDX-License-Identifier: MIT
// Shadow maps, contact shadows and ray queries use the populated depth
// viewport. The FSR history and the final shadow silhouette are full-size.
#include "test-scene.hpp"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

struct Casters : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = id == 1;
        style.moves = id == 1;
    }
};

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::receiverAndBlocker();
    auto& card = scene.nodes[1].local;
    card[0] = {.18f, 0, 0, 0};
    card[1] = {0, .27f, 0, 0};
    scene.updateWorld();
    Casters casters;
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .contactShadows = true,
                            .rayShadows = true,
                            .sunCache = false,
                            .upscale = request});
    pipeline.setShadowPages(render::shadows::Options::sun(1, 5));
    const std::string prefix = reverse ? "upscale-rays-reverse-" : "upscale-rays-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    unsigned tick = 0;
    const auto draw = [&](const char* label, bool cut = true) {
        const auto name = prefix + label;
        const bool trace = effects.rayShadows.enabled && !config.softwareAdapter;
        scene.updateWorld();
        view.time = float(++tick) / 60;
        view.cut = cut;
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(config.softwareAdapter ? 45 : 5);
        for (unsigned builds = 0;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, casters, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (state.preparing && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            if (state.preparing || !stats.views || state.heldLastPicture ||
                state.active != gpu::UpscaleActive::fsr31 || state.requested != request ||
                state.reason != gpu::UpscaleReason::none || state.width != 2 * view.width / 3 ||
                state.height != 2 * view.height / 3 || state.outputWidth != view.width ||
                state.outputHeight != view.height || !state.gpuBytes || state.reset != cut ||
                state.historyFrames != (cut ? 1u : 2u))
                throw std::runtime_error(name + " failed to draw with FSR 3.1. " + state.detail);
            const auto rays = pipeline.rayShadows();
            if (trace && !rays.drawn && cut && builds++ < 8)
                continue;
            const bool contact = effects.contactShadows.enabled && !trace;
            if (rays.drawn != trace ||
                (pipeline.shadowTechnique() == gpu::ShadowTechnique::rayTraced) != trace ||
                pipeline.contactShadows() != contact || pipeline.tracing() || rays.lamps ||
                (trace && (rays.triangles != 2 || !rays.bytes)) ||
                rays.reason.empty() != (trace || !effects.rayShadows.enabled))
                throw std::runtime_error(name + " selected unexpected shadows. " + std::string(rays.reason));
            break;
        }
        pipeline.capture(output / (name + ".png"));
    };
    draw("off");
    effects.shadows = true;
    draw("maps");
    effects.contactShadows = {.enabled = true, .length = .25f, .lamps = 0};
    draw("contacts");
    effects.rayShadows = {.enabled = true, .lamps = 0, .rays = 8};
    draw(config.softwareAdapter ? "fallback" : "on");
    draw("warm", false);
    card[3].x = -.4f;
    draw("moved");
    card[3].x = .4f;
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized");
    const auto technique = [&](const char* step, const char* label) {
        const bool rays = pipeline.shadowTechnique() == gpu::ShadowTechnique::rayTraced;
        std::printf("State upscale-rays %s %s%s: %s, %s\n", step, prefix.c_str(), label,
                    rays ? "upscale-rays" : "portable-fallback",
                    pipeline.upscaleState().active == gpu::UpscaleActive::fsr31 ? "FSR 3.1" : "another upscaler");
    };
    technique("on", "resized");
    effects.rayShadows.enabled = false;
    draw("disabled");
    technique("off", "disabled");
    if (config.softwareAdapter)
        return;
    effects.rayShadows.enabled = true;
    draw("again");
    technique("again", "again");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscaled shadows failed. %s\n", e.what());
    return 1;
}
