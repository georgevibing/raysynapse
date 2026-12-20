// SPDX-License-Identifier: MIT
// kit-check --temporal: temporal antialiasing of thin detail on the GPU.
// An orthographic view pans over wires, grille slats and small emitters, 120 frames out and
// back, then separately through an occluder, a moving light, a 1 EV exposure jump (manual and
// automatic), a resize and a cut. Each run is drawn with single sampling (the control), the
// stock temporal resolve and the opt-ins. A separate pipeline draws the same scene 8 and 16
// times larger with one sample per pixel and Measurement::exposed: check.mjs --temporal
// box-filters that into the current-time reference. The scene is grey, so one channel holds
// all of its light. See temporal.mjs for the limits and docs/lighting-motion.md.
#pragma once
#include <engine/device/pipeline.hpp>
#include <engine/render/atmosphere.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>

#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace temporalcheck {
using namespace engine;
namespace fs = std::filesystem;
// The view, in pixels, and the reference margin: the pan moves 0.375 pixels a frame and turns
// back after 60 frames, 22.5 pixels.
constexpr unsigned width = 320, height = 180, margin = 24;
constexpr float pixel = .01f; // Metres per pixel at the view's scale.
constexpr float pan = .375f;  // Pixels per frame. 8 and 16 times it are whole numbers.

// single: Sampling::single, the control. stock: temporal with the default resolve.
// guarded, centred: Effects::guardHistory, Effects::recenter. held: Effects::holdDetail, which
// runs at one scene sample only.
enum Mode { single, stock, guarded, centred, held, heldCentred };
constexpr std::array modeNames{"single", "stock", "guarded", "centred", "held", "held-centred"};
// What happens during a run. Each starts with a cut.
//  pan: 120 frames out and back. occluder: a dark card crosses the view. light: the sun turns
//  a degree a frame with Effects::continuousLighting. exposure: Lighting::exposure doubles at
//  frame 20 (a cut). automatic: automatic exposure jumps 1 EV at frame 20 (history rescaled).
//  resize: 240x135 for frames 20-22, then 320x180 again (a cut). cut: ViewInput::cut at 20.
//  walk: the sun map follows the view each frame, shadows on, history view (Finish::debug 4).
//  cold: a new pipeline draws one frame of an event run, at the frame given by `at`.
//  reference: the separate one-sample pipeline, `samples` times larger (8 or 16).
//  refused: the combinations Effects::holdDetail refuses, then a good frame on the same pipeline.
enum Event { pans, occluder, light, exposure, automatic, resize, cut, walk, cold, reference, refused };
constexpr std::array eventNames{"pan", "occluder", "light", "exposure", "automatic", "resize", "cut", "walk", "cold",
                                "reference", "refused"};
// window: Pipeline::draw. target: Pipeline::renderTo target 0, shown by the HUD.
// targets: the same, while target 1 draws the pan backwards with its own history.
enum Route { window, target, targets };
struct Step {
    std::string name;
    Event event;
    Mode mode;
    unsigned samples; // Scene samples, or the reference scale.
    Route route;
    int frames;
    Event of = pans; // cold: the run it starts again.
    int at = 0;      // cold: its frame. reference: the run's frame it draws.
};
constexpr int eventFrame = 20; // When exposure, automatic, resize and cut happen.
constexpr int eventFrames = 40;

