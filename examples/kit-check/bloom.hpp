// SPDX-License-Identifier: MIT
// kit-check --bloom: the bloom pyramid (Finish::bloomFilter pyramid) on the GPU.
// A one-pixel emitter on black moves right by 1/8 pixel a frame for 32 frames. The same
// pan is drawn without bloom, with the original local filter and with the pyramid, on
// every resolve program (1x, 4x, the atmosphere, both) and every output route of the
// pyramid (manual SDR, automatic exposure, HDR output, a render target). check.mjs
// --bloom compares the halo energy of each frame. See docs/finish.md#bloom-pyramid.
#pragma once
#include <engine/device/pipeline.hpp>
#include <engine/render/atmosphere.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>

#include <array>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <cstdio>
#include <memory>
#include <string>

namespace bloomcheck {
using namespace engine;
namespace fs = std::filesystem;
enum Filter { none, local, pyramid };
enum Route { manual, automatic, hdr, target, flat, metered, refused };
enum Setup { base, fourSamples, atmosphere, atmosphereFour, plain }; // plain: no Quality::bloomPyramid
struct Step {
    const char* name;
    Filter filter;
    Route route;
    Setup setup;
    int frames = 32;
    int size = 1; // Emitter side: 0 is 0.375 pixels, 1 one pixel, 2 two pixels. The same light in each.
};
constexpr std::array sides{.375f, 1.f, 2.f};
constexpr float strength = .5f; // Finish::bloom of both filters: the pyramid mixes in 1/8 of its blur.

struct Check {
    static constexpr std::array steps{
        Step{"pan-1x-off", none, manual, base},
        Step{"pan-1x-local", local, manual, base},
        Step{"pan-1x-pyramid", pyramid, manual, base},
        Step{"pan-1x-pyramid-auto", pyramid, automatic, base},
        Step{"pan-1x-pyramid-hdr", pyramid, hdr, base},
        Step{"pan-1x-off-target", none, target, base},
        Step{"pan-1x-pyramid-target", pyramid, target, base},
        Step{"pan-4x-off", none, manual, fourSamples},
        Step{"pan-4x-local", local, manual, fourSamples},
        Step{"pan-4x-pyramid", pyramid, manual, fourSamples},
        Step{"pan-4x-pyramid-auto", pyramid, automatic, fourSamples},
        Step{"pan-4x-pyramid-hdr", pyramid, hdr, fourSamples},
        Step{"pan-4x-off-target", none, target, fourSamples},
        Step{"pan-4x-pyramid-target", pyramid, target, fourSamples},
        Step{"pan-sky-off", none, manual, atmosphere},
        Step{"pan-sky-local", local, manual, atmosphere},
        Step{"pan-sky-pyramid", pyramid, manual, atmosphere},
        Step{"pan-sky-pyramid-auto", pyramid, automatic, atmosphere},
        Step{"pan-sky4-off", none, manual, atmosphereFour},
        Step{"pan-sky4-local", local, manual, atmosphereFour},
        Step{"pan-sky4-pyramid", pyramid, manual, atmosphereFour},
        Step{"pan-sky4-pyramid-auto", pyramid, automatic, atmosphereFour},
        // Reserving the pyramid changes nothing for the other filters: byte for byte the same as above.
        Step{"plain-off", none, manual, plain},
        Step{"plain-local", local, manual, plain},
        // Automatic exposure meters the light before bloom: the same gain with and without the pyramid.
        Step{"meter-off", none, metered, base},
        Step{"meter-local", local, metered, base},
        Step{"meter-pyramid", pyramid, metered, base},
        // Rasterized squares of other sizes, with the light of the one-pixel square.
        Step{"size0.375-1x-off", none, manual, base, 32, 0},
        Step{"size0.375-1x-pyramid", pyramid, manual, base, 32, 0},
        Step{"size0.375-4x-off", none, manual, fourSamples, 32, 0},
        Step{"size0.375-4x-pyramid", pyramid, manual, fourSamples, 32, 0},
        Step{"size2-1x-off", none, manual, base, 32, 2},
        Step{"size2-1x-pyramid", pyramid, manual, base, 32, 2},
        Step{"size2-4x-off", none, manual, fourSamples, 32, 2},
        Step{"size2-4x-pyramid", pyramid, manual, fourSamples, 32, 2},
        Step{"flat-off", none, flat, base, 3},
        Step{"flat-pyramid", pyramid, flat, base, 3},
        Step{"refused", pyramid, refused, base, 1},
    };
    static constexpr unsigned width = 960, height = 540;
    render::Scene scene;
    int cardNode = 0;
    std::array<int, 3> emitterNodes{};
    fs::path root;
    bool debug = false;
    Setup current = base;
    std::unique_ptr<render::atmosphere::Atlas> air;
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Hud hud;
    std::string refusals;

