// SPDX-License-Identifier: MIT
// A host surface looks through to two half-walls 60 cm behind it. The
// camera shader samples both the colour copy and the distance texture.
#include "../tests/vulkan/reflection-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = engine::gpu;
namespace fs = std::filesystem;

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "left", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "right", .base = {0, 1, 0, 1}, .unlit = true},
                       {.name = "window", .shader = 0, .displacement = .5f}};
    for (unsigned i = 0; i < 2; ++i) {
        auto& wall = scene.nodes[i].local;
        wall = glm::mat4(1);
        wall[0][0] = .9375f;
        wall[1][1] = .9375f;
        wall[3].x = i ? .9375f : -.9375f;
    }
    glm::mat4 window(1);
    window[0][0] = 1.2f;
    window[1][1] = .9f;
    window[3].z = .6f;
    scene.nodes.push_back({"window", -1, window});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .occlusionCulling = false,
                            .layerInspection = true,
                            .shaders = {"window_view"}});
    std::printf("Host scene lookups %ux on %s\n", samples, pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name, float mode, float shift = 0) {
        scene.materials[2].parameters = {mode, 0, 0, shift};
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        pipeline.capture(output / ("behind-" + std::to_string(samples) + "-" + name + ".png"));
    };
    scene.nodes[2].visible = false;
    draw("wall", 0);
    scene.nodes[2].visible = true;
    draw("through", 0);
    draw("offset", 1);
    draw("along", 2);
    draw("distance", 3);
    draw("moved", 3, .5f);
    // Counting the surfaces needs no copy of the scene, so the window draws with the rest.
    effects.finish.debug = gpu::Finish::layers;
    draw("layers", 0);
    effects.finish = {};
    scene.materials[1].base = {0, 0, 1, 1};
    draw("blue", 1);
    scene.materials[1].base = {0, 1, 0, 1};
    draw("restored", 1);
    // A 16-bit float holds every second millimetre at 3 m. The two halves of a distance together tell these apart.
    scene.nodes[0].local[3].z = -.0007f;
    scene.nodes[1].local[3].z = -.0012f;
    draw("fine", 4);
}

// A metal floor whose shader looks behind itself shows the marker above it. So it does when a player turns the
// reflections on during play, and when the view gave up their images in between.
void reflects(const gpu::Config& config, const fs::path& output, unsigned samples) {
    using Technique = gpu::ReflectionTechnique;
    auto scene = gpu::test::markerOverFloor();
    scene.materials[0].shader = 0;
    scene.materials[0].parameters = {6, 0, 0, 0};
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    for (const bool always : {true, false}) {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = samples,
                                .photometric = true,
                                .occlusionCulling = false,
                                .shaders = {"window_view"},
                                .screenReflections = true,
                                .reflectionTechnique = Technique::screen});
        gpu::Effects effects{.indirect = 0, .shadows = false};
        const auto draw = [&](const char* name, bool on) {
            effects.reflections = on ? 1.f : 0.f;
            for (unsigned i = 0; i < 3; ++i)
                pipeline.draw(view, light, effects);
            if (pipeline.reflectionState().technique != (on ? Technique::screen : Technique::off))
                throw std::runtime_error(std::string("Unexpected reflections in ") + name);
            pipeline.capture(output / ("behind-" + std::to_string(samples) + "-" + name + ".png"));
        };
        draw(always ? "mirror" : "mirror-off", always);
        draw(always ? "mirror-always" : "mirror-later", true);
        if (always)
            continue;
        pipeline.selectViews({});
        draw("mirror-without", false);
        pipeline.selectViews({.screenReflections = true});
        draw("mirror-again", true);
    }
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u}) {
        check(config, argv[2], samples);
        reflects(config, argv[2], samples);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Scene lookup test failed. %s\n", error.what());
    return 1;
}