inline std::vector<Step> makeSteps() {
    std::vector<Step> steps;
    const auto add = [&](Event e, Mode m, unsigned samples, Route route = window) {
        std::string name = std::string(eventNames[e]) + "-" + modeNames[m] + "-" + std::to_string(samples) + "x";
        if (route == target)
            name += "-target";
        if (route == targets)
            name += "-targets";
        steps.push_back({name, e, m, samples, route, e == pans ? 120 : e == walk ? 30 : eventFrames});
    };
    for (unsigned samples : {1u, 4u}) {
        for (Mode m : {single, stock, held})
            for (Event e : {pans, occluder, light, exposure, automatic, resize, cut})
                if (m != held || samples == 1)
                    add(e, m, samples);
        for (Mode m : {guarded, centred, heldCentred})
            if (m != heldCentred || samples == 1)
                add(pans, m, samples);
        add(pans, samples == 1 ? held : stock, samples, target);
        add(pans, samples == 1 ? held : stock, samples, targets);
        // A cut, a manual exposure jump and a resize start history again: one cold frame each.
        for (Mode m : {single, stock, held})
            for (Event e : {exposure, resize, cut}) {
                if (m == held && samples != 1)
                    continue;
                const int at = e == resize ? eventFrame + 3 : eventFrame;
                steps.push_back({std::string("cold-") + eventNames[e] + "-" + modeNames[m] + "-" + std::to_string(samples) + "x",
                                 cold, m, samples, window, 1, e, at});
            }
    }
    add(walk, stock, 1);
    add(walk, held, 1);
    steps.push_back({"refused", refused, held, 1, window, 1});
    // References: the still scene, and the turning sun at four frames.
    for (unsigned scale : {8u, 16u})
        steps.push_back({"reference-still-" + std::to_string(scale), reference, single, scale, window, 1, pans, 0});
    for (int at : {10, 20, 30, 39})
        steps.push_back({"reference-light-" + std::to_string(at), reference, single, 16, window, 1, light, at});
    return steps;
}

struct Check {
    render::Scene scene;
    int occluderNode = -1;
    fs::path root;
    bool debug = false;
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned current = 0; // samples * 4 + route + 1 of the pipeline, or 100 + scale for a reference.
    gpu::Hud hud;
    std::string readings; // Exposure readings of the latest run, as JSON.
    std::string refusals; // What the refused step's attempts threw, one per line.
    std::unique_ptr<render::atmosphere::Atlas> air;

    explicit Check(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto grey = [&](const char* name, float base, float glow = 0) {
            return b.material({.name = name, .base = {base, base, base, 1}, .emissive = glm::vec3(glow), .roughness = 1});
        };
        const auto card = grey("Card", .5f), dark = grey("Dark card", .02f), wire = grey("Wire", .02f),
                   bright = grey("Bright wire", .9f), lamp = grey("Lamp", 0, 6), cover = grey("Occluder", .1f);
        const auto put = [](float x, float y, float z, float angle = 0) {
            return glm::rotate(glm::translate(glm::mat4(1), {x * pixel, y * pixel, z}), angle, {0, 0, 1});
        };
        const auto bar = [&](auto m, float length, float thick, glm::mat4 at) {
            return b.mesh(b.geometry(render::box(length * pixel, thick * pixel, .004f)), m, at);
        };
        // Pixel coordinates from the view's centre at the start of the pan, x right and y up.
        (void)b.mesh(b.geometry(render::plane(6, 3)), card, put(0, 0, 0));
        (void)b.mesh(b.geometry(render::plane(1.2f, .7f)), dark, put(95, -55, .01f)); // Lower right.
        // Dark wires on the grey card: three widths, nearly level, sloped and nearly upright.
        bar(wire, 260, .35f, put(-10, 70.3f, .3f, .012f));
        bar(wire, 260, .6f, put(-10, 50.6f, .3f, -.05f));
        bar(wire, 260, 1, put(-10, 30.2f, .3f, .21f));
        bar(wire, 120, .45f, put(-120, -20, .3f, 1.49f));
        // A grille: twelve upright slats, half a pixel wide, 2.3 pixels apart.
        for (int i = 0; i < 12; ++i)
            bar(wire, 70, .5f, put(-60 + 2.3f * float(i), -40, .3f, 1.5707964f));
        // On the dark card: a thin bright wire and small emitters.
        bar(bright, 100, .4f, put(95, -30.4f, .3f, .03f));
        for (int i = 0; i < 4; ++i) {
            const float side = i % 2 ? 1.f : .5f;
            (void)b.mesh(b.geometry(render::plane(side * pixel, side * pixel)), lamp,
                         put(55 + 22 * float(i), -62.3f + 3.1f * float(i), .3f));
        }
        occluderNode = int(b.mesh(b.geometry(render::box(60 * pixel, 3, .01f)), cover, put(-400, 0, 1)).index());
        scene = b.finish();
    }

