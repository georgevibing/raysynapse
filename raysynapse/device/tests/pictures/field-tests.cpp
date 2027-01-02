// SPDX-License-Identifier: MIT
#include "test-scene.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
#ifdef RAYSYNAPSE_GRAPH_TEST
constexpr bool graph = true;
#else
constexpr bool graph = false;
#endif

const gpu::Lighting light{.clear = {.025f, .05f, .08f, 1},
                          .ambient = glm::vec3(.08f),
                          .direction = {1, 0, 1},
                          .radiance = glm::vec3(3)};
const gpu::Effects plain{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};

gpu::Quality profile(unsigned samples) {
    return {.shadowResolution = 256,
            .sceneSamples = samples,
            .photometric = true,
            .virtualGeometry = 0,
            .occlusionCulling = false};
}

void reject(const char* label, auto action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(std::string("Accepted ") + label);
}

void field(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    auto options = profile(samples);
    options.field = {1, 257, graph};
    gpu::Pipeline pipeline(scene, config, options);
    auto view = gpu::test::camera(config);
    const auto prefix = (graph ? "graph-" : "field-") + std::to_string(samples) + "-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    const auto capture = [&](std::string name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const gpu::FieldFrame& request) {
        scene.updateWorld();
        pipeline.drawField(view, request, light, plain);
    };
    draw({});
    capture("bypass");

    // The dependency order runs backwards through this list. Dispatch 1
    // has one live lane in its last workgroup. All 257 must increment.
    using Access = gpu::FieldAccess;
    const gpu::FieldRange clear[]{{0, 1, Access::write}};
    const gpu::FieldRange add[]{{0, 1, Access::atomic}};
    const gpu::FieldRange finish[]{{0, 1}, {256, 1, Access::write}};
    const unsigned afterClear[]{2}, afterAdd[]{1};
    const gpu::FieldNode nodes[]{{2, 1, finish, afterAdd}, {1, 257, add, afterClear}, {0, 1, clear}};
    const std::array input{glm::vec4(.25f)};
    gpu::FieldFrame run{.inputs = input, .steps = graph ? 1u : 3u, .copy = {1, 255, 2}};
    if (graph) {
        run.passes = nodes;
        auto conflict = run;
        const gpu::FieldNode unordered[]{{1, 257, add}, {0, 1, clear}};
        conflict.passes = unordered;
        reject("unordered graph writes", [&] { draw(conflict); });
    }
    draw(run);
    capture("run");
    reject("duplicate tag", [&] { draw(run); });
    gpu::FieldFrame pause{.inputs = input, .steps = graph ? 1u : 0u, .copy = {2, 255, 2}};
    draw(pause);
    capture("paused");
    pause.reset = true;
    pause.copy.tag = 3;
    draw(pause);
    capture("reset");
    pause.copy.tag = 4;
    reject("fourth field copy", [&] { draw(pause); });

    std::array<glm::vec4, 2> data{};
    reject("short field destination", [&] { pipeline.pollField(1, std::span(data).first(1)); });
    reject("unknown field tag", [&] { pipeline.pollField(9, data); });
    const auto verify = [&](uint64_t tag, bool reset) {
        const auto first = reset || graph ? glm::vec4(0) : glm::vec4(6, 3, .75f, 0);
        const auto last = reset   ? glm::vec4(0)
                          : graph ? glm::vec4(257, .25f, 1, 1)
                                  : glm::vec4(6, 3, .75f, 3);
        if (data[0] != first || data[1] != last)
            throw std::runtime_error("Unexpected field snapshot for tag " + std::to_string(tag));
    };
    const auto read = [&](uint64_t tag, bool reset) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!pipeline.pollField(tag, data)) {
            if (std::chrono::steady_clock::now() > end)
                throw std::runtime_error("Field snapshot timed out");
            std::this_thread::yield();
        }
        verify(tag, reset);
    };
    read(3, true);
    read(2, false);
    read(1, false);
    reject("consumed field tag", [&] { pipeline.pollField(1, data); });
    view.width = 307;
    view.height = 209;
    pipeline.resize(view.width, view.height);
    draw(run); // Reuse tag 1 and poll before the capture can complete the frame.
    read(1, false);
    capture("resized");

    // The first run was the program on. A frame without it, then the same run from zero.
    view = gpu::test::camera(config);
    pipeline.resize(view.width, view.height);
    draw({});
    capture("off");
    run.reset = true;
    run.copy = {5, 255, 2};
    draw(run);
    read(5, false);
    capture("again");
    draw({});
    gpu::FieldFrame hold{.inputs = input, .steps = graph ? 1u : 0u};
    draw(hold); // Nothing steps. The records outlived the frame without the program.
    capture("kept");
    std::printf("State field-persistent on %srun, off %soff, again %sagain: %u, 0, %u steps\n", prefix.c_str(),
                prefix.c_str(), prefix.c_str(), run.steps, run.steps);

    // A snapshot on request, a frame without one and the next request. Only the values tell them apart.
    const auto snapshot = [&](const char* step, uint64_t tag) {
        hold.copy = tag ? gpu::FieldCopy{tag, 255, 2} : gpu::FieldCopy{};
        draw(hold);
        data.fill(glm::vec4(-1));
        unsigned pending = 0;
        if (tag) {
            if (pipeline.pollField(tag, data)) {
                verify(tag, false);
            } else {
                ++pending;
                if (data[0] != glm::vec4(-1) || data[1] != glm::vec4(-1))
                    throw std::runtime_error("A pending field snapshot wrote its destination");
                read(tag, false);
            }
        } else
            reject("field tag without a copy", [&] { pipeline.pollField(7, data); });
        capture(std::string("async-") + step);
        std::printf("State field-async %s %sasync-%s: %u elements copied, last value %.2f, pending at the first poll %u\n",
                    step, prefix.c_str(), step, tag ? 2u : 0u, data[1].x, pending);
    };
    snapshot("on", 6);
    snapshot("off", 0);
    snapshot("again", 7);
}

