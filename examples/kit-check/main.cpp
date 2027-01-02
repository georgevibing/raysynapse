// SPDX-License-Identifier: MIT
// GPU check for host surface shaders and HUD text. Draws fixed frames that check.mjs
// compares. A dissolved object must leave the same image as a hidden one.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/text/hud.hpp>
#include "occlusion.hpp"
#include "bloom.hpp"

#include "cost.hpp"
#include "receiver.hpp"
#include "temporal.hpp"
#include "terrain.hpp"
#include "vertex.hpp"
#include "baked.hpp"
#include "shade.hpp"
#include "rays.hpp"
#include "sky.hpp"
#include "hud-check.hpp"
#include "views.hpp"
#include "focus.hpp"
#include "marks.hpp"
#include "clusters.hpp"
#include "cluster-layer.hpp"
#include "culling.hpp"
#include "scroll.hpp"
#include "edits.hpp"
#include "dense-light.hpp"
#include "behind.hpp"
#include "kept.hpp"
#include "painted.hpp"
#include "panes.hpp"
#include "vectors.hpp"
#include "fog.hpp"
#include "indirect.hpp"
#include "indirect-images.hpp"
#include "options.hpp"
#include "reflect.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <raysynapse/render/profile.hpp>
#include <webgpu/webgpu.h>
#endif
#include "lobe-coat.hpp"
#include "lobe-eye.hpp"
#include "lobe-hair.hpp"
#include "lobe-scatter.hpp"
#ifndef __EMSCRIPTEN__
#include "coat-scene.hpp" // Writes pictures to files.
#include "skin-scene.hpp"
#include "eye-scene.hpp"
#include "hair-scene.hpp"
#include "motion-scene.hpp"
#endif
#include "dense-scene.hpp"
#include "lobe-occlusion.hpp"
#include "lobe-skin.hpp"
#include "lobe-terrain.hpp"
#include "lobes.hpp"
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
#include "dense-light-cost.hpp"
#endif
#include "lamps.hpp" // Last. Its timer brings in windows.h, which turns `small` and `near` into macros.

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;
// In draw order. Names become file names.
constexpr std::array frames{"whole", "half", "gone",  "hidden", "stock",    "toon", "cut", "cut-discard", "strands",
                            "text",  "late", "flood", "after",  "feed",  "loading", "device"};
enum Frame { whole, half, gone, hidden, stock, toon, cut, cutDiscard, strands, withText, late, flood, after, feed, loading, forward };

