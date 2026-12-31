// SPDX-License-Identifier: MIT
// One mesh cut changes at the same error threshold when FSR shrinks the
// camera. Its vertex colours differ from the ordinary level fallback.
#include "../tests/vulkan/cluster-panel.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace fs = std::filesystem;
using Mode = gpu::UpscaleMode;
constexpr gpu::Upscale request(Mode mode) {
    return {mode, gpu::UpscaleTechnique::fsr};
}

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes.resize(1);
    scene.nodes[0].local = glm::mat4(1);
    scene.draws.resize(1);
    scene.materials = {{.name = "panel", .base = glm::vec4(1), .unlit = true}};
    for (auto& vertex : scene.vertices)
        vertex.color = {0, 0, 1, 1};
    scene.clusters.meshes = {gpu::test::clusterPanel()};
    scene.clusters.draws = {0};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .sunCache = false,
                            .upscale = request(Mode::off)});
    pipeline.setSunCascades(1, 5);
    const std::string prefix = reverse ? "upscale-clusters-reverse-" : "upscale-clusters-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.reflections = 0, .shadows = true};
    unsigned frame = 0;
    const auto draw = [&](const char* name, float error, bool fsr, bool cut = true) {
        view.sampling = fsr ? render::Sampling::temporal : render::Sampling::single;
        view.time = float(++frame) / 60;
        view.cut = cut;
        scene.updateWorld();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, gpu::test::PanelCut{.error = error}, nullptr, &stats);
            const auto& up = pipeline.upscaleState();
            const bool coming = gpu::test::clustersComing(pipeline);
            if (!up.preparing && !coming && stats.views) {
                const auto size = [&](unsigned pixels) { return fsr ? 2 * pixels / 3 : pixels; };
                if (up.heldLastPicture || up.requested != request(fsr ? Mode::quality : Mode::off) ||
                    up.active != (fsr ? gpu::UpscaleActive::fsr31 : gpu::UpscaleActive::off) ||
                    up.reason != gpu::UpscaleReason::none || up.width != size(view.width) ||
                    up.height != size(view.height) || up.outputWidth != view.width ||
                    up.outputHeight != view.height ||
                    (fsr && (!up.gpuBytes || !up.historyFrames || up.reset != cut)))
                    throw std::runtime_error(prefix + name + " unexpected FSR mode or sampling grid");
                break;
            }
            if (!(up.preparing || coming) || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " failed to prepare FSR 3.1. " + up.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        pipeline.capture(output / (prefix + name + ".png"));
        const auto geometry = pipeline.virtualGeometry();
        if (geometry.technique != gpu::GeometryTechnique::clusters || geometry.draws != unsigned(error > 0) ||
            !geometry.capacity || geometry.failed || geometry.missing || !geometry.error.empty())
            throw std::runtime_error(prefix + name + " missing a cluster draw or page. " + geometry.reason +
                                     geometry.error);
    };

    // Projected error .05 * height / (3 - 1.42) changes from 8.10
    // display pixels to 5.38 render pixels at the two-thirds setting.
    constexpr float threshold = 6.75f;
    draw("native", threshold, false);
    pipeline.setUpscale(request(Mode::quality));
    draw("scaled", threshold, true);
    draw("fine", 1, true);
    draw("held", 1, true, false);
    draw("ordinary", 0, true);
    scene.nodes[0].local[3].x = .6f;
    draw("moved", 1, true);
    scene.nodes[0].local[3].x = 0;
    draw("restored", 1, true);
    pipeline.setUpscale(request(Mode::off));
    draw("disabled", threshold, false);
    pipeline.setUpscale(request(Mode::quality));
    draw("again", threshold, true);
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized", 1, true);
    draw("warm", 1, true, false);
    const auto g = pipeline.virtualGeometry();
    if (!g.used || !g.working || !g.clusters || !g.triangles || !pipeline.shadowStats().sunCascades)
        throw std::runtime_error(prefix + "missing cluster residency, draw counters or shadow pages");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscale cluster test failed. %s\n", e.what());
    return 1;
}