#ifndef RAYSYNAPSE_GRAPH_TEST
void resolve(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    // All application data is gone when the first draw starts.
    auto pipeline = [&] {
        std::array<render::Texture, 2> layers{};
        for (auto& map : layers)
            map = {"layer", 2, 2, 2, render::Format::srgb8, std::vector<uint8_t>(20)};
        layers[1].bytes[17] = 255;
        const uint8_t rgba[]{255, 0, 0, 255, 0, 0, 255, 255};
        const uint16_t half[]{0, 0, 0x3c00, 0x3c00};
        const gpu::ResolveTexture textures[]{{.layers = layers},
                                             {.width = 2, .height = 1, .rgba8 = rgba},
                                             {.width = 1, .height = 1, .rgba16f = half}};
        const gpu::ResolveSampler samplers[]{
            gpu::ResolveSampler::nearestClamp, gpu::ResolveSampler::linearRepeat,
            gpu::ResolveSampler::linearClamp, gpu::ResolveSampler::anisotropicRepeat};
        const gpu::ResolveProgram program{textures, samplers};
        auto options = profile(samples);
        options.resolve = &program;
        return std::make_unique<gpu::Pipeline>(scene, config, options);
    }();
    auto view = gpu::test::camera(config);
    const auto prefix = "resolve-" + std::to_string(samples) + "-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline->adapter().c_str());
    auto effects = plain;
    const auto draw = [&](std::string name) {
        scene.updateWorld();
        pipeline->draw(view, light, effects);
        pipeline->capture(output / (prefix + name + ".png"));
    };
    draw("off");
    effects.resolve.enabled = true;
    auto& args = effects.resolve.parameters;
    args[0].x = .75f;
    args[4].y = .25f;
    args[8].z = .0625f;
    draw("on");
    args[4].y = std::numeric_limits<float>::infinity();
    reject("nonfinite resolve parameter", [&] { pipeline->draw(view, light, effects); });
    args[4].y = 1.f;
    draw("changed");
    view.width = 307;
    view.height = 209;
    pipeline->resize(view.width, view.height);
    draw("resized");
    view = gpu::test::camera(config);
    pipeline->resize(view.width, view.height);
    effects.resolve = {};
    draw("restored");
}
#endif
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (unsigned samples : {1u, 4u}) {
        field(config, argv[2], samples);
#ifndef RAYSYNAPSE_GRAPH_TEST
        resolve(config, argv[2], samples);
#endif
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Field test failed. %s\n", error.what());
    return 1;
}