std::vector<std::byte> read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    const std::vector<char> raw(std::istreambuf_iterator<char>(in), {});
    const auto bytes = std::as_bytes(std::span(raw));
    return {bytes.begin(), bytes.end()};
}
render::Scene makeScene(int& ball, int& knot) {
    render::MeshBuilder b;
    auto floor = b.material({.name = "Floor", .base = {.5f, .5f, .52f, 1}, .roughness = .9f});
    auto red = b.material({.name = "Ball", .base = {.75f, .16f, .1f, 1}, .roughness = .5f});
    auto blue = b.material({.name = "Knot", .base = {.1f, .35f, .7f, 1}, .roughness = .4f});
    const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
    b.mesh(b.geometry(render::plane(12, 12)), floor, glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
    ball = int(b.mesh(b.geometry(render::sphere(.8f, 48, 24)), red, at({-1.1f, .9f, 0})).index());
    knot = int(b.mesh(b.geometry(render::torus(.6f, .25f)), blue, at({1.2f, .9f, .2f})).index());
    return b.finish();
}
render::ViewInput camera() {
    const glm::vec3 eye(0, 2.6f, 5.4f);
    return {.camera = {eye, glm::normalize(glm::vec3(0, .6f, 0) - eye), .8f, float(width) / height, .1f, 40},
            .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false};
}

// The sun map, nested shadow pages or camera-fitted sun cascades.
enum class Sun { map, pages, cascades };
constexpr std::array suns{"sun", "pages", "cascades"};

struct Check {
    int ball = 0, knot = 0;
    render::Scene scene = makeScene(ball, knot);
    bool pages;
    Sun sun;
    text::Fonts fonts{512};
    text::Fonts::Id font{};
    gpu::Hud hud;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<gpu::Device> device;
    std::unique_ptr<render::Renderer<>> renderer;
    gpu::Config config;

    Check(const fs::path& root, Sun sun, bool debug) : pages(sun != Sun::map), sun(sun) {
        config = {.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        config.offscreenClear = {0, 0, 0, 1}; // Match Device::present on the forward loading frame.
        font = fonts.add(read(root / "fonts/NotoSans.ttf"));
        fonts.fallback(font, fonts.add(read(root / "fonts/NotoSansCJK-sample.ttf")));
        gpu::Quality quality{.photometric = true, .shadowPages = pages ? 24u : 0u};
        // The wave moves vertices but is never selected here.
        quality.shaders = {"toon", "dissolve", "wave", "cut", "cut_discard", "strands"};
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (pages) {
            // One spotlight from the side. Its cached pages must follow the parameters.
            const glm::vec3 from(-3, 4, 3);
            const render::lights::Light spot{.position = from, .range = 14, .intensity = glm::vec3(160),
                                             .direction = glm::normalize(glm::vec3(0, .4f, 0) - from),
                                             .outer = .7f, .inner = .5f};
            pipeline->setLights(std::span(&spot, 1));
            render::shadows::Options options;
            options.lights = {0};
            options.directional = true;
            options.bias = .01f;
            if (sun == Sun::cascades) {
                options.cascades = 3; // Fitted to the camera out to 30 m.
                options.sunDistance = 30;
            }
            pipeline->setShadowPages(options);
        }
    }
    void write(glm::vec2 at, float size) {
        // Opaque, so every presentation route must give the same text pixels.
        hud.rect({10, 10, 430, 300}, {.05f, .06f, .09f, 1});
        const text::Style style{.size = size};
        (void)text::draw(hud, fonts, font,
                         u8"Hello, world! AVATAR\nΓειά σου Κόσμε\nПривет, мир\n"
                         u8"こんにちは世界。\n你好世界\n안녕하세요 세계",
                         at, style, {1, .95f, .8f, 1});
        (void)text::draw(hud, fonts, font, u8"Centred words wrap here", {620, 30},
                         {.size = 22, .width = 160, .align = text::Align::center});
    }
    void draw(Frame frame) {
        auto& one = scene.materials[scene.draws[1].material];
        auto& two = scene.materials[scene.draws[2].material];
        one.shader = two.shader = -1;
        one.parameters = {0, 2.2f, 4, 0};
        two.parameters = {4, .6f, 0, 0};
        scene.nodes[std::size_t(ball)].visible = frame != hidden;
        if (frame == whole || frame == half || frame == gone) {
            one.shader = 1;
            one.parameters.x = frame == whole ? 0.f : frame == half ? .5f : 1.f;
        }
        if (frame == toon)
            one.shader = two.shader = 0;
        const bool holes = frame == cut || frame == cutDiscard || frame == strands;
        if (holes)
            one.shader = two.shader = frame == cut ? 3 : frame == cutDiscard ? 4 : 5;
        one.cutoff = two.cutoff = holes ? .5f : 0;
        (void)fonts.beginFrame();
        hud.clear();
        if (frame >= feed)
            hud.target(0, {0, 0, width, height});
        if (frame >= withText)
            write({24, 20}, 26);
        if (frame == late) { // New glyphs while earlier ones are in use.
            (void)text::draw(hud, fonts, font, u8"0123456789 ΑΒΓΔ жщю", {24, 400}, {.size = 40});
        }
        if (frame == flood) { // More than the sheet holds. Later frames must recover.
            for (float size = 12; size < 90; size += 1.5f)
                (void)fonts.layout(font, u8"ABCDEFGHIJKLMNOPQRSTUVWXYZ", {.size = size});
        }
        if (frame == after) // Let the sheet settle before rebuilding the same words.
            for (int i = 0; i < 4; ++i)
                if (fonts.beginFrame()) {
                    hud.clear();
                    write({24, 20}, 26);
                }
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(pages ? .8f : 2.6f);
        light.ambient = glm::vec3(.35f);
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        const gpu::RenderTarget view{width, height};
        if (frame == forward) {
            pipeline.reset(); // One canvas, one owner.
            device = std::make_unique<gpu::Device>(scene, config);
            renderer = std::make_unique<render::Renderer<>>(scene);
            device->setTargets(std::span(&view, 1));
            device->renderTo(0, renderer->prepare(camera()), light);
            device->present(hud);
            return;
        }
        if (frame == feed) {
            pipeline->setHud({});
            pipeline->setTargets(std::span(&view, 1));
            pipeline->renderTo(0, camera(), light, effects);
            pipeline->present(hud);
            return;
        }
        if (frame == loading) { // No view in the batch: the clear colour and the HUD, as a loading screen.
            hud.clear();
            write({24, 20}, 26); // Without the target, which still holds the feed frame.
            pipeline->setHud({});
            pipeline->present(hud);
            return;
        }
        pipeline->setHud(hud);
        pipeline->draw(camera(), light, effects);
    }
};

// Automatic exposure and HDR output. Emissive cards on black give exact scene
// luminance: L cd/m2 for an emissive of L. check.mjs --exposure compares the
// readings and captures with the CPU references in raysynapse/device/output-tests.cpp.
namespace exposure {
enum Kind { card, spot, stepped, temporalAuto, temporalManual, toggle, toggleFresh, bloomAuto, bloomManual, targetAuto,
            targetSwap, hdr, variant, refused };
// Pipelines the steps need. Each is made when a step first asks for it.
enum Setup { base, fourSamples, atmosphere, atmosphereFour, clearDisplay };
struct Step {
    const char* name;
    Kind kind;
    float level; // Card luminance, frames per second for stepped
    int frames;
    bool trace = false; // Capture every frame.
    Setup setup = base;
};
} // namespace exposure

struct ExposureCheck {
    using enum exposure::Kind;
    using enum exposure::Setup;
    using Step = exposure::Step;
    using Setup = exposure::Setup;
    static constexpr std::array steps{
        Step{"card-low", card, 1 / 64.f, 12},
        Step{"card-mid", card, 1, 12},
        Step{"card-high", card, 64, 12},
        Step{"spot", spot, 0, 12},
        Step{"spot-emitter", spot, 1, 12},
        Step{"step-30", stepped, 30, 70},
        Step{"step-60", stepped, 60, 130},
        // Jittered temporal history while the exposure adapts to a 4 EV step at frame 30,
        // and the fresh reference: the same frames from a cut at the final gain.
        Step{"temporal-auto", temporalAuto, 0, 45, true},
        Step{"temporal-manual", temporalManual, 0, 45, true},
        // Automatic to manual at frame 60, then HDR output on in manual at frame 90,
        // and the fresh reference from a cut at the manual exposure.
        Step{"toggle", toggle, 0, 93, true},
        Step{"toggle-fresh", toggleFresh, 0, 33, true},
        // Bloom while adapting to the same 4 EV step, and at the final gain without adapting.
        Step{"bloom-auto", bloomAuto, 0, 45},
        Step{"bloom-manual", bloomManual, 0, 45},
        // Two and twenty frames after the scene turns 4 EV brighter, for viewing.
        Step{"adapt-flash", temporalAuto, 0, 32},
        Step{"adapt-tau", temporalAuto, 0, 50},
        // A render target meters its own view, and keeps no reading of a view it replaced.
        Step{"target-auto", targetAuto, 0, 24},
        Step{"target-swap", targetSwap, 0, 40},
        Step{"hdr-dark", hdr, .25f, 3},
        Step{"hdr-mid", hdr, 1, 3},
        Step{"hdr-bright", hdr, 16, 3},
        Step{"hdr-clear", hdr, 0, 3, false, clearDisplay},
        // Other resolve programs: four scene samples, the atmosphere and both.
        Step{"samples-4", variant, 1, 12, false, fourSamples},
        Step{"atmosphere", variant, 1, 12, false, atmosphere},
        Step{"atmosphere-4", variant, 1, 12, false, atmosphereFour},
        Step{"dxr-refused", refused, 0, 1},
    };
    static constexpr int settle = 10;      // Frames before a step's change.
    static constexpr int brighten = 30;    // Frame of the temporal steps' 4 EV step.
    static constexpr int manualFrom = 60, hdrFrom = 90; // Frames of the toggles.
    static constexpr unsigned targetWidth = 320, targetHeight = 180;
    render::Scene scene;
    int cardNode = 0, spotNode = 0, emitterNode = 0;
    std::vector<std::pair<int, glm::vec3>> lit; // Temporal scene nodes and their emissive.
    fs::path root;
    bool debug = false;
    Setup current = base;
    std::unique_ptr<render::atmosphere::Atlas> air;
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Hud panel; // Drawn at paper white over HDR frames.
    float lastGain = 1, referenceGain = 1, toggleGain = 1;
    unsigned viewFrames = 0; // Frames of the window view, as readings count them.
    std::string refusal;

    // Two targets still present a single window frame. A loading screen counts too.
    void checkPresents() {
        pipeline->setOutput({.hdr = gpu::Hdr::available});
        const std::array<gpu::RenderTarget, 2> targets{{{96, 54}, {96, 54}}};
        pipeline->setTargets(targets);
        auto view = camera();
        view.width = 96;
        view.height = 54;
        gpu::Hud hud;
        hud.target(0, {0, 0, 96, 54});
        hud.target(1, {96, 0, 96, 54});
        for (unsigned frame = 1; frame <= 60; ++frame) {
            if (frame <= 30) {
                pipeline->renderTo(0, view);
                pipeline->renderTo(1, view);
                pipeline->present(hud);
            } else {
                pipeline->present({});
            }
#ifdef __EMSCRIPTEN__
            // index.html advertises HDR only for the second capability query.
            if (pipeline->output().hdr != (frame >= 30 && frame < 60))
                throw std::runtime_error("Hdr::available changed at the wrong present " + std::to_string(frame));
#endif
        }
        pipeline.reset();
    }
    explicit ExposureCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto glow = [&](const char* name, glm::vec3 emissive) {
            return b.material({.name = name, .base = {0, 0, 0, 1}, .emissive = emissive, .roughness = 1});
        };
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        cardNode = int(b.mesh(b.geometry(render::plane(12, 12)), glow("Card", glm::vec3(1)), at({0, 0, 0})).index());
        spotNode = int(b.mesh(b.geometry(render::plane(1.26f, 1.26f)), glow("Spot", glm::vec3(1)), at({-1, 0, .02f})).index());
        emitterNode = int(b.mesh(b.geometry(render::plane(.3f, .3f)), glow("Emitter", glm::vec3(16384)), at({2, 1, .04f})).index());
        const auto add = [&](int node, glm::vec3 emissive) { lit.emplace_back(node, emissive); };
        add(int(b.mesh(b.geometry(render::plane(12, 12)), glow("Floor", glm::vec3(.5f)),
                       glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0})).index()),
            glm::vec3(.5f));
        add(int(b.mesh(b.geometry(render::sphere(.8f, 48, 24)), glow("Ball", {2, .3f, .2f}), at({-1.1f, .9f, 0})).index()),
            {2, .3f, .2f});
        add(int(b.mesh(b.geometry(render::torus(.6f, .25f)), glow("Knot", {.2f, .5f, 2}), at({1.2f, .9f, .2f})).index()),
            {.2f, .5f, 2});
        // A screen of bars a few pixels wide over most of the view. Every neighbourhood
        // then has edges, so the history clamp keeps history and rescaling errors show.
        for (int i = 0; i < 140; ++i) {
            const glm::vec3 emissive = i % 2 ? glm::vec3(1.5f, 1.4f, 1.2f) : glm::vec3(.6f, .8f, 1.2f);
            add(int(b.mesh(b.geometry(render::plane(.02f, 3.2f)), glow("Bar", emissive),
                           at({-3.5f + .05f * float(i), 1.4f, .5f})).index()),
                emissive);
        }
        scene = b.finish();
        use(base);
    }
    void use(Setup setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        config.offscreenClear = setup == clearDisplay ? glm::vec4(.25f, .5f, .75f, 1) : glm::vec4(0, 0, 0, 1);
        gpu::Quality quality{.photometric = true, .outputPass = true};
        if (setup == fourSamples || setup == atmosphereFour)
            quality.sceneSamples = 4;
        if (setup == atmosphere || setup == atmosphereFour) {
            if (!air)
                air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
            quality.atmosphere = air.get();
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
            quality.temporalScale = gpu::TemporalScale::percent67;
#endif
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        current = setup;
        viewFrames = 0;
    }
    render::Material& material(int node) { return scene.materials[scene.draws[std::size_t(node)].material]; }
    void show(const std::vector<int>& nodes) {
        for (auto& n : scene.nodes)
            n.visible = false;
        for (const int n : nodes)
            scene.nodes[std::size_t(n)].visible = true;
    }
    void showLit(float boost) {
        std::vector<int> nodes;
        for (const auto& [node, emissive] : lit) {
            nodes.push_back(node);
            material(node).emissive = emissive * boost;
        }
        show(nodes);
    }
    void showCard(float level) {
        show({cardNode});
        material(cardNode).emissive = glm::vec3(level);
    }
    // Draw frame i of a step. Returns the newest reading as JSON.
    std::string draw(const Step& step, int i) {
        if (step.kind == refused) {
            pipeline.reset();
            try {
                gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
                gpu::Pipeline traced(scene, config,
                                     {.tracing = gpu::Tracing::automatic, .photometric = true, .outputPass = true});
                refusal = "accepted";
            } catch (const std::invalid_argument& e) {
                refusal = e.what();
            }
            return "null";
        }
        use(step.setup);
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.ambient = glm::vec3(0);
        light.radiance = glm::vec3(0);
        light.exposure = 1;
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
        auto view = camera();
        view.camera = {glm::vec3(0, 0, 5), {0, 0, -1}, .8f, float(width) / height, .1f, 40};
        view.cut = i == 0;
        // The temporal steps: jittered, accumulating history.
        auto moving = camera();
        moving.sampling = render::Sampling::temporal;
        moving.jitter = true;
        moving.cut = i == 0;
        switch (step.kind) {
        case card:
            showCard(step.level);
            break;
        case spot:
            show(step.level > 0 ? std::vector<int>{spotNode, emitterNode} : std::vector<int>{spotNode});
            material(emitterNode).emissive = glm::vec3(16384);
            break;
        case bloomAuto:
        case bloomManual: {
            const float boost = i < brighten ? 1.f : 16.f;
            show({cardNode, emitterNode});
            material(cardNode).emissive = glm::vec3(.25f * boost);
            // Far above the knee, where the extracted bloom saturates: the halo then
            // scales with the ratio of the displayed gain to the extraction gain.
            material(emitterNode).emissive = glm::vec3(512 * boost);
            effects.finish = {.filmic = true, .bloom = 1}; // The strongest bloom, so the halo is measurable.
            if (step.kind == bloomManual) {
                if (i == 0)
                    referenceGain = lastGain; // The final gain of bloom-auto.
                effects.exposure.mode = gpu::ExposureMode::manual;
                light.exposure = referenceGain;
            }
            break;
        }
        case stepped:
            showCard(i < settle ? 1.f : 16.f);
            effects.exposure.seconds = 1 / step.level;
            break;
        case temporalAuto:
        case temporalManual:
            showLit(i < brighten ? 1.f : 16.f);
            view = moving;
            effects.feedback = .9f;
            if (step.kind == temporalManual) {
                if (i == 0)
                    referenceGain = lastGain; // The final gain of temporal-auto.
                effects.exposure.mode = gpu::ExposureMode::manual;
                light.exposure = referenceGain;
            }
            break;
        case toggle:
        case toggleFresh: {
            showLit(1);
            view = moving;
            effects.feedback = .9f;
            const int from = step.kind == toggle ? 0 : manualFrom; // Frames as the toggle step counts them.
            const int at = from + i;
            if (i == 0)
                pipeline->setOutput({});
            if (at == manualFrom && step.kind == toggle)
                toggleGain = 2 * lastGain; // The player picks one stop brighter than the adapted exposure.
            if (at >= manualFrom) {
                effects.exposure.mode = gpu::ExposureMode::manual;
                light.exposure = toggleGain;
            }
            if (at == hdrFrom) // Headroom 1 shows the SDR picture, so only the history can differ.
                pipeline->setOutput({.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203});
            break;
        }
        case targetAuto:
        case targetSwap: {
            // Odd frames: the window sees the dim card. Even frames: the target sees the bright one.
            const bool swapped = step.kind == targetSwap && i >= 30;
            if (i == 0 || (step.kind == targetSwap && i == 30)) {
                const gpu::RenderTarget target{.width = swapped ? 256u : targetWidth,
                                               .height = swapped ? 256u : targetHeight, .clearHint = {0, 0, 0, 1}};
                pipeline->setTargets(std::span(&target, 1));
            }
            auto targetView = view;
            targetView.width = swapped ? 256 : targetWidth;
            targetView.height = swapped ? 256 : targetHeight;
            targetView.camera.aspect = float(targetView.width) / float(targetView.height);
            targetView.cut = i == 0 || (step.kind == targetSwap && i == 30);
            if (step.kind == targetAuto && i % 2) {
                showCard(1 / 64.f);
                view.cut = i == 1;
                break; // Drawn below as the window view.
            }
            showCard(swapped ? 1 / 64.f : 64.f);
            pipeline->setHud({});
            pipeline->renderTo(0, targetView, light, effects);
            pipeline->present({});
            return reading(0);
        }
        case hdr:
            showCard(step.level);
            effects.exposure.mode = gpu::ExposureMode::manual;
            if (i == 0)
                pipeline->setOutput({.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 1000});
            panel.clear();
            panel.rect({20, 20, 120, 80}, {.2f, .6f, .9f, 1});
            // Added light and a turned, rounded box. hud.mjs grades their edges in an SDR window.
            panel.rect({200, 20, 80, 80}, {.3f, .2f, .1f, .5f}, {.add = 1});
            panel.rect({320, 20, 80, 80}, {.2f, .6f, .9f, 1}, {.turn = .4f, .corner = 12});
            if (step.level == 0) {
                pipeline->present(panel, {.25f, .5f, .75f, 1});
                return "null";
            }
            pipeline->setHud(panel);
            break;
        case variant:
            showCard(step.level);
            if (step.setup == atmosphere || step.setup == atmosphereFour) {
                // The card fills the lower part of the view and the sky the upper.
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
                view.sampling = render::Sampling::temporal;
                view.jitter = true;
                effects.feedback = .9f;
#endif
                view.camera = {glm::vec3(0, 1, 5), glm::normalize(glm::vec3(0, .9f, -1)), .8f, float(width) / height,
                               .1f, 40};
                light.direction = glm::normalize(glm::vec3(.3f, .4f, -.5f));
                light.radiance = glm::vec3(4);
            }
            break;
        case refused:
            break;
        }
        ++viewFrames;
        pipeline->draw(view, light, effects);
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
        if (step.setup == atmosphere || step.setup == atmosphereFour)
            optioncheck::requireTemporal(*pipeline, view, step.name, i == 0);
#endif
        return reading();
    }
    std::string reading(std::optional<unsigned> target = {}) {
        const auto r = target ? pipeline->exposure(*target) : pipeline->exposure();
        if (!r)
            return "null";
        if (r->gain > 0 && !target)
            lastGain = r->gain;
        char text[160];
        std::snprintf(text, sizeof(text), R"({"frame":%llu,"ev100":%.6f,"gain":%.8g,"metered":%.6f})",
                      (unsigned long long)r->frame, r->ev100, r->gain, r->metered);
        return text;
    }
    std::string output() const {
        if (!pipeline) {
            std::string quoted;
            for (const char c : refusal)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            return R"({"refused":")" + quoted + "\"}";
        }
        const auto o = pipeline->output();
        char text[400];
        std::snprintf(text, sizeof(text),
                      R"({"hdr":%s,"format":"%s","paperWhite":%g,"peak":%g,"displayPeak":%g,"reason":"%s","frames":%u})",
                      o.hdr ? "true" : "false", o.format.c_str(), o.paperWhite, o.peak, o.displayPeak,
                      o.reason.c_str(), viewFrames);
        return text;
    }
    // A step's last reading: the window's, or the target's for the target steps.
    std::string last(const Step& step) {
        if (!pipeline)
            return "null";
        return step.kind == targetSwap ? reading(0) : reading();
    }
};

// Sun shadows out to 160 m in four cascades fitted to the camera. A 480 m ground holds four
// identical posts 2, 10, 40 and 120 m from the camera and a raised beam whose shadow runs
// across every cascade boundary. check.mjs measures the frames against the analytic shadows
// that describe() lists. The sun stands 35 degrees above the ground.
struct Reach {
    enum Set { coverage, motion };
    static constexpr std::array sets{"reach", "motion"};
    static constexpr glm::vec3 toSun{.52652f, .57358f, .62748f};
    static constexpr float distance = 160, height = 3, pitch = .17453f; // 10 degrees down.
    static constexpr unsigned cascades = 4, pageSize = 1024, steps = 120, settle = 30;
    static constexpr std::array<float, 4> post{2, 10, 40, 120}, bearing{35, -15, 8, -4}; // Metres, degrees.
    static constexpr glm::vec3 postSize{2, 10, 2}, beamCentre{85, 6.5f, 6}, beamSize{160, 1, 3};

