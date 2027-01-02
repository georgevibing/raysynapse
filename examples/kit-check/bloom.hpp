// SPDX-License-Identifier: MIT
// kit-check --bloom: the bloom pyramid (Finish::bloomFilter pyramid) on the GPU.
// A one-pixel emitter on black moves right by 1/8 pixel a frame for 32 frames. The same
// pan is drawn without bloom, with the original local filter and with the pyramid, on
// every resolve program (1x, 4x, the atmosphere, both) and every output route of the
// pyramid (manual SDR, automatic exposure, HDR output, a render target). check.mjs
// --bloom compares the halo energy of each frame. See docs/finish.md#bloom-pyramid.
// The sharp steps draw slanted edges and thin lines with and without Finish::sharpen.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/emitter.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <array>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace bloomcheck {
using namespace raysynapse;
namespace fs = std::filesystem;
enum Filter { none, local, pyramid };
// lifetime: the pyramid, then the local filter while the view is resized and resized back, then the
// pyramid again. switching: a pan that selects the 4x profile at frame 8 and the 1x one at frame 24.
// sun: the atmosphere with the sun disk in view.
enum Route { manual, automatic, hdr, target, flat, metered, refused, lifetime, switching, sun, edges, edgesAuto, edgesTarget };
// plain: no Quality::bloomPyramid. alternate: 1x with a prepared 4x profile (Quality::alternateRaster).
enum Setup { base, fourSamples, atmosphere, atmosphereFour, plain, alternate };
struct Step {
    const char* name;
    Filter filter;
    Route route;
    Setup setup;
    int frames = 32;
    // Emitter: a square of sides[size] pixels, or 5 for a sphere 0.4 pixels across drawn with
    // render::filterEmissiveSphere. The same light in each.
    int size = 1;
    float sharpen = 0; // Finish::sharpen
};
constexpr std::array sides{.375f, 1.f, 2.f, .5f, .75f};
constexpr int filtered = 5;
constexpr gpu::RasterProfile oneSample{1, 1024}, fourSample{4, 1024};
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
        Step{"size0.5-1x-off", none, manual, base, 32, 3},
        Step{"size0.5-1x-pyramid", pyramid, manual, base, 32, 3},
        Step{"size0.5-4x-off", none, manual, fourSamples, 32, 3},
        Step{"size0.5-4x-pyramid", pyramid, manual, fourSamples, 32, 3},
        Step{"size0.75-1x-off", none, manual, base, 32, 4},
        Step{"size0.75-1x-pyramid", pyramid, manual, base, 32, 4},
        Step{"size0.75-4x-off", none, manual, fourSamples, 32, 4},
        Step{"size0.75-4x-pyramid", pyramid, manual, fourSamples, 32, 4},
        Step{"filtered-1x-off", none, manual, base, 32, filtered},
        Step{"filtered-1x-pyramid", pyramid, manual, base, 32, filtered},
        Step{"filtered-4x-off", none, manual, fourSamples, 32, filtered},
        Step{"filtered-4x-pyramid", pyramid, manual, fourSamples, 32, filtered},
        // The prepared 1x and 4x profiles switched in the middle of a pan, both ways.
        Step{"switch-off", none, switching, alternate},
        Step{"switch-pyramid", pyramid, switching, alternate},
        // A replaced linear image: the pyramid must not read the one it was made for.
        Step{"lifetime", pyramid, lifetime, base, 5},
        Step{"sun-off", none, sun, atmosphere, 3},
        Step{"sun-local", local, sun, atmosphere, 3},
        Step{"sun-pyramid", pyramid, sun, atmosphere, 3},
        Step{"flat-off", none, flat, base, 3},
        Step{"flat-pyramid", pyramid, flat, base, 3},
        Step{"sharp-off", none, edges, fourSamples, 3},
        Step{"sharp-half", none, edges, fourSamples, 3, 1, .5f},
        Step{"sharp-full", none, edges, fourSamples, 3, 1, 1},
        Step{"sharp-auto", none, edgesAuto, fourSamples, 3, 1, 1},
        Step{"sharp-target-off", none, edgesTarget, fourSamples, 3},
        Step{"sharp-target", none, edgesTarget, fourSamples, 3, 1, 1},
        Step{"sharp-flat", none, flat, base, 3, 1, 1},
        Step{"refused", pyramid, refused, base, 1},
    };
    static constexpr unsigned width = 960, height = 540;
    render::Scene scene;
    int cardNode = 0;
    std::vector<int> edgeNodes;
    std::array<int, sides.size() + 1> emitterNodes{};
    unsigned sphereDraw = 0;
    // Draws the sphere emitter through render::filterEmissiveSphere, as a game would.
    struct Filtered : render::ScenePolicy {
        unsigned draw = UINT32_MAX;
        glm::vec3 centre{};
        float radius = 0;
        mutable const render::FrameView* view = nullptr;
        void begin(const render::FrameView& v, const render::Frustum&) const { view = &v; }
        void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
            if (id == draw && view)
                render::filterEmissiveSphere(style, *view, centre, radius);
        }
    };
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
        // A sphere 0.4 pixels across: its disc holds the light of the one-pixel square.
        constexpr float radius = .2f;
        emitterNodes[filtered] = int(b.mesh(b.geometry(render::sphere(radius * pixel, 16, 8)),
                                            glow("Sphere", glm::vec3(64 / (3.14159265f * radius * radius))),
                                            glm::translate(glm::mat4(1), {0, 0, .04f})).index());
        // Slanted sheets and thin bars, coloured and grey, for sharpening.
        const auto sheet = [&](glm::vec3 light, glm::vec2 size, glm::vec3 at, float turn) {
            edgeNodes.push_back(int(b.mesh(b.geometry(render::plane(size.x, size.y)), glow("Edge", light),
                                           glm::rotate(glm::translate(glm::mat4(1), at), turn, glm::vec3(0, 0, 1))).index()));
        };
        sheet(glm::vec3(.5f), {2, 1.4f}, {-1.6f, .5f, .01f}, .3f);
        sheet({.8f, .3f, .1f}, {1.5f, 1.1f}, {1.4f, .6f, .02f}, -.2f);
        for (int k = 0; k < 8; ++k)
            sheet(glm::vec3(.05f + .06f * float(k)), {1.4f * pixel, 2.2f}, {-2.4f + .7f * float(k), -1.1f, .03f}, .05f + .04f * float(k));
        scene = b.finish();
        for (unsigned d = 0; d < scene.draws.size(); ++d)
            if (int(scene.draws[d].node) == emitterNodes[filtered])
                sphereDraw = d;
        use(base);
    }
    static constexpr float pixel = 10.f * 0.42279322f / float(height); // tan(0.4) = 0.42279322
    void use(Setup setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset();
        gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        config.offscreenClear = {0, 0, 0, 1};
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.bloomPyramid = setup != plain;
        if (setup == fourSamples || setup == atmosphereFour)
            quality.sceneSamples = 4;
        if (setup == alternate)
            quality.alternateRaster = fourSample;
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
        const bool sharp = step.route == edges || step.route == edgesAuto || step.route == edgesTarget;
        if (sharp)
            light.clear = {.12f, .13f, .15f, 1};
        if (step.route == sun) {
            // A day sky with the sun disk a little above the middle of the view.
            light.radiance = glm::vec3(3.4f, 3.1f, 2.7f);
            light.direction = glm::normalize(glm::vec3(.05f, .08f, -1));
        }
        light.exposure = 1;
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.finish = {.bloom = step.filter == none ? 0.f : strength};
        effects.finish.bloomFilter = step.filter == pyramid ? gpu::BloomFilter::pyramid : gpu::BloomFilter::local;
        effects.finish.sharpen = step.sharpen;
        unsigned viewWidth = width, viewHeight = height;
        if (step.route == lifetime) {
            // Frame 0 the pyramid, 1 to 3 the local filter at full size, at two thirds and back, 4 the pyramid.
            if (i >= 1 && i <= 3)
                effects.finish.bloomFilter = gpu::BloomFilter::local;
            if (i == 2)
                viewWidth = width * 2 / 3, viewHeight = height * 2 / 3;
            pipeline->resize(viewWidth, viewHeight);
        }
        render::ViewInput view{.camera = {glm::vec3(0, 0, 5), {0, 0, -1}, .8f, float(width) / height, .1f, 40},
                               .width = viewWidth, .height = viewHeight, .sampling = render::Sampling::single,
                               .jitter = false, .cut = i == 0};
        auto& emitter = scene.nodes[std::size_t(emitterNodes[std::size_t(step.size)])];
        for (auto& n : scene.nodes)
            n.visible = false;
        if (step.route == refused) {
            refusals.clear();
            refuse("no reservation", [&] {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
                pipeline.reset();
                gpu::Pipeline plain(scene, config, {.photometric = true, .outputPass = true});
                plain.draw(view, light, effects);
            });
            refuse("no output pass", [&] {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
                gpu::Quality quality{.photometric = true};
                quality.bloomPyramid = true;
                gpu::Pipeline plain(scene, config, quality);
            });
            use(base);
            refuse("sharpen without the output pass", [&] {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
                pipeline.reset();
                gpu::Pipeline plain(scene, config, {.photometric = true});
                gpu::Effects only{.finish = {.sharpen = .5f}};
                plain.draw(view, light, only);
            });
            use(base);
            refuse("sharpen while measuring", [&] {
                gpu::Effects only{.measurement = gpu::Measurement::exposed};
                only.finish.sharpen = .5f;
                pipeline->draw(view, light, only);
            });
            refuse("sharpen 1.5", [&] { pipeline->draw(view, light, gpu::Effects{.finish = {.sharpen = 1.5f}}); });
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
            refuse("measurement at bloom 0", [&] { // bloom 0 turns the pyramid off
                auto both = effects;
                both.measurement = gpu::Measurement::exposed;
                both.finish.bloom = 0;
                pipeline->draw(view, light, both);
            });
            return;
        }
        if (sharp) {
            for (const int n : edgeNodes)
                scene.nodes[std::size_t(n)].visible = true;
        } else if (step.route == flat) {
            scene.nodes[std::size_t(cardNode)].visible = true;
        } else if (step.route != sun) {
            scene.nodes[std::size_t(cardNode)].visible = step.route == metered;
            emitter.visible = true;
            // A quarter pixel off the pixel grid at frame 0, then 1/8 pixel right a frame. The lifetime
            // step ends where the pan's frame 16 is.
            const int phase = step.route == lifetime ? (i == 4 ? 16 : 0) : i;
            const float x = (-240.f + .25f + float(phase) / 8.f) * pixel, y = 30.25f * pixel;
            emitter.local = emitter.world = glm::translate(glm::mat4(1), {x, y, .04f});
        }
        if (step.route == switching && (i == 0 || i == 8 || i == 24)) {
            if (!pipeline->selectRaster(i == 8 ? fourSample : oneSample))
                throw std::runtime_error("The prepared raster profile was not selected");
        }
        if (step.route == metered)
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
        if (step.route == automatic || step.route == lifetime || step.route == edgesAuto) {
            // The automatic path at a fixed gain of 1: the metered scene is clamped to EV100 -0.263.
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .minimum = -.2631f, .maximum = -.2630f,
                                .seconds = 1 / 60.f};
        }
        if (i == 0)
            pipeline->setOutput(step.route == hdr ? gpu::Output{.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203}
                                                  : gpu::Output{});
        if (step.route == target || step.route == edgesTarget) {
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
        if (step.size == filtered)
            pipeline->draw(view, light, effects,
                           Filtered{.draw = sphereDraw, .centre = glm::vec3(emitter.world[3]), .radius = .2f * pixel});
        else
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
