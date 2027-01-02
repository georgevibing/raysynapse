// SPDX-License-Identifier: MIT
// The first wire is narrower than one sample and centred between two
// pixels. Marking it should preserve its energy and the depth of the screen
// in front. Both instances share a draw range with an ordinary wide cap.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
constexpr float unit = 3.f / 256;

render::Scene wires(bool marked) {
    render::Scene scene;
    scene.materials = {{.name = "wire", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "screen", .base = {0, 1, 1, 1}, .unlit = true}};
    gpu::test::rectangle(scene, {80, 128}, {.1875f, 160}, 0, 1);
    gpu::test::rectangle(scene, {97, 44}, {44, 8}, 0, 0);
    gpu::test::rectangle(scene, {114.5f, 128}, {.375f, 160}, 0, 1);
    gpu::test::rectangle(scene, {150, 68}, {.25f, .375f}, 0, 2);
    gpu::test::rectangle(scene, {97, 128}, {84, 40}, .6f, 0);
    scene.nodes = {{"wire"}, {"copy"}, {"screen"}};
    scene.nodes[1].local[3].x = 160 * unit;
    scene.draws = {{0, 0, 0, 24, {-1.4f, -1, 0}, {-.4f, 1.1f, 0}},
                   {1, 0, 0, 24, {-1.4f, -1, 0}, {-.4f, 1.1f, 0}},
                   {2, 1, 24, 6, {-1.3f, -.2f, .6f}, {-.4f, .2f, .6f}}};
    if (!marked)
        scene.thin.clear();
    scene.updateWorld();
    return scene;
}

void check(const gpu::Config& config, const fs::path& output, unsigned samples, bool marked) {
    auto scene = wires(marked);
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .temporalScale = gpu::TemporalScale::percent67,
                            .temporalHistory = gpu::TemporalHistory::output});
    const auto profile = "thin-" + std::to_string(samples) + "-";
    std::printf("%s%s on %s\n", profile.c_str(), marked ? "marked" : "ordinary", pipeline.adapter().c_str());
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    auto view = gpu::test::camera(config);
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        const auto state = pipeline.temporalState();
        const bool scaled = view.sampling == render::Sampling::temporal;
        if (state.scale != (scaled ? gpu::TemporalScale::percent67 : gpu::TemporalScale::off) ||
            state.splitCoverage != (scaled && samples == 1 && !effects.continuousLighting) ||
            state.radialCoverage)
            throw std::runtime_error(profile + name + " unexpected foreground coverage");
        pipeline.capture(output / (profile + name + ".png"));
    };
    if (!marked) {
        draw("ordinary");
        return;
    }
    draw("marked");
    const auto last = scene.thin.back();
    scene.thin.pop_back();
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Accepted a resized width stream");
    } catch (const std::invalid_argument&) {
        scene.thin.push_back(last);
    }
    draw("recovered");
    // A material that may cut holes keeps the whole mesh in the ordinary pass. This one cuts none.
    scene.materials[0].cutoff = .5f;
    draw("off");
    scene.materials[0].cutoff = 0;
    draw("again");
    std::printf("State thin on %smarked, off %soff, again %sagain\n", profile.c_str(), profile.c_str(), profile.c_str());
    view.sampling = render::Sampling::temporal;
    draw("first");
    draw("hold");
    scene.nodes[0].local[3].x = 16 * unit;
    draw("move");
    scene.nodes[0].local[3].x = 0;
    view.cut = true;
    draw("reset");
    effects.continuousLighting = true;
    draw("continuous");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (unsigned samples : {1u, 4u}) {
        check(config, argv[2], samples, false);
        check(config, argv[2], samples, true);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Thin geometry test failed. %s\n", error.what());
    return 1;
}