    // 4K, so a pixel is finer than a texel of the cascade it is shaded with up to 120 m.
    static glm::uvec2 size(Set) { return {3840, 2160}; }
    static glm::vec3 postAt(unsigned i) {
        const float b = glm::radians(bearing[i]);
        return {post[i] * std::sin(b), 0, -post[i] * std::cos(b)};
    }
    // Yaw in radians from -z toward +x.
    static render::Perspective look(glm::vec3 eye, float yaw, float aspect, float down = pitch) {
        const glm::vec3 forward(std::sin(yaw) * std::cos(down), -std::sin(down), -std::cos(yaw) * std::cos(down));
        return {eye, forward, .9f, aspect, .1f, 500};
    }
    static std::vector<std::string> frames(Set set) {
        if (set == coverage)
            return {"reach", "reach-half", "reach-gone", "reach-hidden", "reach-ortho", "reach-feed", "reach-msaa"};
        std::vector<std::string> names;
        for (const char* kind : {"yaw", "dolly", "eye-yaw", "eye-dolly"})
            for (unsigned i = 0; i <= steps; ++i) {
                char name[16];
                std::snprintf(name, sizeof name, "%s-%03u", kind, i);
                names.emplace_back(name);
            }
        for (const char* name : {"seam", "seam-270", "seam-315", "seam-gone", "seam-hidden", "settled", "cut", "fresh"})
            names.emplace_back(name);
        return names;
    }
    // The camera of each frame. Coverage frames share one view except the parallel one.
    static render::Perspective camera(Set set, unsigned frame) {
        const auto s = size(set);
        const float aspect = float(s.x) / float(s.y);
        const glm::vec3 eye(0, height, 0);
        if (set == coverage) {
            if (frame != 4)
                return look(eye, 0, aspect);
            // Every post within the fitted distance along this view.
            const glm::vec3 from(-20, 50, -20);
            auto parallel = look(from, 0, aspect);
            parallel.forward = glm::normalize(glm::vec3(0, 0, -70) - from);
            parallel.nearClip = 1;
            parallel.farClip = 600;
            parallel.orthoHeight = 120;
            return parallel;
        }
        const auto name = frames(set)[frame];
        const float t = float(frame % (steps + 1)) / steps, toward = glm::radians(140.f);
        // Raised views from the shadowed side, looking down 35 degrees: turn 90 degrees from 30 m
        // up across the beam's shadow, then move 20 m at 8 m up toward the near posts.
        if (name.starts_with("yaw-"))
            return look({-10, 30, -30}, glm::radians(45.f + 90.f * t), aspect, glm::radians(35.f));
        if (name.starts_with("dolly-"))
            return look(glm::vec3(-20, 8, -31) + glm::vec3(std::sin(toward), 0, -std::cos(toward)) * (20.f * t), toward,
                        aspect, glm::radians(35.f));
        // A player's eye, 1.7 m up, beside the far end of the beam's shadow: turn 90 degrees
        // away from the sun across it, then walk 20 m along it.
        if (name.starts_with("eye-yaw-"))
            return look({170, 1.7f, -10}, glm::radians(225.f + 90.f * t), aspect);
        if (name.starts_with("eye-dolly-"))
            return look(glm::vec3(170 - 20 * t, 1.7f, -10), glm::radians(270.f), aspect);
        // Along the beam's shadow across the sun, and twice facing away from it.
        if (name == "seam-270")
            return look({165, height, -1.1f}, glm::radians(270.f), aspect);
        if (name == "seam-315")
            return look({163, height, 3}, glm::radians(315.f), aspect);
        if (name.starts_with("seam"))
            return look(eye, glm::radians(90.f), aspect);
        if (name == "settled")
            return look(eye, 0, aspect);
        return look({8, height, -25}, glm::radians(-15.f), aspect); // After the cut.
    }
    static std::string describe(Set set) {
        const auto vec = [](glm::vec3 v) {
            char text[96];
            std::snprintf(text, sizeof text, "[%.9g,%.9g,%.9g]", v.x, v.y, v.z);
            return std::string(text);
        };
        const auto s = size(set);
        std::string json = "{\"width\":" + std::to_string(s.x) + ",\"height\":" + std::to_string(s.y) +
                           ",\"toSun\":" + vec(glm::normalize(toSun)) + ",\"distance\":" + std::to_string(distance) +
                           ",\"cascades\":" + std::to_string(cascades) + ",\"split\":" +
                           std::to_string(render::shadows::Options{}.sunSplit) + ",\"interior\":" +
                           std::to_string(pageSize - 2 * render::shadows::GUARD) + ",\"boxes\":[";
        for (unsigned i = 0; i < post.size(); ++i)
            json += "{\"post\":" + std::to_string(i) + ",\"min\":" + vec(postAt(i) - postSize * glm::vec3(.5f, 0, .5f)) +
                    ",\"max\":" + vec(postAt(i) + postSize * glm::vec3(.5f, 1, .5f)) + "},";
        json += "{\"min\":" + vec(beamCentre - beamSize * .5f) + ",\"max\":" + vec(beamCentre + beamSize * .5f) + "}]";
        json += ",\"ground\":{\"min\":" + vec({-240, 0, -240}) + ",\"max\":" + vec({240, 0, 240}) + "}";
        json += ",\"frames\":[";
        const auto names = frames(set);
        for (unsigned i = 0; i < names.size(); ++i) {
            const auto c = camera(set, i);
            json += std::string(i ? "," : "") + "{\"name\":\"" + names[i] + "\",\"eye\":" + vec(c.eye) +
                    ",\"forward\":" + vec(c.forward) + ",\"fovY\":" + std::to_string(c.fovY) +
                    ",\"near\":" + std::to_string(c.nearClip) + ",\"far\":" + std::to_string(c.farClip) +
                    ",\"ortho\":" + std::to_string(c.orthoHeight) + "}";
        }
        return json + "]}";
    }

    Set set;
    render::Scene scene;
    std::vector<unsigned> posts; // Node indices of the posts and the beam, which share one material.
    gpu::Config config;
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned samples = 0;