    Check(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto glow = [&](const char* name, glm::vec3 emissive) {
            return b.material({.name = name, .base = {0, 0, 0, 1}, .emissive = emissive, .roughness = 1});
        };
        cardNode = int(b.mesh(b.geometry(render::plane(12, 12)), glow("Card", glm::vec3(.5f)), glm::mat4(1)).index());
        // One pixel wide at the camera below: 2 * 5 * tan(0.4) / 540 metres.
        for (std::size_t s = 0; s < sides.size(); ++s) {
            const float side = sides[s] * pixel;
            emitterNodes[s] = int(b.mesh(b.geometry(render::plane(side, side)), glow("Emitter", glm::vec3(64 / (sides[s] * sides[s]))),
                                         glm::translate(glm::mat4(1), {0, 0, .04f})).index());
        }
        scene = b.finish();
        use(base);
    }
    static constexpr float pixel = 10.f * 0.42279322f / float(height); // tan(0.4) = 0.42279322
    void use(Setup setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset();
        gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view"};
        config.debug = debug;
        config.offscreenClear = {0, 0, 0, 1};
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.bloomPyramid = setup != plain;
        if (setup == fourSamples || setup == atmosphereFour)
            quality.sceneSamples = 4;
        if (setup == atmosphere || setup == atmosphereFour) {
            if (!air)
                air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
            quality.atmosphere = air.get();
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        current = setup;
    }
    void refuse(const char* what, auto&& attempt) {
        try {
            attempt();
            refusals += std::string(what) + ": accepted\n";
        } catch (const std::invalid_argument& e) {
            refusals += std::string(what) + ": " + e.what() + "\n";
        }
    }
    void draw(const Step& step, int i) {
        use(step.setup);
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.ambient = glm::vec3(0);
        light.radiance = glm::vec3(0); // A black sky with the atmosphere.
        light.direction = glm::normalize(glm::vec3(.3f, .4f, -.5f));
        light.exposure = 1;
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.finish = {.bloom = step.filter == none ? 0.f : strength};
        effects.finish.bloomFilter = step.filter == pyramid ? gpu::BloomFilter::pyramid : gpu::BloomFilter::local;
        render::ViewInput view{.camera = {glm::vec3(0, 0, 5), {0, 0, -1}, .8f, float(width) / height, .1f, 40},
                               .width = width, .height = height, .sampling = render::Sampling::single,
                               .jitter = false, .cut = i == 0};
        auto& emitter = scene.nodes[std::size_t(emitterNodes[std::size_t(step.size)])];
        for (auto& n : scene.nodes)
            n.visible = false;
        if (step.route == refused) {
            refusals.clear();
            refuse("no reservation", [&] {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view"};
                pipeline.reset();
                gpu::Pipeline plain(scene, config, {.photometric = true, .outputPass = true});
                plain.draw(view, light, effects);
            });
            refuse("no output pass", [&] {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view"};
                gpu::Quality quality{.photometric = true};
                quality.bloomPyramid = true;
                gpu::Pipeline plain(scene, config, quality);
            });
            use(base);
            refuse("coverage", [&] {
                auto both = effects;
                both.finish.coverageBloom = true;
                pipeline->draw(view, light, both);
            });
            refuse("measurement", [&] {
                auto both = effects;
                both.measurement = gpu::Measurement::exposed;
                pipeline->draw(view, light, both);
            });
            return;
        }
        if (step.route == flat) {
            scene.nodes[std::size_t(cardNode)].visible = true;
        } else {
            scene.nodes[std::size_t(cardNode)].visible = step.route == metered;
            emitter.visible = true;
            // A quarter pixel off the pixel grid at frame 0, then 1/8 pixel right a frame.
            const float x = (-240.f + .25f + float(i) / 8.f) * pixel, y = 30.25f * pixel;
            emitter.local = emitter.world = glm::translate(glm::mat4(1), {x, y, .04f});
        }
        if (step.route == metered)
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
        if (step.route == automatic) {
            // The automatic path at a fixed gain of 1: the metered scene is clamped to EV100 -0.263.
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .minimum = -.2631f, .maximum = -.2630f,
                                .seconds = 1 / 60.f};
        }
        if (i == 0)
            pipeline->setOutput(step.route == hdr ? gpu::Output{.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203}
                                                  : gpu::Output{});
        if (step.route == target) {
            const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
            if (i == 0)
                pipeline->setTargets(std::span(&shape, 1));
            hud.clear();
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->setHud({});
            pipeline->renderTo(0, view, light, effects);
            pipeline->present(hud);
            return;
        }
        if (i == 0)
            pipeline->setTargets({});
        pipeline->setHud({});
        pipeline->draw(view, light, effects);
    }
    std::string output() const {
        if (!pipeline)
            return "null";
        const auto o = pipeline->output();
        const auto r = pipeline->exposure();
        char text[200];
        std::snprintf(text, sizeof(text), R"({"hdr":%s,"gain":%.8g})", o.hdr ? "true" : "false", r ? r->gain : 0.);
        return text;
    }
    std::string refusalJson() const {
        std::string quoted;
        for (const char c : refusals)
            quoted += c == '"' ? std::string("\\\"") : c == '\n' ? std::string("\\n") : std::string(1, c);
        return "\"" + quoted + "\"";
    }
};
} // namespace bloomcheck
