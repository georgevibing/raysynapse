// SPDX-License-Identifier: MIT
// Fixed raster coverage control. One independent draw for each sheet.
#include <raysynapse/device/pipeline.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
constexpr unsigned width = 768, height = 192;

// Screen coordinates in pixels. The two triangles share one diagonal.
void sheet(render::Scene& scene, float left, float right, float y, float z, unsigned material) {
    const auto base = static_cast<std::uint32_t>(scene.vertices.size());
    const auto first = static_cast<std::uint32_t>(scene.indices.size());
    const auto x0 = (left - 384) / 64, x1 = (right - 384) / 64;
    const auto y0 = (96 - y - 32) / 64, y1 = (96 - y + 32) / 64;
    for (glm::vec2 uv : {glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1), glm::vec2(0, 1)})
        scene.vertices.push_back({{uv.x ? x1 : x0, uv.y ? y1 : y0, z}, {0, 0, 1}, uv,
                                  {1, 0, 0, 1}, glm::vec4(1)});
    for (unsigned i : {0u, 1u, 2u, 0u, 2u, 3u})
        scene.indices.push_back(base + i);
    scene.draws.push_back({0, material, first, 6, {x0, y0, z}, {x1, y1, z}});
}

render::Scene panel() {
    render::Scene scene;
    scene.preserveOpaqueOrder = true;
    scene.nodes.push_back({"Panel"});
    scene.textures.push_back({"Binary alpha", 2, 1, 1, render::Format::srgb8,
                              {255, 255, 255, 0, 255, 255, 255, 255}});
    scene.materials = {
        {.name = "Solid", .base = {.08f, .35f, .8f, 1}},
        {.name = "Cutout", .cutoff = .5f, .albedo = 0},
        {.name = "Blended", .base = {1, .2f, .1f, .5f}, .blend = true},
    };
    constexpr std::array counts{0, 1, 2, 3, 4, 8, 16, 32, 64};
    for (float y : {48.f, 144.f}) {
        for (unsigned i = 1; i < counts.size(); ++i) {
            const float x = 32 + 64.f * i;
            for (int j = 0; j < counts[i]; ++j) {
                const int depth = y == 48 ? j : counts[i] - 1 - j;
                sheet(scene, x - 24, x + 24, y, -.04f * depth, 0);
            }
        }
        // One cutout spans two probes at u=.25 and .75, with a solid behind.
        sheet(scene, 576, 704, y, -.1f, 0);
        sheet(scene, 576, 704, y, 0, 1);
        sheet(scene, 712, 760, y, -.1f, 0);
        sheet(scene, 712, 760, y, 0, 2);
        sheet(scene, 712, 760, y, .1f, 2);
        // Pixel 8 has two covered lanes under the standard 4x sample pattern.
        sheet(scene, 8.5f, 16, y, 0, 0);
    }
    scene.updateWorld();
    return scene;
}

struct Probe {
    render::Scene scene = panel();
    gpu::Pipeline pipeline;

    Probe(const fs::path& shaders, unsigned samples)
        : pipeline(scene, {.width = width, .height = height, .shaderDirectory = shaders, .canvas = "#probe", .repeatable = true},
                   {.sceneSamples = samples, .photometric = true,
                    .sampleCutouts = samples == 4, .layerInspection = true}) {
        std::cout << samples << "x " << pipeline.adapter() << '\n';
    }

    void draw(unsigned phase) {
        const render::ViewInput view{
            .camera = {{0, 0, 3}, {0, 0, -1}, 1, float(width) / height, .1f, 10, {0, 1, 0}, 3},
            .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false};
        gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .shadows = false};
        if (phase == 1)
            effects.finish.debug = gpu::Finish::layers;
        pipeline.draw(view, {}, effects);
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE int drawPanel(unsigned samples, unsigned phase) try {
    static Probe probe("/shaders", samples);
    probe.draw(phase);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
#else
int main(int argc, char** argv) try {
    if (argc != 2)
        throw std::invalid_argument("Usage: layer-check <new directory>");
    const fs::path out(argv[1]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    constexpr std::array names{"before", "layers", "after"};
    for (unsigned samples : {1u, 4u}) {
        Probe probe(fs::absolute(argv[0]).parent_path() / "shaders", samples);
        for (unsigned i = 0; i < names.size(); ++i) {
            probe.draw(i);
            probe.pipeline.capture(out / (std::to_string(samples) + "-" + names[i] + ".png"));
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