    Reach(const fs::path& root, Set set, bool debug) : set(set) {
        render::MeshBuilder b;
        auto ground = b.material({.name = "Ground", .base = {.5f, .5f, .5f, 1}, .roughness = .9f});
        auto pillar = b.material({.name = "Post", .base = {.7f, .62f, .5f, 1}, .roughness = .7f});
        b.mesh(b.geometry(render::plane(480, 480)), ground, glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
        const auto shape = b.geometry(render::box(postSize.x, postSize.y, postSize.z));
        for (unsigned i = 0; i < post.size(); ++i)
            posts.push_back(b.mesh(shape, pillar, glm::translate(glm::mat4(1), postAt(i) + glm::vec3(0, postSize.y / 2, 0)))
                                .index());
        posts.push_back(
            b.mesh(b.geometry(render::box(beamSize.x, beamSize.y, beamSize.z)), pillar, glm::translate(glm::mat4(1), beamCentre))
                .index());
        scene = b.finish();
        const auto s = size(set);
        config = {.width = s.x, .height = s.y, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        make(1);
    }
    void make(unsigned sceneSamples) {
        if (samples == sceneSamples)
            return;
        pipeline.reset(); // One canvas, one owner.
        gpu::Quality quality{.sceneSamples = sceneSamples, .photometric = true, .shadowPages = cascades,
                             .pageSize = pageSize};
        quality.shaders = {"toon", "dissolve"};
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        pipeline->setSunCascades(cascades, distance);
        samples = sceneSamples;
    }
    void draw(unsigned frame) {
        const auto names = frames(set);
        const auto& name = names.at(frame);
        auto& material = scene.materials[scene.draws[1].material];
        material.shader = -1;
        material.parameters = {0, 1.5f, 0, 0};
        if (name == "reach-half" || name.ends_with("-gone")) {
            material.shader = 1;
            material.parameters.x = name == "reach-half" ? .5f : 1.f;
        }
        for (auto node : posts)
            scene.nodes[node].visible = !name.ends_with("-hidden");
        if (name == "fresh")
            samples = 0; // A new pipeline that has never seen another view.
        make(name == "reach-msaa" ? 4 : 1);
        gpu::Lighting light;
        light.direction = toSun;
        // A clear day: sky light a small share of the sun, so full shadow reads well below lit ground.
        light.radiance = glm::vec3(3);
        light.ambient = glm::vec3(.1f);
        gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        const auto s = size(set);
        const bool temporal = name == "settled" || name == "cut" || name == "fresh";
        render::ViewInput view{.camera = camera(set, frame), .width = s.x, .height = s.y,
                               .sampling = temporal ? render::Sampling::temporal : render::Sampling::single,
                               .jitter = false};
        if (temporal)
            effects.feedback = .9f;
        if (name == "reach-feed") {
            const gpu::RenderTarget target{s.x, s.y};
            gpu::Hud hud;
            hud.target(0, {0, 0, float(s.x), float(s.y)});
            pipeline->setTargets(std::span(&target, 1));
            pipeline->renderTo(0, view, light, effects);
            pipeline->present(hud);
            pipeline->setTargets({});
            return;
        }
        if (name == "settled")
            for (unsigned i = 1; i < settle; ++i)
                pipeline->draw(view, light, effects);
        view.cut = name == "cut";
        pipeline->draw(view, light, effects);
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
// Disturb the borrowed pass, reject the middle call and submit a fresh frame.
// Yield to the browser between draws so the profiler can collect timestamp maps.
extern "C" EMSCRIPTEN_KEEPALIVE int panelFrame(int step) try {
    struct Panel final : gpu::LastPass {
        enum class Refusal { host };
        ExposureCheck check{"/", false};
        render::Profiler profiler;
        bool refuse = false;
        unsigned calls = 0;
        void draw(const Frame& frame) override {
            if (!frame.pass || !frame.device || !frame.queue || !frame.format || frame.width != width ||
                frame.height != height || frame.hdr || frame.white != 1)
                throw std::runtime_error("Wrong LastPass frame");
            ++calls;
            wgpuRenderPassEncoderSetViewport(frame.pass, 0, 0, 32, 32, 0, 1);
            wgpuRenderPassEncoderSetScissorRect(frame.pass, 0, 0, 8, 8);
            if (refuse)
                throw Refusal::host;
        }
    };
    static std::unique_ptr<Panel> panel;
    if (step == 0) {
        panel = std::make_unique<Panel>();
        panel->check.showCard(.25f);
        panel->profiler.start();
    }
    if (!panel)
        throw std::logic_error("Start the panel check at frame zero");
    auto& profiler = panel->profiler;
    profiler.frame();
    if (step < 0) {
        unsigned measured = 0, timed = 0;
        for (std::size_t age = 0; age < profiler.kept(); ++age) {
            const auto frame = profiler.latest(age).value();
            timed += unsigned(frame.gpu.has_value());
            if (frame.number == 3 && frame.gpu)
                throw std::runtime_error("Refused LastPass published GPU times");
            if ((frame.number == 2 || frame.number == 4) && frame.gpu)
                ++measured;
        }
        double panels = 0;
        for (const auto& row : profiler.rows(render::ProfileTrack::graphics))
            if (row.name == "Last pass")
                panels += row.calls * timed;
        if (std::lround(panels) != measured)
            throw std::runtime_error("Missing or repeated LastPass timestamps");
        panel.reset();
        return int(measured);
    }
    auto& pipe = *panel->check.pipeline;
    gpu::Hud hud;
    if (step != 5)
        hud.rect({800, 360, 120, 110}, {0, 1, 0, 1});
    pipe.setHud(hud);
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    if (step >= 1 && step <= 3)
        effects.lastPass = panel.get();
    panel->refuse = step == 2;
    const auto calls = panel->calls;
    try {
        auto view = camera();
        view.cut = true;
        pipe.draw(view, {}, effects);
    } catch (Panel::Refusal) {
        if (panel->refuse && panel->calls == calls + 1)
            return 1;
    }
    if (panel->refuse || panel->calls != calls + unsigned(effects.lastPass != nullptr))
        throw std::runtime_error("Wrong LastPass invocation or rejection");
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return -1;
}

// A target poses the skinned knot and the window borrows it. Step 2 refuses the window, so the
// target of step 3 must pose again. Zero means that the browser still prepares the picture.
extern "C" EMSCRIPTEN_KEEPALIVE int poseFrame(int step) try {
    struct Poses final : gpu::LastPass {
        enum class Refusal { host };
        int ball = 0, knot = 0;
        render::Scene scene = makeScene(ball, knot);
        std::vector<render::SkinWeights> weights;
        std::optional<render::Skinning> skinning;
        std::unique_ptr<gpu::Pipeline> pipeline;
        bool refuse = false;

        Poses() {
            const auto& draw = scene.draws.back();
            const auto used = std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount);
            scene.deform.firstVertex = *std::ranges::min_element(used);
            scene.deform.firstDraw = unsigned(scene.draws.size() - 1);
            const auto tail = std::span(scene.vertices).subspan(scene.deform.firstVertex);
            weights.resize(tail.size());
            for (auto& row : weights)
                row.weights[0] = 1;
            const render::SkinActor actor{tail, weights, 1, scene.deform.firstVertex};
            skinning.emplace(scene, std::span(&actor, 1), render::Skinning::Rest::scene);
            scene.poser = &*skinning;
            pipeline = std::make_unique<gpu::Pipeline>(
                scene, gpu::Config{.width = width, .height = height, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true},
                gpu::Quality{.shadowResolution = 512, .photometric = true, .skinning = &*skinning});
            const gpu::RenderTarget feed{width, height};
            pipeline->setTargets({&feed, 1});
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->setHud(hud);
        }
        void draw(const Frame&) override {
            if (refuse)
                throw Refusal::host;
        }
    };
    static std::unique_ptr<Poses> poses;
    if (step < 0) {
        poses.reset();
        return 1;
    }
    if (!poses)
        poses = std::make_unique<Poses>();
    constexpr std::array shift{.5f, 0.f, .25f, .5f};
    glm::mat4 joint(1);
    joint[3].x = shift.at(size_t(step));
    if (!poses->skinning->setPalette(0, {&joint, 1}))
        throw std::runtime_error("The pose was rejected");
    gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
    effects.lastPass = poses.get();
    poses->refuse = step == 2;
    gpu::FrameStats::Totals feed{}, window{};
    poses->pipeline->renderTo(0, camera(), {}, effects, render::ScenePolicy{}, &feed);
    try {
        poses->pipeline->draw(camera(), {}, effects, render::ScenePolicy{}, nullptr, &window);
    } catch (Poses::Refusal) {
        return feed.views == 1;
    }
    return feed.views == 1 && window.views == 1 && !poses->refuse;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return -1;
}

// Exercise output changes before the first exposure frame acquires this canvas.
extern "C" EMSCRIPTEN_KEEPALIVE int checkPresents(int defaultLimit) try {
    ExposureCheck check("/", false);
    check.checkPresents();
    if (defaultLimit) {
        gpu::Config cfg{.width = 960, .height = 540, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true};
        gpu::Quality q{.shadowResolution = 512, .photometric = true, .fogTile = 4, .fogSlices = 256};
        auto reject = [](auto&& change) {
            try {
                change();
            } catch (const std::invalid_argument& error) {
                const std::string message = error.what();
                if (message.find("fogTile") != std::string::npos && message.find("fogSlices") != std::string::npos)
                    return;
                throw;
            }
            throw std::runtime_error("WebGPU accepted a fog binding 64 bytes above the device limit");
        };
        reject([&] {
            auto big = cfg;
            big.width = big.height = 1024;
            gpu::Pipeline invalid(check.scene, big, q);
        });
        gpu::Pipeline p(check.scene, cfg, q);
        const gpu::RenderTarget large{1024, 1024};
        reject([&] { p.resize(1024, 1024); });
        reject([&] { p.setTargets(std::span(&large, 1)); });
        p.draw(camera()); // The previous view is still usable.
    }
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// One exposure frame per call so mapAsync readings arrive between frames.
extern "C" EMSCRIPTEN_KEEPALIVE const char* exposureFrame(int step, int frame) {
    static std::unique_ptr<ExposureCheck> check;
    static std::string result;
    try {
        if (!check)
            check = std::make_unique<ExposureCheck>("/", false);
        if (step < 0) { // Poll after step -1 - step without drawing.
            const auto& done = ExposureCheck::steps.at(std::size_t(-1 - step));
            result = R"({"reading":)" + check->last(done) + R"(,"output":)" + check->output() + "}";
            return result.c_str();
        }
        result = R"({"reading":)" + check->draw(ExposureCheck::steps.at(std::size_t(step)), frame) + "}";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = "";
    }
    return result.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int exposureSteps() {
    return int(ExposureCheck::steps.size());
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* exposureStepName(int step) {
    return ExposureCheck::steps.at(std::size_t(step)).name;
}
extern "C" EMSCRIPTEN_KEEPALIVE int exposureStepFrames(int step) {
    return ExposureCheck::steps.at(std::size_t(step)).frames;
}
extern "C" EMSCRIPTEN_KEEPALIVE int exposureStepTrace(int step) {
    return ExposureCheck::steps.at(std::size_t(step)).trace;
}
// Ambient occlusion, one frame per call. occlusionDescribe lists the steps and references,
// occlusionRefusals what the refused step collected.
OcclusionCheck& occlusionCheck() {
    static OcclusionCheck check("/", false);
    return check;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawOcclusion(int step, int frame) try {
    occlusionCheck().draw(occlusion::steps().at(std::size_t(step)), frame);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* occlusionDescribe() {
    static std::string json;
    json = OcclusionCheck::describe();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* occlusionRefusals() {
    return occlusionCheck().refusals.c_str();
}
// The bloom pyramid check, one frame per call. step -1 - s polls after step s.
extern "C" EMSCRIPTEN_KEEPALIVE const char* bloomFrame(int step, int frame) {
    static std::unique_ptr<bloomcheck::Check> check;
    static std::string result;
    try {
        if (!check)
            check = std::make_unique<bloomcheck::Check>("/", false);
        if (step >= 0)
            check->draw(bloomcheck::Check::steps.at(std::size_t(step)), frame);
        result = R"({"reading":null,"output":)" + check->output() + R"(,"refusals":)" + check->refusalJson() + "}";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = "";
    }
    return result.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int bloomSteps() {
    return int(bloomcheck::Check::steps.size());
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* bloomStepName(int step) {
    return bloomcheck::Check::steps.at(std::size_t(step)).name;
}
extern "C" EMSCRIPTEN_KEEPALIVE int bloomStepFrames(int step) {
    return bloomcheck::Check::steps.at(std::size_t(step)).frames;
}
extern "C" EMSCRIPTEN_KEEPALIVE int bloomStepTrace(int) {
    return 1;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawFrame(int sun, int frame) try {
    static Check check("/", Sun(sun), false);
    check.draw(Frame(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* vectorFrame(unsigned step, unsigned frame) try {
    static std::unique_ptr<vectorcheck::Check> check;
    static std::string json;
    if (!frame) {
        check.reset();
        check = std::make_unique<vectorcheck::Check>("/", false, step, read("/robot.rig"));
    }
    if (!check || step >= vectorcheck::names.size())
        throw std::invalid_argument("Start a motion check with frame zero");
    json = check->draw(frame);
    return json.c_str();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return nullptr;
}
// The temporal check, one frame per call. temporalStep returns the step as JSON, with the
// exposure readings of its frames drawn so far.
std::unique_ptr<temporalcheck::Check> temporal;
const std::vector<temporalcheck::Step> temporalSteps = temporalcheck::makeSteps();
extern "C" EMSCRIPTEN_KEEPALIVE int temporalFrame(int step, int frame) try {
    if (!temporal)
        temporal = std::make_unique<temporalcheck::Check>("/", false);
    temporal->draw(temporalSteps.at(std::size_t(step)), frame);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* temporalStep(int step) {
    static std::string json;
    const auto& steps = temporalSteps;
    json = step >= int(steps.size()) ? std::string()
         : temporal                  ? temporal->json(steps[std::size_t(step)])
                                     : temporalcheck::Check::describe(steps[std::size_t(step)]);
    return json.c_str();
}
// One vertex mode per page load. The log holds the analytic shapes of the frames drawn so far.
std::unique_ptr<vertex::Check> moving;
std::string movingLog;
extern "C" EMSCRIPTEN_KEEPALIVE int drawVertex(int mode, int frame) try {
    if (!moving)
        moving = std::make_unique<vertex::Check>(
            gpu::Config{.width = width, .height = height, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true}, mode);
    moving->draw(unsigned(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// One terrain mode per page load.
std::unique_ptr<terrain::Check> ground;
std::string groundText;
extern "C" EMSCRIPTEN_KEEPALIVE int drawTerrain(int mode, int frame) try {
    if (!ground)
        ground = std::make_unique<terrain::Check>(
            gpu::Config{.width = terrain::width, .height = terrain::height, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true},
            mode);
    ground->draw(terrain::frames(mode).at(std::size_t(frame)));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* terrainFrames(int mode) {
    groundText.clear();
    for (const auto& name : terrain::frames(mode))
        groundText += (groundText.empty() ? "" : ",") + name;
    return groundText.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* terrainMask() {
    groundText = ground ? ground->mask : std::string();
    return groundText.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* terrainLog() {
    groundText = ground ? ground->log.str() : std::string();
    return groundText.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* vertexLog() {
    movingLog = moving ? moving->log.str() : std::string();
    return movingLog.c_str();
}
// One reach pipeline per page: 0 is the coverage set and 1 the motion set, both 4K.
extern "C" EMSCRIPTEN_KEEPALIVE int drawReach(int set, int frame) try {
    static Reach reach("/", Reach::Set(set), false);
    reach.draw(unsigned(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// Material lobes: one step per call. check.mjs --lobes --web captures each.
// The ground steps (lobe-terrain.hpp) follow the others, with a pipeline of their own.
const std::vector<lobecheck::GroundStep>& groundSteps() {
    static const auto steps = lobecheck::groundSteps();
    return steps;
}
// Then the GPU skinning steps (lobe-skin.hpp), with a pipeline and Stages of their own.
const std::vector<lobecheck::SkinStep>& skinSteps() {
    static const auto steps = lobecheck::skinSteps();
    return steps;
}
// Then lobes with ambient occlusion (lobe-occlusion.hpp), in pipelines of their own.
const std::vector<lobecheck::AoStep>& aoSteps() {
    static const auto steps = lobecheck::occlusionSteps();
    return steps;
}
extern "C" EMSCRIPTEN_KEEPALIVE int lobeSteps() {
    return int(lobecheck::steps.size() + groundSteps().size() + skinSteps().size() + aoSteps().size() +
               lobecheck::coatSteps.size() + lobecheck::scatterSteps.size() + lobecheck::eyeSteps.size() + lobecheck::hairSteps.size());
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* lobeStepName(int step) {
    const auto i = std::size_t(step), g = lobecheck::steps.size() + groundSteps().size(), k = g + skinSteps().size(),
               c = k + aoSteps().size(), s = c + lobecheck::coatSteps.size(), e = s + lobecheck::scatterSteps.size(),
               h = e + lobecheck::eyeSteps.size();
    return i < lobecheck::steps.size() ? lobecheck::steps[i].name
           : i < g                     ? groundSteps().at(i - lobecheck::steps.size()).name.c_str()
           : i < k                     ? skinSteps().at(i - g).name.c_str()
           : i < c                     ? aoSteps().at(i - k).name.c_str()
           : i < s                     ? lobecheck::coatSteps.at(i - c).name
           : i < e                     ? lobecheck::scatterSteps.at(i - s).name
           : i < h                     ? lobecheck::eyeSteps.at(i - e).name
                                       : lobecheck::hairSteps.at(i - h).name;
}
lobecheck::Check& lobes() {
    static lobecheck::Check check("/", false);
    return check;
}
std::unique_ptr<gpu::Pipeline> groundPipeline;
lobecheck::GroundCheck& lobeGround() {
    static lobecheck::GroundCheck check("/", false);
    return check;
}
lobecheck::SkinCheck& lobeSkin() {
    static lobecheck::SkinCheck check("/", "/robot.rig", false);
    return check;
}
lobecheck::OcclusionLobes& lobeOcclusion() {
    static lobecheck::OcclusionLobes check("/", false);
    return check;
}
lobecheck::CoatCheck& lobeCoat() {
    static lobecheck::CoatCheck check("/", false);
    return check;
}
lobecheck::ScatterCheck& lobeScatter() {
    static lobecheck::ScatterCheck check("/", false);
    return check;
}
lobecheck::EyeCheck& lobeEyes() {
    static lobecheck::EyeCheck check("/", false);
    return check;
}
lobecheck::HairCheck& lobeHair() {
    static lobecheck::HairCheck check("/", false);
    return check;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* lobeScatters() {
    static std::string json;
    json = lobeScatter().describe();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* lobeShades() {
    static std::string json;
    json = lobeOcclusion().describe();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* lobeCoats() {
    static std::string json;
    json = lobeCoat().describe();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawLobes(int step) try {
    const auto i = std::size_t(step), g = lobecheck::steps.size() + groundSteps().size(), k = g + skinSteps().size(),
               c = k + aoSteps().size(), s = c + lobecheck::coatSteps.size(), e = s + lobecheck::scatterSteps.size(),
               h = e + lobecheck::eyeSteps.size();
    if (i < k || i >= c)
        lobeOcclusion().release();
    if (i < c || i >= s)
        lobeCoat().release();
    if (i < s || i >= e)
        lobeScatter().release();
    if (i < e || i >= h)
        lobeEyes().release();
    if (i < h)
        lobeHair().release();
    if (i >= c) {
        lobes().pipeline.reset();
        lobes().current.reset();
        lobeGround().release(groundPipeline);
        lobeSkin().release();
        if (i < s)
            lobeCoat().draw(lobecheck::coatSteps.at(i - c));
        else if (i < e)
            lobeScatter().draw(lobecheck::scatterSteps.at(i - s));
        else if (i < h)
            lobeEyes().draw(lobecheck::eyeSteps.at(i - e));
        else
            lobeHair().draw(lobecheck::hairSteps.at(i - h));
        return 1;
    }
    if (i < lobecheck::steps.size()) {
        lobeGround().release(groundPipeline);
        lobeSkin().release();
        lobes().draw(lobecheck::steps[i].setup);
    } else if (i < g) {
        lobes().pipeline.reset();
        lobes().current.reset();
        lobeSkin().release();
        lobeGround().draw(groundSteps().at(i - lobecheck::steps.size()).flags, groundPipeline);
    } else if (i < k) {
        lobes().pipeline.reset();
        lobes().current.reset();
        lobeGround().release(groundPipeline);
        lobeSkin().draw(skinSteps().at(i - g));
    } else {
        lobes().pipeline.reset();
        lobes().current.reset();
        lobeGround().release(groundPipeline);
        lobeSkin().release();
        lobeOcclusion().draw(aoSteps().at(i - k));
    }
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// One receiver setup per page: its pipeline, frames and analytic shapes.
extern "C" EMSCRIPTEN_KEEPALIVE int drawReceiver(int setup, int frame) try {
    static receiver::Check check("/", unsigned(setup), false);
    check.draw(unsigned(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
optioncheck::Check& optionCheck() {
    static optioncheck::Check check("/", false);
    return check;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* optionNames() {
    static std::string names;
    names.clear();
    for (const auto& pair : optionCheck().pairs)
        names += pair.name + ",";
    return names.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawOptions(int index) try {
    return optionCheck().draw(unsigned(index)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
roomcheck::Images& roomImages() {
    static roomcheck::Images images("/shaders", false);
    return images;
}
std::unique_ptr<densecheck::Browser> dense;
extern "C" EMSCRIPTEN_KEEPALIVE int denseOpen(int clusters, int culling, int most, int images, int medium) try {
    static int room = 0;
    if (!dense || room != images) {
        const bool contact = dense && dense->contact, wide = dense && dense->wide;
        dense.reset();
        dense = std::make_unique<densecheck::Browser>(std::uint64_t(images) << 20);
        dense->contact = contact, dense->wide = wide;
        room = images;
    }
    dense->open(clusters != 0, culling != 0, unsigned(most), medium != 0);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int denseDraw(unsigned shot, unsigned pose, int cut) try {
    dense->draw(shot, pose, cut != 0);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// 1 for contact shadows, 2 for the wide sun maps, 3 for both. 4 more leaves them to one lamp. Before denseOpen it also reserves them.
extern "C" EMSCRIPTEN_KEEPALIVE void denseContact(int on) {
    if (!dense)
        dense = std::make_unique<densecheck::Browser>(std::uint64_t(1024) << 20);
    dense->shadows((on & 1) != 0, (on & 2) != 0, (on & 4) != 0);
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* denseState() {
    static std::string text;
    return (text = dense->state()).c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE void denseReport() { densecheck::report(*dense->pipeline); }
extern "C" EMSCRIPTEN_KEEPALIVE const char* roomNames() {
    static std::string files;
    files.clear();
    for (const auto& shot : roomImages().shots)
        files += shot.file + ",";
    return files.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* roomDraw(unsigned index) try {
    return roomImages().draw(index);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return "";
}
double workingBytes = 0;
extern "C" EMSCRIPTEN_KEEPALIVE double roomBytes() { return workingBytes; }
extern "C" EMSCRIPTEN_KEEPALIVE const char* roomTime(unsigned mode, unsigned bound, unsigned moving,
                                                   unsigned tick, unsigned draws) try {
    static std::unique_ptr<roomcheck::Cost> trial;
    static bool prepared = false;
    const roomcheck::Trial config{roomcheck::modes.at(mode), bound, moving != 0, draws};
    if (tick == UINT32_MAX || (!tick && (!prepared || !trial || trial->trial.mode != config.mode ||
                                         trial->trial.samples != bound || trial->trial.draws != draws ||
                                         trial->trial.moving != config.moving))) {
        trial.reset();
        trial = std::make_unique<roomcheck::Cost>("/shaders", config);
    }
    prepared = tick == UINT32_MAX;
    if (prepared)
        return "off";
    if (draws) {
        const char* status = trial->scaleDraw(tick);
        workingBytes = double(trial->pipeline->diffuseBytes());
        return status;
    }
    trial->draw(tick);
    workingBytes = double(trial->pipeline->diffuseBytes());
    return roomcheck::active(*trial->pipeline);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return "";
}
indirectcheck::Check& indirectCheck() {
    static indirectcheck::Check check("/shaders", false, "#view");
    return check;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* indirectNames() {
    static std::string names;
    names.clear();
    for (const auto& shot : indirectCheck().shots)
        names += shot.name + ",";
    return names.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawIndirect(int shot) try {
    indirectCheck().draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// Volumetric fog: one page draws every shot in order. fogLog describes them and the checks.
std::unique_ptr<fogcheck::Check> fogged;
std::string fogText;
// Games mode (fog.hpp): Effects::center moves 1 mm a frame. Before the first shot.
extern "C" EMSCRIPTEN_KEEPALIVE void fogGames() {
    if (!fogged)
        fogged = std::make_unique<fogcheck::Check>("/shaders", false, "#view");
    fogged->games = true;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawFog(int shot) try {
    if (!fogged)
        fogged = std::make_unique<fogcheck::Check>("/shaders", false, "#view");
    fogged->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* lobeRefusals() {
    static std::string json;
    lobeGround().release(groundPipeline);
    lobeSkin().release();
    lobeOcclusion().release();
    lobeCoat().release();
    lobeScatter().release();
    json = lobes().refused();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* receiverFrames(int setup) {
    static std::string json;
    json = receiver::Check("/", unsigned(setup), false).describe();
    return json.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* fogLog() {
    if (!fogged)
        fogged = std::make_unique<fogcheck::Check>("/shaders", false, "#view");
    fogText = fogged->describe();
    return fogText.c_str();
}
// Baked light: one page draws every shot in order. bakedLog describes them.
std::unique_ptr<bakedcheck::Check> bakedWall;
std::string bakedText;
extern "C" EMSCRIPTEN_KEEPALIVE int drawBaked(int shot) try {
    if (!bakedWall)
        bakedWall = std::make_unique<bakedcheck::Check>("/shaders", "/clusters", false);
    return bakedWall->draw(std::size_t(shot)) ? 1 : 2;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* bakedLog() {
    if (!bakedWall)
        bakedWall = std::make_unique<bakedcheck::Check>("/shaders", "/clusters", false);
    bakedText = bakedWall->describe();
    return bakedText.c_str();
}
// Body shade: the same page protocol.
std::unique_ptr<shadecheck::Check> shadedFloor;
extern "C" EMSCRIPTEN_KEEPALIVE int drawShade(int shot) try {
    if (!shadedFloor)
        shadedFloor = std::make_unique<shadecheck::Check>("/shaders", false);
    shadedFloor->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* shadeLog() {
    if (!shadedFloor)
        shadedFloor = std::make_unique<shadecheck::Check>("/shaders", false);
    bakedText = shadedFloor->describe();
    return bakedText.c_str();
}
// Ray-traced shadows: the same page protocol.
std::unique_ptr<raycheck::Check> tracedFloor;
extern "C" EMSCRIPTEN_KEEPALIVE int drawRays(int shot) try {
    if (!tracedFloor)
        tracedFloor = std::make_unique<raycheck::Check>("/shaders", false);
    tracedFloor->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* raysLog() {
    if (!tracedFloor)
        tracedFloor = std::make_unique<raycheck::Check>("/shaders", false);
    bakedText = tracedFloor->describe();
    return bakedText.c_str();
}
// Blended panes: the same page protocol.
std::unique_ptr<panescheck::Check> panes;
extern "C" EMSCRIPTEN_KEEPALIVE int drawPanes(int shot) try {
    if (!panes)
        panes = std::make_unique<panescheck::Check>("/shaders", false);
    panes->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* panesLog() {
    if (!panes)
        panes = std::make_unique<panescheck::Check>("/shaders", false);
    bakedText = panes->describe();
    return bakedText.c_str();
}
// Pictures that the game paints: the same page protocol.
std::unique_ptr<paintcheck::Check> paintings;
extern "C" EMSCRIPTEN_KEEPALIVE int drawPainted(int shot) try {
    if (!paintings)
        paintings = std::make_unique<paintcheck::Check>("/shaders", false);
    paintings->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* paintedLog() {
    if (!paintings)
        paintings = std::make_unique<paintcheck::Check>("/shaders", false);
    bakedText = paintings->describe();
    return bakedText.c_str();
}
// Host shaders that look behind their surface: the same page protocol.
std::unique_ptr<behindcheck::Check> sheets;
extern "C" EMSCRIPTEN_KEEPALIVE int drawBehind(int shot) try {
    if (!sheets)
        sheets = std::make_unique<behindcheck::Check>("/shaders", false);
    return sheets->draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* behindLog() {
    if (!sheets)
        sheets = std::make_unique<behindcheck::Check>("/shaders", false);
    bakedText = sheets->describe();
    return bakedText.c_str();
}
// Host shaders whose material keeps its lobes: the same page protocol.
std::unique_ptr<keptcheck::Check> wardrobe;
extern "C" EMSCRIPTEN_KEEPALIVE int drawKept(int shot) try {
    if (!wardrobe)
        wardrobe = std::make_unique<keptcheck::Check>("/shaders", false);
    wardrobe->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* keptLog() {
    if (!wardrobe)
        wardrobe = std::make_unique<keptcheck::Check>("/shaders", false);
    bakedText = wardrobe->describe();
    return bakedText.c_str();
}
// A panorama behind the scene: the same page protocol.
std::unique_ptr<skycheck::Check> skies;
extern "C" EMSCRIPTEN_KEEPALIVE int drawSky(int shot) try {
    if (!skies)
        skies = std::make_unique<skycheck::Check>("/shaders", false);
    skies->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* skyLog() {
    if (!skies)
        skies = std::make_unique<skycheck::Check>("/shaders", false);
    bakedText = skies->describe();
    return bakedText.c_str();
}
// Light layers and outlines: the same page protocol.
std::unique_ptr<markscheck::Check> marked;
extern "C" EMSCRIPTEN_KEEPALIVE int drawMarks(int shot) try {
    if (!marked)
        marked = std::make_unique<markscheck::Check>("/shaders", false);
    marked->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* marksLog() {
    if (!marked)
        marked = std::make_unique<markscheck::Check>("/shaders", false);
    bakedText = marked->describe();
    return bakedText.c_str();
}
// Focus blur: the same page protocol.
std::unique_ptr<focuscheck::Check> focused;
extern "C" EMSCRIPTEN_KEEPALIVE int drawFocus(int shot) try {
    if (!focused)
        focused = std::make_unique<focuscheck::Check>("/shaders", false);
    focused->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* focusLog() {
    if (!focused)
        focused = std::make_unique<focuscheck::Check>("/shaders", false);
    bakedText = focused->describe();
    return bakedText.c_str();
}
// Clusters: the same page protocol.
std::unique_ptr<clustercheck::Check> clustered;
clustercheck::Check& clusterShots() {
    if (!clustered)
        clustered = std::make_unique<clustercheck::Check>("/shaders", "/clusters", "cluster-pages", false);
    return *clustered;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawClusters(int shot) try {
    return clusterShots().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* clustersLog() {
    bakedText = clusterShots().describe();
    return bakedText.c_str();
}
// PictureLayer::clusters: the same page protocol.
std::unique_ptr<clusterlayercheck::Check> clusterLayered;
clusterlayercheck::Check& clusterLayerShots() {
    if (!clusterLayered)
        clusterLayered = std::make_unique<clusterlayercheck::Check>("/shaders", "/clusters", false);
    return *clusterLayered;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawClusterLayer(int shot) try {
    return clusterLayerShots().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* clusterLayerLog() {
    bakedText = clusterLayerShots().describe();
    return bakedText.c_str();
}
// Occlusion culling: the same page protocol.
std::unique_ptr<cullcheck::Check> culled;
cullcheck::Check& cullShots() {
    if (!culled)
        culled = std::make_unique<cullcheck::Check>("/shaders", "/clusters", false);
    return *culled;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawCulling(int shot) try {
    return cullShots().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* cullingLog() {
    bakedText = cullShots().describe();
    return bakedText.c_str();
}
// Compare cached sun shadows with a full redraw after each change.
std::unique_ptr<scrollcheck::Check> scrolled;
scrollcheck::Check& scrollShots() {
    if (!scrolled)
        scrolled = std::make_unique<scrollcheck::Check>("/shaders", "/clusters", "/cluster-pages", false);
    return *scrolled;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawScroll(int shot) try {
    return scrollShots().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* scrollLog() {
    bakedText = scrollShots().describe();
    return bakedText.c_str();
}
// Small changes during play: the same page protocol, and one frame of their cost at a time.
std::unique_ptr<editcheck::Check> edited;
editcheck::Check& editShots() {
    if (!edited)
        edited = std::make_unique<editcheck::Check>("/shaders", false);
    return *edited;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawEdits(int shot) try {
    editShots().draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* editsLog() {
    bakedText = editShots().describe();
    return bakedText.c_str();
}
// Milliseconds of the edit, of the whole change and of the picture. restart begins with a new pipeline.
extern "C" EMSCRIPTEN_KEEPALIVE const char* editsTime(int setup, int change, int restart) try {
    static std::unique_ptr<editcheck::Cost> trial;
    if (restart) {
        trial.reset();
        trial = std::make_unique<editcheck::Cost>("/shaders", editcheck::Setup(setup));
    }
    trial->frame(editcheck::Change(change));
    std::ostringstream text;
    text << trial->edit << ' ' << trial->call << ' ' << trial->drawing;
    bakedText = text.str();
    return bakedText.c_str();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return nullptr;
}
// Live light among detailed models: the same page protocol.
std::unique_ptr<denselight::Check> denseLight;
denselight::Check& denseLightShots() {
    if (!denseLight)
        denseLight = std::make_unique<denselight::Check>("/shaders", "/clusters", false);
    return *denseLight;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawDenseLight(int shot) try {
    return denseLightShots().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* denseLightLog() {
    bakedText = denseLightShots().describe();
    return bakedText.c_str();
}
// HUD quads: the same page protocol.
std::unique_ptr<hudcheck::Check> huds;
extern "C" EMSCRIPTEN_KEEPALIVE int drawHud(int shot) try {
    if (!huds)
        huds = std::make_unique<hudcheck::Check>("/shaders", false);
    huds->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* hudLog() {
    if (!huds)
        huds = std::make_unique<hudcheck::Check>("/shaders", false);
    bakedText = huds->describe();
    return bakedText.c_str();
}
// A window beside render targets: the same page protocol, and one frame of its cost at a time.
std::unique_ptr<viewcheck::Check> viewed;
viewcheck::Check& viewCheck() {
    if (!viewed)
        viewed = std::make_unique<viewcheck::Check>("/shaders", "/robot.rig", false);
    return *viewed;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawViews(int shot) try {
    viewCheck().draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* viewsLog() {
    bakedText = viewCheck().describe();
    return bakedText.c_str();
}
// restart begins with a new pipeline.
extern "C" EMSCRIPTEN_KEEPALIVE int viewsTime(int setup, int menu, int restart) try {
    static std::unique_ptr<viewcheck::Cost> trial;
    if (restart) {
        trial.reset();
        trial = std::make_unique<viewcheck::Cost>("/shaders", viewcheck::readFile("/robot.rig"), viewcheck::Setup(setup),
                                                  viewcheck::Menu(menu), false);
    }
    trial->frame();
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// The shadows of lamps. lamps.js times them.
std::unique_ptr<lampcheck::Yard> yard;
extern "C" EMSCRIPTEN_KEEPALIVE const char* lampsPlan() {
    bakedText = lampcheck::plan();
    return bakedText.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int lampsOpen(int stage) try {
    if (!yard)
        yard = std::make_unique<lampcheck::Yard>();
    yard->open("/shaders", unsigned(stage), false);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int lampsDraw(int which, int first) try {
    yard->draw(unsigned(which), first != 0);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// Screen-space reflections: one page draws every shot in order. reflectionLog describes them.
std::unique_ptr<reflectcheck::Check> reflected;
std::string reflectionText;
extern "C" EMSCRIPTEN_KEEPALIVE int drawReflections(int shot) try {
    if (!reflected)
        reflected = std::make_unique<reflectcheck::Check>("/shaders", false, "#view");
    reflected->draw(std::size_t(shot));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* reflectionLog() {
    if (!reflected)
        reflected = std::make_unique<reflectcheck::Check>("/shaders", false, "#view");
    reflectionText = reflected->describe();
    return reflectionText.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* reachFrames(int set) {
    static std::string json;
    json = Reach::describe(Reach::Set(set));
    return json.c_str();
}
#else
int exposureMain(const fs::path& root, const fs::path& out, bool debug) {
    ExposureCheck check(root, debug);
    std::cout << "exposure " << check.pipeline->adapter() << '\n';
    check.checkPresents();
    std::ofstream json(out / "exposure.json");
    json << "{\"steps\":[";
    for (std::size_t s = 0; s < ExposureCheck::steps.size(); ++s) {
        const auto& step = ExposureCheck::steps[s];
        json << (s ? "," : "") << "\n{\"name\":\"" << step.name << "\",\"readings\":[";
        for (int i = 0; i < step.frames; ++i) {
            json << (i ? "," : "") << check.draw(step, i);
            if (step.trace)
                check.pipeline->capture(out / (std::string(step.name) + "-" + std::to_string(i) + ".png"));
        }
        if (check.pipeline) {
            check.pipeline->capture(out / (std::string(step.name) + ".png")); // Waits, so the reading below is the last.
            if (step.kind == ExposureCheck::hdr)
                check.pipeline->capture(out / (std::string(step.name) + ".pfm"));
        }
        json << "],\"final\":" << check.last(step) << ",\"output\":" << check.output() << "}";
    }
    json << "]}\n";
    return json ? 0 : 1;
}

// Lobes with GPU skinning: the robot on a Stage, in a pipeline of its own (lobe-skin.hpp).
void lobeSkinMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::SkinCheck skin(root, root / "robot.rig", debug);
    for (const auto& step : lobecheck::skinSteps()) {
        std::cout << step.name << std::flush;
        skin.draw(step);
        std::cout << ' ' << skin.pipeline->adapter() << std::endl;
        skin.pipeline->capture(out / (step.name + ".png"));
    }
    skin.release();
    lobecheck::SkinCheck::paneMask().write(out / "skin-pane.mask.ppm");
    std::ofstream(out / "skin.json") << skin.describe();
}

// The clear coats of --lobes alone (--coats), for a quick look while working on them.
void coatsMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::CoatCheck coats(root, debug);
    for (const auto& step : lobecheck::coatSteps) {
        std::cout << step.name << std::flush;
        coats.draw(step);
        std::cout << ' ' << coats.pipeline->adapter() << std::endl;
        coats.pipeline->capture(out / (std::string(step.name) + ".png"));
    }
    coats.release();
    coats.references(out);
    std::ofstream(out / "coat.json") << coats.describe();
}
// The skin of --lobes alone (--scatter).
void scatterMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::ScatterCheck skin(root, debug);
    for (const auto& step : lobecheck::scatterSteps) {
        std::cout << step.name << std::flush;
        skin.draw(step);
        std::cout << ' ' << skin.pipeline->adapter() << std::endl;
        skin.pipeline->capture(out / (std::string(step.name) + ".png"));
    }
    skin.release();
    skin.references(out);
    std::ofstream(out / "scatter.json") << skin.describe();
}
// The eyes of --lobes alone (--eyes).
void eyesMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::EyeCheck eyes(root, debug);
    for (const auto& step : lobecheck::eyeSteps) {
        std::cout << step.name << std::flush;
        eyes.draw(step);
        std::cout << ' ' << eyes.pipeline->adapter() << std::endl;
        eyes.pipeline->capture(out / (std::string(step.name) + ".png"));
    }
    eyes.release();
    eyes.references(out);
}
// The hair of --lobes alone (--hair).
void lobeShadeMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::OcclusionLobes ao(root, debug);
    for (const auto& step : lobecheck::occlusionSteps()) {
        std::cout << step.name << std::flush;
        ao.draw(step);
        std::cout << ' ' << ao.pipeline->adapter() << std::endl;
        ao.pipeline->capture(out / (step.name + ".png"));
    }
    std::ofstream(out / "ao.json") << ao.describe();
}
void hairMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::HairCheck hair(root, debug);
    for (const auto& step : lobecheck::hairSteps) {
        std::cout << step.name << std::flush;
        hair.draw(step);
        std::cout << ' ' << hair.pipeline->adapter() << std::endl;
        hair.pipeline->capture(out / (std::string(step.name) + ".png"));
    }
    hair.release();
    hair.references(out);
}
// --part 2/4 draws the second of four parts. The whole set holds the graphics card for minutes. Pictures that the check
// compares with each other form a group, and the groups are dealt out in turn.
struct Part {
    unsigned number = 1, count = 1;
    bool has(unsigned group) const { return group % count == number - 1; }
    bool whole() const { return count == 1; }
    void of(unsigned groups) const {
        if (count > groups)
            throw std::invalid_argument("Choose at most " + std::to_string(groups) + " parts, not " + std::to_string(count));
    }
};
Part readPart(std::string_view text) {
    Part part;
    const auto* const end = text.data() + text.size();
    const auto number = std::from_chars(text.data(), end, part.number);
    const bool slash = number.ec == std::errc{} && number.ptr != end && *number.ptr == '/';
    const auto count = std::from_chars(slash ? number.ptr + 1 : end, end, part.count);
    if (count.ec != std::errc{} || count.ptr != end || !part.number || part.number > part.count)
        throw std::invalid_argument("Name a part as 2/4, not " + std::string(text));
    return part;
}
std::ostream& operator<<(std::ostream& out, Part part) { return out << "part " << part.number << '/' << part.count; }

// Each step's frame, the CPU reference and mask (PPM), the negative controls and refusals.
void lobeRowsMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::Check check(root, debug);
    for (const auto& step : lobecheck::steps) {
        std::cout << step.name << std::flush; // A crash in the step still names it.
        check.draw(step.setup);
        std::cout << ' ' << check.pipeline->adapter() << std::endl;
        check.pipeline->capture(out / (std::string(step.name) + ".png"));
        if (lobecheck::isRow(step.setup) || step.setup == lobecheck::Setup::furnace)
            check.reference(step.setup, out / (std::string(step.name) + ".ppm"));
    }
    check.reference(lobecheck::Setup::row, out / "row-negative.ppm", true);
    for (const auto setup : {lobecheck::Setup::rowExposureDim, lobecheck::Setup::rowExposureBright})
        check.reference(setup, out / (std::string(setup == lobecheck::Setup::rowExposureDim ? "row-exposure-dim" : "row-exposure-bright") +
                                       "-unexposed.ppm"),
                        false, true);
    auto slab = check.slabReference();
    slab.colour.write(out / "slab.ppm");
    slab.mask.write(out / "slab.mask.ppm");
    std::ofstream(out / "slab.json") << slab.json;
    std::ofstream(out / "slab-negative.json") << check.slabReference(1).json; // No refraction.
    check.slabReference(0, true).colour.write(out / "slab-untinted.ppm");     // No absorption.
    auto globe = check.globeReference(true);
    globe.colour.write(out / "globe.ppm");
    globe.mask.write(out / "globe.mask.ppm");
    check.globeReference(false).colour.write(out / "globe-unbounded.ppm");
    check.globeReference(true, false).colour.write(out / "globe-through.ppm");
    const auto yard = check.yardReference();
    yard.mask.write(out / "yard.mask.ppm");
    std::ofstream(out / "yard.json") << yard.json;
    std::ofstream(out / "refused.json") << check.refused();
}
// Lobes on a layered terrain, in a pipeline of their own.
void lobeGroundMain(const fs::path& root, const fs::path& out, bool debug) {
    lobecheck::GroundCheck ground(root, debug);
    std::unique_ptr<gpu::Pipeline> pipeline;
    for (const auto& step : lobecheck::groundSteps()) {
        std::cout << step.name << std::flush;
        ground.draw(step.flags, pipeline);
        std::cout << ' ' << pipeline->adapter() << std::endl;
        pipeline->capture(out / (step.name + ".png"));
    }
    pipeline.reset();
    ground.mask(true).write(out / "ground-terrain-first.mask.ppm");
    ground.mask(false).write(out / "ground-lobed-first.mask.ppm");
    ground.mask(true, lobecheck::GroundCheck::overheadView()).write(out / "ground-shadows.mask.ppm");
    std::ofstream(out / "ground.json") << ground.describe();
}
constexpr std::array lobeGroups{lobeRowsMain, lobeGroundMain, lobeSkinMain, lobeShadeMain, coatsMain, scatterMain, eyesMain, hairMain};
int lobesMain(const fs::path& root, const fs::path& out, bool debug, Part part) {
    part.of(unsigned(lobeGroups.size()));
    for (unsigned i = 0; i < lobeGroups.size(); ++i)
        if (part.has(i))
            lobeGroups[i](root, out, debug);
    if (!part.whole())
        std::cout << "lobes, " << part << '\n';
    return 0;
}

// Captures the last frame of each step, and every frame of a moving one, for occlusion.mjs.
int occlusionMain(const fs::path& root, const fs::path& out, bool debug) {
    OcclusionCheck check(root, debug);
    std::ofstream(out / "occlusion.json") << OcclusionCheck::describe();
    std::string adapter;
    for (const auto& step : occlusion::steps()) {
        if (step.kind == occlusion::refused) { // Leaves no pipeline behind.
            check.draw(step, 0);
            std::ofstream(out / "refused.json") << check.refusals;
            continue;
        }
        for (int i = 0; i < step.frames; ++i) {
            check.draw(step, i);
            if (step.kind == occlusion::moving || step.kind == occlusion::cutting)
                check.pipeline->capture(out / (step.name + "-" + std::to_string(i) + ".png"));
        }
        if (step.kind != occlusion::moving && step.kind != occlusion::cutting)
            check.pipeline->capture(out / (step.name + ".png"));
        adapter = check.pipeline->adapter();
    }
    std::cout << "occlusion " << adapter << '\n';
    return 0;
}

int bloomMain(const fs::path& root, const fs::path& out, bool debug) {
    bloomcheck::Check check(root, debug);
    std::cout << "bloom " << check.pipeline->adapter() << '\n';
    std::ofstream json(out / "bloom.json");
    json << "{\"steps\":[";
    for (std::size_t s = 0; s < bloomcheck::Check::steps.size(); ++s) {
        const auto& step = bloomcheck::Check::steps[s];
        for (int i = 0; i < step.frames; ++i) {
            check.draw(step, i);
            if (step.route != bloomcheck::refused)
                check.pipeline->capture(out / (std::string(step.name) + "-" + std::to_string(i) + ".png"));
        }
        json << (s ? "," : "") << "\n{\"name\":\"" << step.name << "\",\"output\":" << check.output()
             << ",\"refusals\":" << check.refusalJson() << "}";
    }
    json << "]}\n";
    return json ? 0 : 1;
}

int temporalMain(const fs::path& root, const fs::path& out, bool debug) {
    temporalcheck::Check check(root, debug);
#ifdef KIT_CHECK_TEMPORAL_CEILING
    std::ofstream json(out / "temporal-samples.json");
#else
    std::ofstream json(out / "temporal.json");
#endif
    json << "{\"steps\":[";
    auto steps = temporalcheck::makeSteps();
#ifdef KIT_CHECK_FSR2
    // Keep the single-sample denominator, stock pan and supersampled inputs
    // required by the unmodified grader. Only the scaled rows run FSR.
    std::erase_if(steps, [](const auto& step) {
        using namespace temporalcheck;
        if (step.event == reference)
            return false;
        if (step.samples != 1 || step.route != window)
            return true;
        if (step.mode == single || step.mode == temporalcheck::stock)
            return step.event != pans && !slides(step.event);
        return scaleFor(step.mode) == gpu::TemporalScale::off ||
               (step.event != pans && step.event != occluder && step.event != still && step.event != trail &&
                !slides(step.event));
    });
#endif
    for (std::size_t s = 0; s < steps.size(); ++s) {
        const auto& step = steps[s];
        for (int i = 0; i < step.frames; ++i) {
            for (unsigned column = 0; column < step.columns(); ++column) {
                check.draw(step, i, column);
                const auto part = step.columns() == 1 ? "" : "-part" + std::to_string(column);
                check.pipeline->capture(out / (step.name + "-" + std::to_string(i) + part + ".png"));
            }
#ifdef KIT_CHECK_TEMPORAL_CEILING
            if (step.event == temporalcheck::automatic && step.mode == temporalcheck::single) {
                const auto meter = check.pipeline->exposure();
                if (!meter || meter->frame != std::uint64_t(i + 1) || !(meter->gain > 0))
                    throw std::runtime_error("Missing temporal ceiling exposure at tick " + std::to_string(i));
                check.metered.at(i) = meter->gain;
            }
#endif
        }
        if (s == 0)
            std::cout << "temporal " << check.pipeline->adapter() << '\n';
        auto record = check.json(step);
#ifdef KIT_CHECK_FSR2
        if (temporalcheck::scaleFor(step.mode) != raysynapse::gpu::TemporalScale::off)
            record.insert(record.size() - 1, ",\"reference\":\"AMD FSR 2.2.1 DX12\"");
#endif
        json << (s ? "," : "") << "\n" << record;
    }
    json << "]}\n";
    return json ? 0 : 1;
}

int terrainMain(const fs::path& root, const fs::path& out, bool debug) {
    std::ofstream log(out / "terrain.jsonl");
    for (int mode = 0; mode < int(terrain::modes.size()); ++mode) {
        terrain::Check check({.width = terrain::width, .height = terrain::height, .shaderDirectory = root / "shaders",
                              .debug = debug, .repeatable = true},
                             mode);
        std::cout << "terrain " << check.name << ' ' << check.pipeline->adapter() << '\n';
        for (const auto& frame : terrain::frames(mode)) {
            check.draw(frame);
            const auto file = "terrain-" + check.name + "-" + frame;
            check.pipeline->capture(out / (file + ".png"));
            if (terrain::masked(frame))
                std::ofstream(out / (file + ".mask"), std::ios::binary) << check.mask;
        }
        log << check.log.str();
    }
    return log ? 0 : 1;
}

int main(int argc, char** argv) try {
    // Both take the largest error on screen as a last argument. See Stage::detail().
    const bool dense = (argc == 3 || (argc == 4 && !std::string_view(argv[3]).starts_with("--"))) && std::string_view(argv[2]).starts_with("--dense-");
    const float denseDetail = dense && argc == 4 ? std::stof(argv[3]) : 1.f;
    if (dense && (std::string_view(argv[2]) == "--dense-film" || std::string_view(argv[2]) == "--dense-contact" ||
                  std::string_view(argv[2]) == "--dense-wide" || std::string_view(argv[2]) == "--dense-rays")) {
        densecheck::draw(fs::absolute(argv[0]).parent_path(), fs::path(argv[1]), false, true, denseDetail,
                         std::string_view(argv[2]) == "--dense-contact" ? densecheck::Pair::contact
                         : std::string_view(argv[2]) == "--dense-wide"  ? densecheck::Pair::wide
                         : std::string_view(argv[2]) == "--dense-rays"  ? densecheck::Pair::rays
                                                                        : densecheck::Pair::none);
        return 0;
    }
    if (argc == 3 && std::string_view(argv[2]) == "--dense-travel") {
        densecheck::travel(fs::absolute(argv[0]).parent_path() / "shaders", fs::path(argv[1]));
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--edits-cost") {
        editcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (argc == 2 && std::string_view(argv[1]) == "--cost") {
        vertex::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 3 && std::string_view(argv[2]) == "--indirect-cost") {
        roomcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders", fs::path(argv[1]));
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--indirect-cost") {
        indirectcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--dense-light-cost") {
        const auto folder = fs::absolute(argv[0]).parent_path();
        denselight::cost(folder / "shaders", folder / "clusters");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--baked-cost") {
        bakedcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 3 && std::string_view(argv[2]) == "--motion-cost") {
        lobecheck::motionCost(fs::absolute(argv[0]).parent_path() / "shaders", fs::path(argv[1]));
        return 0;
    }
    if (dense && (std::string_view(argv[2]) == "--dense-contact-cost" || std::string_view(argv[2]) == "--dense-wide-cost" || std::string_view(argv[2]) == "--dense-rays-cost")) {
        densecheck::pairCost(fs::absolute(argv[0]).parent_path() / "shaders", fs::path(argv[1]),
                             std::string_view(argv[2]) == "--dense-wide-cost"   ? densecheck::Pair::wide
                             : std::string_view(argv[2]) == "--dense-rays-cost" ? densecheck::Pair::rays
                                                                                : densecheck::Pair::contact);
        return 0;
    }
    if (dense && std::string_view(argv[2]) == "--dense-cost") {
        densecheck::cost(fs::absolute(argv[0]).parent_path() / "shaders", fs::path(argv[1]), denseDetail);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--temporal-cost") {
        temporalcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--lamps-cost") {
        lampcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--views-cost") {
        const auto folder = fs::absolute(argv[0]).parent_path();
        viewcheck::cost(folder / "shaders", folder / "robot.rig");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--painted-cost") {
        paintcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--sky-cost") {
        skycheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--shade-cost") {
        shadecheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--fog-cost") {
        fogcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--reflections-cost") {
        reflectcheck::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--terrain-cost") {
        terrain::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
#endif
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::ranges::find(args, "--debug") != args.end();
    const bool exposure = std::ranges::find(args, "--exposure") != args.end();
    const bool lobes = std::ranges::find(args, "--lobes") != args.end();
    const bool coats = std::ranges::find(args, "--coats") != args.end();
    const bool scatter = std::ranges::find(args, "--scatter") != args.end();
    const bool eyes = std::ranges::find(args, "--eyes") != args.end();
    const bool hair = std::ranges::find(args, "--hair") != args.end();
    const bool lobeShade = std::ranges::find(args, "--lobe-shade") != args.end();
    const bool coatScene = std::ranges::find(args, "--coat-scene") != args.end();
    const bool skinScene = std::ranges::find(args, "--skin-scene") != args.end();
    const bool eyeScene = std::ranges::find(args, "--eye-scene") != args.end();
    const bool hairScene = std::ranges::find(args, "--hair-scene") != args.end();
    const bool motionScene = std::ranges::find(args, "--motion-scene") != args.end();
    const bool denseScene = std::ranges::find(args, "--dense-scene") != args.end();
    const bool occlusion = std::ranges::find(args, "--occlusion") != args.end();
    const bool options = std::ranges::find(args, "--options") != args.end();
    const bool indirect = std::ranges::find(args, "--indirect") != args.end();
    const bool fog = std::ranges::find(args, "--fog") != args.end();
    const bool bloom = std::ranges::find(args, "--bloom") != args.end();
    const bool temporal = std::ranges::find(args, "--temporal") != args.end();
    const bool vectors = std::ranges::find(args, "--vectors") != args.end();
    const bool baked = std::ranges::find(args, "--baked") != args.end();
    const bool shade = std::ranges::find(args, "--shade") != args.end();
    const bool traced = std::ranges::find(args, "--rays") != args.end();
    const bool blended = std::ranges::find(args, "--panes") != args.end();
    const bool painted = std::ranges::find(args, "--painted") != args.end();
    const bool behind = std::ranges::find(args, "--behind") != args.end();
    const bool keeps = std::ranges::find(args, "--kept") != args.end();
    const bool sky = std::ranges::find(args, "--sky") != args.end();
    const bool marks = std::ranges::find(args, "--marks") != args.end();
    const bool focus = std::ranges::find(args, "--focus") != args.end();
    const bool clusters = std::ranges::find(args, "--clusters") != args.end();
    const bool clusterLayer = std::ranges::find(args, "--cluster-layer") != args.end();
    const bool culling = std::ranges::find(args, "--culling") != args.end();
    const bool scroll = std::ranges::find(args, "--scroll") != args.end();
    const bool firstHalf = scroll && std::ranges::find(args, "--first-half") != args.end();
    const bool secondHalf = scroll && std::ranges::find(args, "--second-half") != args.end();
    const auto found = std::ranges::find(args, "--part");
    const auto* const partial = found == args.end() ? nullptr : &*found;
    const bool edits = std::ranges::find(args, "--edits") != args.end();
    const bool denseLit = std::ranges::find(args, "--dense-light") != args.end();
    const bool overlay = std::ranges::find(args, "--hud") != args.end();
    const bool views = std::ranges::find(args, "--views") != args.end();
    const bool games = std::ranges::find(args, "--games") != args.end();
    const bool receivers = std::ranges::find(args, "--receiver") != args.end();
    const bool ground = std::ranges::find(args, "--terrain") != args.end();
    const bool reflections = std::ranges::find(args, "--reflections") != args.end();
    if (args.empty() || (firstHalf && secondHalf) || (partial && ((!options && !lobes) || partial == &args.back())) ||
        args.size() != 1u + firstHalf + secondHalf + 2 * bool(partial) + debug + exposure + lobes + coats + scatter + eyes + hair + lobeShade + coatScene + skinScene + eyeScene + hairScene + motionScene + denseScene + occlusion + options + indirect + fog + bloom + temporal + ground + games + receivers +
                           reflections + vectors + baked + shade + traced + blended + painted + behind + keeps + sky + marks + focus + clusters + clusterLayer + culling + scroll + edits + denseLit + overlay + views ||
        int(exposure) + lobes + coats + scatter + eyes + hair + lobeShade + coatScene + skinScene + eyeScene + hairScene + motionScene + denseScene + occlusion + options + indirect + fog + bloom + temporal + ground + receivers + reflections + vectors + baked + shade + traced + blended + painted + behind + keeps + sky + marks + focus + clusters + clusterLayer + culling + scroll + edits + denseLit + overlay + views > 1 || (games && !fog))
        throw std::invalid_argument("Usage: kit-check <new directory> [--exposure | --lobes [--part <n>/<count>] | --coats | --scatter | --eyes | --hair | --lobe-shade | --coat-scene | --skin-scene | --eye-scene | --hair-scene | --motion-scene | --dense-scene | --occlusion | --options [--part <n>/<count>] | --indirect | --fog [--games] | "
                                    "--bloom | --temporal | --vectors | --terrain | --receiver | --reflections | --baked | --shade | --rays | --panes | --painted | --behind | --kept | --sky | --marks | --focus | --clusters | --cluster-layer | --culling | --scroll [--first-half | --second-half] | --edits | --dense-light | --hud | --views] [--debug]");
    const auto part = partial ? readPart(*std::next(partial)) : Part{};
    const fs::path out(argv[1]);
    if (coatScene) {
        lobecheck::drawCoatScene(fs::absolute(argv[0]).parent_path(), out, debug);
        return 0;
    }
    if (skinScene) {
        lobecheck::drawSkinScene(fs::absolute(argv[0]).parent_path(), out, debug);
        return 0;
    }
    if (hairScene) {
        lobecheck::drawHairScene(fs::absolute(argv[0]).parent_path(), out, debug);
        return 0;
    }
    if (motionScene) {
        lobecheck::drawMotionScene(fs::absolute(argv[0]).parent_path(), out, debug);
        return 0;
    }
    if (denseScene) {
        densecheck::draw(fs::absolute(argv[0]).parent_path(), out, debug, false, 1);
        return 0;
    }
    if (eyeScene) {
        lobecheck::drawEyeScene(fs::absolute(argv[0]).parent_path(), out, debug);
        return 0;
    }
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    const auto root = fs::absolute(argv[0]).parent_path();
    if (exposure)
        return exposureMain(root, out, debug);
    if (lobes)
        return lobesMain(root, out, debug, part);
    if (coats) {
        coatsMain(root, out, debug);
        return 0;
    }
    if (scatter) {
        scatterMain(root, out, debug);
        return 0;
    }
    if (eyes) {
        eyesMain(root, out, debug);
        return 0;
    }
    if (hair) {
        hairMain(root, out, debug);
        return 0;
    }
    if (lobeShade) {
        lobeShadeMain(root, out, debug);
        return 0;
    }
    if (occlusion)
        return occlusionMain(root, out, debug);
    if (options) {
        optioncheck::Check check(root, debug);
        const auto groups = check.groups();
        part.of(groups.back() + 1);
        unsigned drawn = 0;
        for (unsigned i = 0; i < check.pairs.size(); ++i) {
            if (!part.has(groups[i]))
                continue;
            check.draw(i);
            check.pipeline->capture(out / (check.pairs[i].name + ".png"));
            ++drawn;
        }
        if (!part.whole()) {
            std::cout << "options, " << part << ": " << drawn << " of " << check.pairs.size() << " pictures, " << check.refused
                      << " refused, " << check.pipeline->adapter() << '\n';
            return 0;
        }
        std::cout << "options " << (check.pairs.size() - 3 - roomcheck::modes.size()) / 3 + 2 << " allowed, " << check.refused << " refused, "
                  << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (indirect) {
        {
            roomcheck::Images images(root / "shaders", debug);
            std::ofstream states(out / "room.txt");
            for (std::size_t i = 0; i < images.shots.size(); ++i) {
                const auto* technique = images.draw(i);
                const auto& file = images.shots[i].file;
                states << file << ' ' << technique << '\n';
                images.pipeline->capture(out / (file + ".png"));
            }
            if (!states) throw std::runtime_error("Unable to write room.txt");
            std::cout << "indirect room " << images.shots.size() << " shots " << images.pipeline->adapter() << '\n';
        }
        indirectcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::cout << "indirect " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (fog) {
        fogcheck::Check check(root / "shaders", debug);
        check.games = games;
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "fog.json") << check.describe();
        std::cout << "fog " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (shade) {
        shadecheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "shade.json") << check.describe();
        std::cout << "shade " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (traced) {
        raycheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "rays.json") << check.describe();
        std::cout << "rays " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (blended) {
        panescheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "panes.json") << check.describe();
        std::cout << "panes " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (painted) {
        paintcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "painted.json") << check.describe();
        std::cout << "painted " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (keeps) {
        keptcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "kept.json") << check.describe();
        std::cout << "kept " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (behind) {
        behindcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "behind.json") << check.describe();
        std::cout << "behind " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (sky) {
        skycheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "sky.json") << check.describe();
        std::cout << "sky " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (marks) {
        markscheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "marks.json") << check.describe();
        std::cout << "marks " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (focus) {
        focuscheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "focus.json") << check.describe();
        std::cout << "focus " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (clusters) {
        clustercheck::Check check(root / "shaders", root / "clusters", root / "cluster-pages", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            while (check.draw(i)) {
            }
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "clusters.json") << check.describe();
        std::cout << "clusters " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (clusterLayer) {
        clusterlayercheck::Check check(root / "shaders", root / "clusters", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            while (check.draw(i)) {}
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "cluster-layer.json") << check.describe();
        std::cout << "cluster-layer " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (culling) {
        cullcheck::Check check(root / "shaders", root / "clusters", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            while (check.draw(i)) {
            }
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "culling.json") << check.describe();
        std::cout << "culling " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (scroll) {
        scrollcheck::Check check(root / "shaders", root / "clusters", root / "cluster-pages", debug);
        // Keep both sides of each comparison together on runners with a short GPU slot.
        const auto middle = check.shots.begin() + 2 * (check.shots.size() / 4);
        if (firstHalf)
            check.shots.erase(middle, check.shots.end());
        else if (secondHalf)
            check.shots.erase(check.shots.begin(), middle);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            while (check.draw(i)) {
            }
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        const auto adapterName = check.pipeline->adapter();
        if (!firstHalf)
            check.runMissingShaderCheck();
        std::ofstream(out / "scroll.json") << check.describe();
        std::cout << "scroll " << check.shots.size() << " shots " << adapterName << '\n';
        return 0;
    }
    if (edits) {
        editcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "edits.json") << check.describe();
        std::cout << "edits " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (denseLit) {
        denselight::Check check(root / "shaders", root / "clusters", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            while (check.draw(i)) {
            }
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "denselight.json") << check.describe();
        std::cout << "dense light " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (overlay) {
        hudcheck::Check check(root / "shaders", debug);
        std::ofstream(out / "hud.json") << check.describe();
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.capture(out / (check.shots[i].name + ".png"));
        }
        std::cout << "hud " << check.shots.size() << " shots " << check.adapter() << '\n';
        return 0;
    }
    if (views) {
        viewcheck::Check check(root / "shaders", root / "robot.rig", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            check.session->pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "views.json") << check.describe();
        std::cout << "views " << check.shots.size() << " shots " << check.session->pipeline->adapter() << '\n';
        return 0;
    }
    if (baked) {
        bakedcheck::Check check(root / "shaders", root / "clusters", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            if (!check.draw(i))
                throw std::runtime_error("Pending cluster allocation in " + check.shots[i].name);
            check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "baked.json") << check.describe();
        std::cout << "baked " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
        return 0;
    }
    if (reflections) {
        reflectcheck::Check check(root / "shaders", debug);
        for (std::size_t i = 0; i < check.shots.size(); ++i) {
            check.draw(i);
            if (check.pipeline)
                check.pipeline->capture(out / (check.shots[i].name + ".png"));
        }
        std::ofstream(out / "reflections.json") << check.describe();
        std::cout << "reflections " << check.shots.size() << " shots\n";
        return 0;
    }
    if (bloom)
        return bloomMain(root, out, debug);
    if (receivers)
        return receiver::run(root, out, debug);
    if (temporal)
        return temporalMain(root, out, debug);
    if (vectors) {
        const auto rig = read(root / "robot.rig");
        for (unsigned step = 0; step < vectorcheck::names.size(); ++step) {
            vectorcheck::Check check(root, debug, step, rig);
            std::cout << vectorcheck::names[step] << ' ' << check.pipeline->adapter() << '\n';
            for (unsigned i = 0; i < 4; ++i) {
                const auto name = std::string(vectorcheck::names[step]) + "-" + std::to_string(i);
                std::ofstream(out / (name + ".json")) << check.draw(i);
                check.pipeline->capture(out / (name + ".png"));
            }
        }
        return 0;
    }
    if (ground)
        return terrainMain(root, out, debug);
    for (auto sun : {Sun::map, Sun::pages, Sun::cascades}) {
        Check check(root, sun, debug);
        std::cout << suns[size_t(sun)] << ' ' << check.pipeline->adapter() << '\n';
        for (std::size_t i = 0; i < frames.size(); ++i) {
            check.draw(Frame(i));
            const auto file = out / (std::string(suns[size_t(sun)]) + "-" + frames[i] + ".png");
            check.pipeline ? check.pipeline->capture(file) : check.device->capture(file);
        }
    }
    std::ofstream shapes(out / "vertex.jsonl");
    for (int mode = 0; mode < int(vertex::modes.size()); ++mode) {
        vertex::Check check({.width = width, .height = height, .shaderDirectory = root / "shaders", .debug = debug, .repeatable = true},
                            mode);
        std::cout << "vertex " << vertex::modes[std::size_t(mode)] << ' ' << check.pipeline->adapter() << '\n';
        const auto count = mode == 3 ? vertex::skinFrames.size() : vertex::frames.size();
        for (std::size_t i = 0; i < count; ++i) {
            check.draw(unsigned(i));
            const std::string name = mode == 3 ? vertex::skinFrames[i] : vertex::frames[i];
            check.pipeline->capture(out / ("vertex-" + std::string(vertex::modes[std::size_t(mode)]) + "-" + name + ".png"));
        }
        shapes << check.log.str();
    }
    // Fitted sun cascades over a long ground: coverage, then turning and moving, at 4K.
    for (auto set : {Reach::coverage, Reach::motion}) {
        std::ofstream(out / (std::string(Reach::sets[set]) + ".json")) << Reach::describe(set);
        Reach reach(root, set, debug);
        std::cout << "reach " << Reach::sets[set] << '\n';
        const auto names = Reach::frames(set);
        for (unsigned i = 0; i < names.size(); ++i) {
            reach.draw(i);
            reach.pipeline->capture(out / (names[i] + ".png"));
        }
    }
    // Shadow receivers on curved ground. See receiver.mjs.
    return receiver::run(root, out, debug);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