    static float shift(const Step& step, int i) {
        if (step.event == pans)
            return pan * float(i < 60 ? i : 120 - i);
        return pan * float(i);
    }
    // The orthographic camera of frame i, `extra` pixels wider to the right.
    static render::Perspective camera(float shifted, unsigned w, unsigned h, unsigned extra = 0) {
        const float x = (shifted + float(extra) * .5f) * pixel;
        render::Perspective c{{x, 0, 5}, {0, 0, -1}, .8f, float(w + extra) / float(h), .1f, 20};
        c.orthoHeight = float(height) * pixel;
        return c;
    }
    void use(unsigned key, const gpu::Config& config, const gpu::Quality& quality) {
        if (pipeline && key == current)
            return;
        pipeline.reset();
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        current = key;
    }
    gpu::Config config(unsigned w, unsigned h) const {
        gpu::Config c{.width = w, .height = h, .shaderDirectory = root / "shaders", .canvas = "#view"};
        c.debug = debug;
        c.offscreenClear = {0, 0, 0, 1};
        return c;
    }
    // Places the occluder and returns the lighting and effects of frame i of a run.
    void state(Event e, int i, gpu::Lighting& light, gpu::Effects& effects) {
        light.clear = {0, 0, 0, 1};
        light.ambient = glm::vec3(.2f);
        light.radiance = glm::vec3(2.5f);
        float angle = .35f;
        if (e == Event::light) {
            angle += .01745f * float(i);
            effects.continuousLighting = true;
        }
        light.direction = glm::normalize(glm::vec3(std::sin(angle), .3f, std::cos(angle)));
        light.exposure = e == exposure && i >= eventFrame ? 2.f : 1.f;
        auto& cover = scene.nodes[std::size_t(occluderNode)];
        const float x = e == occluder ? -190.f + 8.f * float(i) : -400.f;
        cover.local = cover.world = glm::translate(glm::mat4(1), {x * pixel, 0, 1});
        effects.extent = 4;
        effects.shadows = e == walk;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        if (e == automatic) {
            // Pinned automatic exposure at a gain of 1, then of 2 from frame 20, adapting at once.
            const float ev = i >= eventFrame ? -1.2631f : -.2631f;
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .minimum = ev, .maximum = ev + 1e-4f,
                                .brighter = 1000, .darker = 1000, .seconds = 1 / 60.f};
        }
    }
    static void configure(Mode m, gpu::Effects& effects) {
        effects.feedback = .9f;
        effects.guardHistory = m == guarded;
        effects.recenter = m == centred || m == heldCentred;
        effects.holdDetail = m == held || m == heldCentred;
    }
    void refuse(const char* what, auto&& attempt) {
        try {
            attempt();
            refusals += std::string(what) + ": accepted\n";
        } catch (const std::invalid_argument& e) {
            refusals += std::string(what) + ": " + e.what() + "\n";
        }
    }
    // Each refused combination on its own pipeline, then a held frame on the first one again.
    void drawRefused() {
        refusals.clear();
        gpu::Lighting light;
        gpu::Effects effects;
        state(pans, 0, light, effects);
        configure(held, effects);
        // A perspective view: orthographic views have their own refusals.
        render::ViewInput view{.camera = camera(0, width, height), .width = width, .height = height,
                               .sampling = render::Sampling::temporal, .cut = true};
        view.camera.orthoHeight = 0;
        const auto attempt = [&](const char* what, auto&& setup, auto&& change) {
            refuse(what, [&] {
                pipeline.reset();
                current = 0;
                gpu::Quality quality{.photometric = true, .outputPass = true};
                setup(quality);
                pipeline = std::make_unique<gpu::Pipeline>(scene, config(width, height), quality);
                auto e = effects;
                change(e);
                pipeline->draw(view, light, e);
            });
        };
        const auto keep = [](auto&) {};
        attempt("four samples", [](gpu::Quality& q) { q.sceneSamples = 4; }, keep);
        attempt("guardHistory", keep, [](gpu::Effects& e) { e.guardHistory = true; });
        attempt("coverageBloom", keep, [](gpu::Effects& e) { e.finish.coverageBloom = true; });
        if (!air)
            air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
        attempt("atmosphere", [&](gpu::Quality& q) { q.atmosphere = air.get(); }, keep);
        attempt("single-frame lighting", [](gpu::Quality& q) { q.photometric = q.outputPass = false; }, keep);
        // Recovery: after the refusals, a good pipeline draws the held frame.
        attempt("one sample", keep, keep);
    }
    void draw(const Step& step, int i) {
        if (step.event == refused) {
            drawRefused();
            return;
        }
        if (step.event == reference) {
            const unsigned w = (width + margin) * step.samples, h = height * step.samples;
            use(100 + step.samples, config(w, h), {.photometric = true});
            gpu::Lighting light;
            gpu::Effects effects;
            state(step.of, step.at, light, effects);
            effects.measurement = gpu::Measurement::exposed;
            effects.channel = 0;
            pipeline->draw({.camera = camera(shift({.event = step.of}, step.at), width, height, margin),
                            .width = w, .height = h, .sampling = render::Sampling::single, .cut = true},
                           light, effects);
            return;
        }
        const Event e = step.event == cold ? step.of : step.event;
        const int frame = step.event == cold ? step.at : i;
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.sceneSamples = step.samples;
        if (step.event == cold || i == 0)
            current = 0; // A run starts on a new pipeline.
        use(step.samples * 4 + unsigned(step.route) + 1, config(width, height), quality);
        gpu::Lighting light;
        gpu::Effects effects;
        state(e, frame, light, effects);
        configure(step.mode, effects);
        if (e == walk) {
            effects.center = glm::vec3(shift(step, i) * pixel, 0, 0); // As a game's sun map follows its player.
            effects.finish.debug = 4;
            light.direction = glm::normalize(glm::vec3(.3f, .5f, 1));
        }
        unsigned w = width, h = height;
        if (e == resize && frame >= eventFrame && frame < eventFrame + 3)
            w = width * 3 / 4, h = height * 3 / 4;
        render::ViewInput view{.camera = camera(shift(step, frame), w, h), .width = w, .height = h,
                               .sampling = step.mode == single ? render::Sampling::single : render::Sampling::temporal,
                               .cut = frame == 0 || (e == cut && frame == eventFrame)};
        view.camera.aspect = float(width) / float(height);
        if (step.route == window) {
            pipeline->resize(w, h);
            pipeline->setHud({});
            pipeline->draw(view, light, effects);
        } else {
            const std::array shapes{gpu::RenderTarget{.width = width, .height = height, .clearHint = {0, 0, 0, 1}},
                                    gpu::RenderTarget{.width = width, .height = height, .clearHint = {0, 0, 0, 1}}};
            if (i == 0)
                pipeline->setTargets(std::span(shapes.data(), step.route == targets ? 2u : 1u));
            hud.clear();
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->setHud({});
            pipeline->renderTo(0, view, light, effects);
            if (step.route == targets) {
                auto other = view;
                other.camera = camera(shift(step, 119 - frame), width, height);
                pipeline->renderTo(1, other, light, effects);
            }
            pipeline->present(hud);
        }
        if (e == automatic) {
            const auto r = pipeline->exposure();
            char text[96];
            std::snprintf(text, sizeof(text), "%s[%d,%.6g]", i ? "," : "", i, r ? r->gain : 0.);
            readings = (i ? readings : std::string()) + text;
        }
    }
    static std::string describe(const Step& step, const std::string& gains = {}) {
        char text[240];
        std::snprintf(text, sizeof(text),
                      R"({"name":"%s","event":"%s","mode":"%s","samples":%u,"route":%d,"frames":%d,"at":%d,"of":"%s")",
                      step.name.c_str(), eventNames[step.event], modeNames[step.mode], step.samples, int(step.route),
                      step.frames, step.at, eventNames[step.of]);
        return std::string(text) + (step.event == automatic ? ",\"gains\":[" + gains + "]}" : "}");
    }
    std::string json(const Step& step) const {
        if (step.event != refused)
            return describe(step, readings);
        std::string quoted;
        for (const char c : refusals)
            quoted += c == '"' ? std::string("\\\"") : c == '\n' ? std::string("\\n") : std::string(1, c);
        auto text = describe(step);
        return text.substr(0, text.size() - 1) + ",\"refusals\":\"" + quoted + "\"}";
    }
};
} // namespace temporalcheck
