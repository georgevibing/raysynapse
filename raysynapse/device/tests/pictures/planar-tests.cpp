// SPDX-License-Identifier: MIT
// Same scene as reflection-tests.cpp. A planar mirror shows the current
// marker on the first frame and on the frame in which it moves.
#include "reflection-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
using Technique = gpu::ReflectionTechnique;
using Level = gpu::ReflectionQuality;
using Scale = gpu::TemporalScale;

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::markerOverFloor();
    const gpu::ReflectionPlane floor{.center = {0, -.55f, .25f}, .halfExtent = {2.5f, 1.75f}};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .screenReflections = true,
                            .temporalScale = Scale::percent67,
                            .temporalHistory = gpu::TemporalHistory::output,
                            .reflectionPlanes = {&floor, 1}});
    std::printf("%u-sample planar reflections on %s\n", samples, pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name, bool right, Technique expected, bool moving = false) {
        scene.nodes[1].local[3].x = right ? .52f : -.52f;
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        const auto state = pipeline.reflectionState();
        const auto scale = view.sampling == render::Sampling::temporal ? Scale::percent67 : Scale::off;
        if (state.technique != expected || state.plane != (expected == Technique::planar ? 0u : UINT32_MAX) ||
            state.draws != (expected == Technique::off ? 0u : 1u) || state.movingMirror != moving ||
            state.glassFallback || state.probe || state.missingMirrorBytes || pipeline.temporalState().scale != scale)
            throw std::runtime_error(std::string("Unexpected planar reflection state in ") + name +
                                     " technique " + gpu::reflectionName(state.technique) + " moving " +
                                     std::to_string(state.movingMirror));
        pipeline.capture(output / ("planar-" + std::to_string(samples) + "-" + name + ".png"));
    };
    draw("off", false, Technique::off);
    effects.reflections = 1;
    effects.screenReflections.quality = Level::low;
    draw("fallback", false, Technique::screen);
    effects.screenReflections.quality = Level::high;
    draw("first", false, Technique::planar);
    draw("move", true, Technique::planar);
    effects.screenReflections.quality = Level::medium;
    draw("compact", true, Technique::planar);

    effects.screenReflections.quality = Level::high;
    view.sampling = render::Sampling::temporal;
    pipeline.reset();
    draw("start", false, Technique::planar);
    draw("hold", false, Technique::planar);
    draw("shift", true, Technique::planar, samples == 1);
    draw("settled", true, Technique::planar);
    pipeline.reset();
    draw("reset", false, Technique::planar);
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized", true, Technique::planar);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u})
        check(config, argv[2], samples);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Planar reflections: %s\n", e.what());
    return 1;
}
