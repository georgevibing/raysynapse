// SPDX-License-Identifier: MIT
// kit-check --temporal: temporal antialiasing of thin detail on the GPU.
// An orthographic view pans over wires, grille slats and small emitters, 120 frames out and
// back, then separately through an occluder, a moving light, a 1 EV exposure jump (manual and
// automatic), a resize and a cut. Each run is drawn with single sampling (the control) and the
// stock temporal resolve, and the pan also with Effects::guardHistory and Effects::recenter.
// The shared resolve repeats the pan at native, 67% and 50%, then holds the camera still
// and follows a moving lamp. A separate pipeline draws the same scene 8 and 16
// times larger with one sample per pixel and Measurement::exposed: check.mjs --temporal
// box-filters that into the current-time reference. The scene is grey, so one channel holds
// all of its light. See temporal.mjs for the limits and docs/lighting-motion.md.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#ifdef KIT_CHECK_THIN_GEOMETRY
#include <raysynapse/render/thin.hpp>
#endif
#ifdef KIT_CHECK_RECORD_INPUTS
#include "record/input.hpp"
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace temporalcheck {
using namespace raysynapse;
namespace fs = std::filesystem;
// The view, in pixels, and the reference margin: the pan moves 0.375 pixels a frame and turns
// back after 60 frames, 22.5 pixels.
constexpr unsigned width = 320, height = 180, margin = 24;
constexpr float pixel = .01f; // Metres per pixel at the view's scale.
constexpr float pan = .375f;  // Pixels per frame. 8 and 16 times it are whole numbers.

// single: Sampling::single, the control. stock: temporal with the default resolve.
// guarded, centred: Effects::guardHistory, Effects::recenter.
enum Mode { single, stock, guarded, centred, nativeScale, scale67, scale50, ceiling };
constexpr std::array modeNames{"single", "stock", "guarded", "centred", "native", "scale67", "scale50", "ceiling"};
#ifdef KIT_CHECK_TEMPORAL_CEILING
constexpr unsigned spatialScale = KIT_CHECK_TEMPORAL_CEILING;
#else
constexpr unsigned spatialScale = 1;
#endif
constexpr auto scaleFor(Mode m) {
    using Scale = gpu::TemporalScale;
    return m == nativeScale ? Scale::native : m == scale67 ? Scale::percent67 : m == scale50 ? Scale::percent50 : Scale::off;
}
// What happens during a run. Each starts with a cut.
//  pan: 120 frames out and back. occluder: a dark card crosses the view. light: the sun turns
//  a degree a frame with Effects::continuousLighting. exposure: Lighting::exposure doubles at
//  frame 20 (a cut). automatic: automatic exposure jumps 1 EV at frame 20 (history rescaled).
//  resize: 240x135 for frames 20-22, then 320x180 again (a cut). cut: ViewInput::cut at 20.
//  walk: the sun map follows the view each frame, shadows on, history view (Finish::debug 4).
//  cold: a new pipeline draws one frame of an event run, at the frame given by `at`.
//  reference: the separate one-sample pipeline, `samples` times larger (8 or 16).
//  still: 120 frames with a fixed lens. trail: one moving 16 px square over the dark card.
//  slide: a turned card moves past the wall while the lens pans, so its outline and the wall
//  behind move apart by about a pixel a frame, as a person or a post does on a walk.
//  skyline, mirror: the same card before open sky, and before a wall that mirrors the sky.
//  start: thin wires halfway to a wall, seen in perspective. The camera hardly moves for 12 frames and then
//  passes them at 4 pixels a frame on the wall and 8 on the wires. leave: the wires go and the camera stays.
//  drive: the first half of the pan with everything 100 times larger. The camera covers 0.375 m a frame, 22.5 m/s
//  at 60 frames a second, and nothing on the screen may tell. roll: the camera leans 6 degrees to either side and
//  passes level at frames 20 and 40, at its fastest.
enum Event { pans, occluder, light, exposure, automatic, resize, cut, walk, cold, reference, still, trail, slide, skyline, mirror,
             start, leave, drive, roll };
constexpr bool parts(Event e) { return e == start || e == leave; }
constexpr bool slides(Event e) { return e == slide || e == skyline || e == mirror; }
constexpr std::array eventNames{"pan", "occluder", "light", "exposure", "automatic", "resize", "cut", "walk", "cold",
                                "reference", "still", "trail", "slide", "skyline", "mirror", "start", "leave", "drive", "roll"};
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
    // Two 5120 × 2880 targets exceed the 768 MiB of a browser. Split both
    // target controls into identical adjacent views on output pixel boundaries.
    unsigned columns() const { return mode == ceiling && route != window && spatialScale == 16 ? 2 : 1; }
};
constexpr int eventFrame = 20; // When exposure, automatic, resize and cut happen.
constexpr int eventFrames = 40;
constexpr std::array slideFrames{9, 14, 20, 27, 33, 39}; // Compared with a 16 x 16 reference.
constexpr int partFrame = 12, partFrames = 20; // When start and leave set off.
constexpr std::array partedFrames{15, 17, 19};
// Pixels that start and leave have moved on the wall by frame i.
constexpr float large = 100; // How much larger drive is.
constexpr int rollFrames = 41;
constexpr float parted(int i) { return i < partFrame ? .04f * float(i) : .44f + 4.f * float(i - partFrame + 1); }

inline std::vector<Step> makeSteps() {
    std::vector<Step> steps;
    const auto add = [&](Event e, Mode m, unsigned samples, Route route = window) {
        std::string name = std::string(eventNames[e]) + "-" + modeNames[m] + "-" + std::to_string(samples) + "x";
        if (route == target)
            name += "-target";
        if (route == targets)
            name += "-targets";
        steps.push_back({name, e, m, samples, route,
                         e == pans || e == still ? 120 : e == drive ? 60 : e == roll ? rollFrames : e == walk ? 30
                         : parts(e) ? partFrames : eventFrames});
    };
    for (unsigned samples : {1u, 4u}) {
        for (Mode m : {single, stock, nativeScale, scale67, scale50})
            for (Event e : {pans, occluder, light, exposure, automatic, resize, cut, slide})
                add(e, m, samples);
        for (Mode m : {guarded, centred})
            add(pans, m, samples);
        for (Mode m : {stock, nativeScale, scale67, scale50}) {
            add(pans, m, samples, target);
            add(pans, m, samples, targets);
        }
        for (Mode m : {nativeScale, scale67, scale50}) {
            add(still, m, samples);
            add(trail, m, samples);
        }
        // A cut, a manual exposure jump and a resize start history again: one cold frame each.
        for (Mode m : {single, stock, nativeScale, scale67, scale50})
            for (Event e : {exposure, resize, cut}) {
                const int at = e == resize ? eventFrame + 3 : eventFrame;
                steps.push_back({std::string("cold-") + eventNames[e] + "-" + modeNames[m] + "-" + std::to_string(samples) + "x",
                                 cold, m, samples, window, 1, e, at});
            }
    }
    for (Mode m : {stock, nativeScale, scale67, scale50})
        add(walk, m, 1);
    for (Mode m : {single, stock, nativeScale, scale67, scale50})
        add(skyline, m, 1);
    // A mirrored view at native size draws the stock resolve (Quality::temporalScale).
    for (Mode m : {single, stock, scale67, scale50})
        add(mirror, m, 1);
    for (Mode m : {nativeScale, scale67, scale50})
        for (Event e : {start, leave})
            add(e, m, 1);
    for (Mode m : {single, stock, nativeScale, scale67, scale50})
        for (Event e : {drive, roll})
            add(e, m, 1);
    // References: the still scene, and the turning sun at four frames.
    for (unsigned scale : {8u, 16u})
        steps.push_back({"reference-still-" + std::to_string(scale), reference, single, scale, window, 1, pans, 0});
    for (int at : {10, 20, 30, 39})
        steps.push_back({"reference-light-" + std::to_string(at), reference, single, 16, window, 1, light, at});
    for (Event e : {slide, skyline, mirror})
        for (int at : slideFrames)
            steps.push_back({std::string("reference-") + eventNames[e] + "-" + std::to_string(at), reference, single, 16,
                             window, 1, e, at});
    for (Event e : {start, leave})
        for (int at : partedFrames)
            steps.push_back({std::string("reference-") + eventNames[e] + "-" + std::to_string(at), reference, single, 16,
                             window, 1, e, at});
#ifdef KIT_CHECK_RECORD_INPUTS
    if (kit_record::pilot()) {
        std::erase_if(steps, [](const Step& step) {
            return step.name != "pan-native-1x" && step.name != "pan-scale67-4x-targets" &&
                   step.name != "automatic-scale50-4x" && step.name != "resize-scale67-1x" &&
                   step.name != "still-scale50-4x" && step.name != "pan-stock-1x";
        });
        for (auto& s : steps)
            s.frames = s.event == automatic || s.event == resize ? 25 : 4;
    }
#endif
#ifdef KIT_CHECK_TEMPORAL_CEILING
    // Keep the scorer's controls. Draw one independent native reference for
    // every camera and event, including warmup, holds and the reverse view.
    std::vector<Step> selected;
    for (auto step : steps) {
        if (step.event == reference ||
            (step.mode == single && (step.event == pans || (step.event == automatic && step.samples == 1))))
            selected.push_back(step);
        if (step.mode != nativeScale || step.samples != 1)
            continue;
        if (step.event == walk)
            selected.push_back(step); // Retain the actual history diagnostic as a separate control.
        step.mode = ceiling;
        step.name.replace(step.name.find("-native-"), 8, "-ceiling-");
        selected.push_back(step);
    }
    return selected;
#else
#ifdef KIT_CHECK_RECORD_FOREGROUND
    // At scale off the width stream belongs to the main pass. Only scaled
    // steps submit an independent layer at full output resolution.
    std::erase_if(steps, [](auto& s) { return scaleFor(s.mode) == gpu::TemporalScale::off; });
#endif
    return steps;
#endif
}

struct Check {
    render::Scene scene;
#ifdef KIT_CHECK_THIN_GEOMETRY
    std::vector<render::ThinFeature> widths;
#endif
    int wallNode = -1, occluderNode = -1, slideNode = -1, mirrorNode = -1;
    std::vector<std::pair<std::size_t, glm::mat4>> fence; // The wires of start and leave.
    std::size_t lampNode{};
    glm::mat4 lampHome{1};
    unsigned internalWidth{}, internalHeight{};
    std::string card; // The first pipeline's. The others have to draw on the same one.
    std::string history;
    std::string coverage;
    fs::path root;
    bool debug = false;
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned current = 0; // samples * 4 + route + 1 of the pipeline, or 100 + scale for a reference.
    gpu::Hud hud;
    gpu::ReflectionPlane wall{.center = {0, 0, 0}, .normal = {0, 0, 1}, .tangent = {1, 0, 0}, .halfExtent = {3, 1.5f},
                              .maxRoughness = .5f};
    std::string readings; // Exposure readings of the latest run, as JSON.
    std::array<float, eventFrames> metered{}; // Gain of the matching automatic single-sample sequence.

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
        wallNode = int(b.mesh(b.geometry(render::plane(6, 3)), card, put(0, 0, 0)).index());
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
            lampHome = put(55 + 22 * float(i), -62.3f + 3.1f * float(i), .3f);
            lampNode = b.mesh(b.geometry(render::plane(side * pixel, side * pixel)), lamp, lampHome).index();
        }
        occluderNode = int(b.mesh(b.geometry(render::box(60 * pixel, 3, .01f)), cover, put(-400, 0, 1)).index());
        slideNode = int(b.mesh(b.geometry(render::plane(70 * pixel, 30 * pixel)), cover, put(-400, 0, 1)).index());
        const auto polished = b.material({.name = "Mirror", .base = {.8f, .8f, .8f, 1}, .roughness = .05f, .metallic = 1});
        mirrorNode = int(b.mesh(b.geometry(render::plane(6, 3)), polished, put(0, 0, 0)).index());
        // Halfway to the wall a pixel is half as wide.
        const std::array thick{.35f, .5f, .7f, 1.f, 1.5f};
        for (std::size_t i = 0; i < thick.size(); ++i) {
            const auto at = put(.5f * (-10 + 30 * float(i)), 0, 2.5f, 1.45f + .06f * float(i));
            fence.emplace_back(bar(wire, 60, .5f * thick[i], at).index(), at);
        }
        scene = b.finish();
#ifdef KIT_CHECK_THIN_GEOMETRY
        scene.thin.resize(scene.vertices.size());
        for (const auto& d : scene.draws) {
            if (d.material != wire.index() && d.material != bright.index() && d.material != lamp.index())
                continue;
            const auto size = d.maximum - d.minimum;
            for (auto index : std::span(scene.indices).subspan(d.firstIndex, d.indexCount)) {
                const auto p = scene.vertices[index].position;
                auto& f = scene.thin[index];
                f.across = {0, p.y < 0 ? -1.f : 1.f, 0, size.y};
                if (d.material == lamp.index())
                    f.secondary = {p.x < 0 ? -1.f : 1.f, 0, 0, size.x};
            }
        }
        render::validateThinFeatures(scene);
#endif
    }

    static float shift(const Step& step, int i) {
        if (step.event == still || step.event == trail || step.event == roll)
            return 0;
        if (parts(step.event))
            return step.event == start ? parted(i) : 0;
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
    // The camera of frame i of a run that moves faster than a walk.
    static render::Perspective moved(Event e, int i, render::Perspective c) {
        if (e == drive) {
            c.eye *= large;
            c.orthoHeight *= large;
            c.nearClip *= large;
            c.farClip *= large;
        }
        if (e == roll) {
            const float angle = .105f * std::sin(.314159265f * float(i));
            c.up = {std::sin(angle), std::cos(angle), 0};
        }
        return c;
    }
    // The same view of the wall in perspective, with `extra` pixels shared between both sides.
    static render::Perspective lens(float shifted, unsigned w, unsigned h, unsigned extra = 0) {
        return {{shifted * pixel, 0, 5}, {0, 0, -1}, 2 * std::atan(float(height) * pixel * .1f), float(w + extra) / float(h), .1f, 20};
    }
    void use(unsigned key, const gpu::Config& config, const gpu::Quality& quality) {
        if (pipeline && key == current)
            return;
        pipeline.reset();
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        current = key;
        if (card.empty())
            card = pipeline->adapter();
        else if (card != pipeline->adapter())
            throw std::runtime_error("The check went from " + card + " to " + pipeline->adapter() +
                                     ". Run it again with fewer programs on the graphics card");
    }
    gpu::Config config(unsigned w, unsigned h) const {
        gpu::Config c{.width = w, .height = h, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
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
        // On the view the card moves 0.9 px right and 0.35 px up a frame, the wall 0.375 px left.
        auto& card = scene.nodes[std::size_t(slideNode)];
        const float t = float(i);
        card.local = card.world = slides(e)
            ? glm::rotate(glm::translate(glm::mat4(1), {(12 + (.9f + pan) * t) * pixel, (-8 + .35f * t) * pixel, 1}), .35f, {0, 0, 1})
            : glm::translate(glm::mat4(1), {-400 * pixel, 0, 1});
        // The card stands alone before the sky or the mirror.
        for (std::size_t n = 0; n < scene.nodes.size(); ++n)
            scene.nodes[n].visible = int(n) == mirrorNode ? e == mirror : int(n) == slideNode || (e != skyline && e != mirror);
        for (const auto& [index, home] : fence) {
            auto& node = scene.nodes[index];
            node.visible = parts(e);
            node.local = node.world = glm::translate(glm::mat4(1), {e == leave ? parted(i) * pixel : 0, 0, 0}) * home;
        }
        if (parts(e))
            for (std::size_t n = 0; n < scene.nodes.size(); ++n)
                if (int(n) != wallNode && std::ranges::none_of(fence, [&](const auto& w) { return w.first == n; }))
                    scene.nodes[n].visible = false;
        if (e == skyline || e == mirror)
            light.clear = {.35f, .35f, .35f, 1};
        // Move only the fourth lamp. The fixed lens sees its left edge at x=176+4i
        // and its top at y=154. The clear comparison strip contains no other lamps.
        auto& lamp = scene.nodes[lampNode];
        lamp.local = lamp.world = lampHome;
        if (e == trail) {
            const auto pose = glm::translate(glm::mat4(1), {(24.f + 4.f * float(i)) * pixel, -72 * pixel, 1});
            lamp.local = lamp.world = glm::scale(pose, {16, 16, 1});
        }
        for (auto& node : scene.nodes)
            node.world = e == drive ? glm::scale(glm::mat4(1), glm::vec3(large)) * node.local : node.local;
        effects.extent = 4;
        effects.shadows = e == walk;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        if (e == mirror)
            effects.reflections = 1;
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
        effects.recenter = m == centred;
    }
    // A stationary camera does not guarantee a stationary image. Change one
    // draw at a time without motion or a generation stamp, then undo the edit.
    // This pipeline never feeds the scored still sequence.
    void checkEdits(const gpu::Quality& quality) {
        enum Edit { original, node, visibility, emission, colour, caster, map };
        constexpr std::array names{"restore", "node visibility", "draw visibility", "emission", "base colour",
                                   "castsShadow", "castsShadowMap"};
        struct Policy : render::ScenePolicy {
            unsigned lamp = 0, cover = 0;
            Edit edit = original;
            void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
                if (id == lamp && edit == visibility)
                    style.visible = false;
                if (id == lamp && edit == emission)
                    style.emissive = glm::vec3(0);
                if (id == cover && edit == colour)
                    style.base = glm::vec4(.9f, .9f, .9f, 1);
                if (id == cover && edit == caster)
                    style.castsShadow = false;
                if (id == cover && edit == map)
                    style.castsShadowMap = false;
            }
        } policy;
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            if (scene.draws[id].node == lampNode)
                policy.lamp = id;
            if (scene.draws[id].node == unsigned(occluderNode))
                policy.cover = id;
        }
        gpu::Lighting light;
        gpu::Effects effects;
        state(still, 0, light, effects);
        configure(nativeScale, effects);
        effects.shadows = true;
        auto& cover = scene.nodes[std::size_t(occluderNode)];
        cover.local = cover.world = glm::translate(glm::mat4(1), {0, 0, .7f});
        gpu::Pipeline probe(scene, config(width, height), quality);
        const auto hold = [&](Edit edit) {
            policy.edit = edit;
            scene.nodes[lampNode].visible = edit != node;
            for (int tick = 0; tick < 3; ++tick) {
                probe.draw({.camera = camera(0, width, height), .width = width, .height = height,
                            .sampling = render::Sampling::temporal},
                           light, effects, policy);
                const auto active = probe.temporalState();
                const bool ready = tick == 2 && active.technique == gpu::TemporalTechnique::supersampled;
                if (active.coverage != (ready ? gpu::TemporalCoverage::estimated : gpu::TemporalCoverage::none))
                    throw std::runtime_error(std::string("Wrong temporal coverage after ") + names[edit] +
                                             " at tick " + std::to_string(tick));
            }
        };
        hold(original);
        for (Edit edit : {node, visibility, emission, colour, caster, map}) {
            hold(edit);
            hold(original);
        }
    }
    void draw(const Step& step, int i, unsigned column = 0) {
#ifdef KIT_CHECK_THIN_GEOMETRY
        // Keep the 8x8 and 16x16 spatial references independent of the trial.
        if ((step.event == reference) != scene.thin.empty()) {
            pipeline.reset();
            widths.swap(scene.thin);
        }
#endif
#ifdef KIT_CHECK_RECORD_INPUTS
        kit_record::begin(step.name, unsigned(i));
#endif
        if (step.event == reference) {
            const unsigned w = (width + margin) * step.samples, h = height * step.samples;
            gpu::Quality still{.photometric = true};
            if (step.of == mirror)
                still.screenReflections = true, still.reflectionPlanes = {&wall, 1};
            use((step.of == mirror ? 200 : 100) + step.samples, config(w, h), still);
            gpu::Lighting light;
            gpu::Effects effects;
            state(step.of, step.at, light, effects);
            effects.measurement = gpu::Measurement::exposed;
            effects.channel = 0;
            const float at = shift({.event = step.of}, step.at);
            pipeline->draw({.camera = parts(step.of) ? lens(at, width, height, margin) : camera(at, width, height, margin),
                            .width = w, .height = h, .sampling = render::Sampling::single, .cut = true},
                           light, effects);
            return;
        }
        const Event e = step.event == cold ? step.of : step.event;
        const int frame = step.event == cold ? step.at : i;
        const unsigned scale = step.mode == ceiling ? spatialScale : 1;
        const unsigned columns = step.columns();
        const float offset = columns == 1 ? 0.f : (column ? .25f : -.25f) * width;
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.sceneSamples = step.samples;
        quality.temporalScale = scaleFor(step.mode);
        if (e == mirror)
            quality.screenReflections = true, quality.reflectionPlanes = {&wall, 1};
#ifdef KIT_CHECK_OUTPUT_HISTORY
        quality.temporalHistory = gpu::TemporalHistory::output;
#elif !defined(KIT_CHECK_FSR2) && (!defined(KIT_CHECK_RECORD_INPUTS) || defined(KIT_CHECK_RECORD_FOREGROUND))
        if (quality.temporalScale != gpu::TemporalScale::off)
            quality.temporalHistory = gpu::TemporalHistory::surface;
#endif
        if ((step.event == cold || i == 0) && !column)
            current = 0; // A run starts on a new pipeline.
#if !defined(KIT_CHECK_FSR2) && !defined(KIT_CHECK_RECORD_INPUTS)
        if (e == still && step.mode == nativeScale && step.samples == 1 && i == 0) {
            pipeline.reset();
            Check(root, debug).checkEdits(quality);
        }
#endif
        use(step.samples * 4 + unsigned(step.route) + 1, config(width * scale / columns, height * scale), quality);
        gpu::Lighting light;
        gpu::Effects effects;
        state(e, frame, light, effects);
        configure(step.mode, effects);
        if (e == walk) {
            effects.center = glm::vec3(shift(step, i) * pixel, 0, 0); // As a game's sun map follows its player.
            effects.finish.debug = step.mode == ceiling ? 0 : 4;
            light.direction = glm::normalize(glm::vec3(.3f, .5f, 1));
        }
        if (step.mode == ceiling) {
            effects.measurement = gpu::Measurement::exposed;
            effects.channel = 0;
            // The mapping pass would tone-map the packed float bytes. Use the
            // actual gain read back after this tick of the unjittered control.
            if (e == automatic) {
                effects.exposure = {};
                light.exposure = metered.at(i);
            }
        }
        unsigned w = width, h = height;
        if (e == resize && frame >= eventFrame && frame < eventFrame + 3)
            w = width * 3 / 4, h = height * 3 / 4;
        w = w * scale / columns;
        h *= scale;
        const float at = shift(step, frame);
        render::ViewInput view{.camera = parts(e) ? lens(at, w, h) : moved(e, frame, camera(at + offset, w, h)), .width = w, .height = h,
                               .sampling = step.mode == single || step.mode == ceiling ? render::Sampling::single
                                                                                     : render::Sampling::temporal,
                               .cut = frame == 0 || (e == cut && frame == eventFrame)};
        if (step.route == window) {
            pipeline->resize(w, h);
            pipeline->setHud({});
            pipeline->draw(view, light, effects);
        } else {
            const std::array shapes{gpu::RenderTarget{.width = w, .height = h, .clearHint = {0, 0, 0, 1}},
                                    gpu::RenderTarget{.width = w, .height = h, .clearHint = {0, 0, 0, 1}}};
            if (i == 0 && !column)
                pipeline->setTargets(std::span(shapes.data(), step.route == targets ? 2u : 1u));
            hud.clear();
            hud.target(0, {0, 0, float(w), float(h)});
            pipeline->setHud({});
            pipeline->renderTo(0, view, light, effects);
            if (step.route == targets) {
                auto other = view;
                other.camera = camera(shift(step, 119 - frame) + offset, w, h);
                pipeline->renderTo(1, other, light, effects);
            }
            pipeline->present(hud);
        }
        const auto active = pipeline->temporalState();
        if (quality.temporalScale != gpu::TemporalScale::off) {
            const unsigned percent = step.mode == scale67 ? 67 : step.mode == scale50 ? 50 : 100;
            const bool enhanced = active.technique == gpu::TemporalTechnique::supersampled;
            const auto bytes = std::uint64_t(w) * h * (enhanced ? 80 : 16);
            if ((!enhanced && active.technique != gpu::TemporalTechnique::shared) ||
                (enhanced && quality.temporalHistory == gpu::TemporalHistory::output) ||
                active.receiverHistory || active.historyBytes != bytes || active.scale != quality.temporalScale ||
                active.width != (w * percent + 99) / 100 ||
                active.height != (h * percent + 99) / 100)
                throw std::runtime_error(step.name + " frame " + std::to_string(frame) +
                                         " did not draw the requested temporal scale and dimensions");
#ifdef KIT_CHECK_FSR2
            history = "reference";
#else
            using Coverage = gpu::TemporalCoverage;
            const bool stationary = enhanced && quality.temporalHistory == gpu::TemporalHistory::surface &&
                                    step.event == still && i >= 2;
            const auto expected = !stationary ? Coverage::none
                                  : step.samples == 4 ? Coverage::samples : Coverage::estimated;
            const auto key = stationary ? gpu::TemporalIdentity::packed : gpu::TemporalIdentity::none;
            if (active.coverage != expected || active.identity() != key)
                throw std::runtime_error(step.name + " frame " + std::to_string(frame) +
                                         " reported the wrong temporal coverage");
            coverage = !stationary ? "none" : active.coverage == Coverage::samples ? "samples" : "estimated";
            history = enhanced ? "supersampled" : "shared";
#endif
            internalWidth = active.width;
            internalHeight = active.height;
        } else if (active.coverage != gpu::TemporalCoverage::none) {
            throw std::runtime_error(step.name + " reported temporal coverage with temporal scale off");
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
        std::string description(text);
#ifdef KIT_CHECK_RECORD_FOREGROUND
        description += ",\"layer\":\"background\"";
#endif
        return description + (step.event == automatic ? ",\"gains\":[" + gains + "]}" : "}");
    }
    std::string json(const Step& step) const {
        auto result = describe(step, readings);
#ifdef KIT_CHECK_THIN_GEOMETRY
        if (step.event != reference)
            result.insert(result.size() - 1, ",\"thin\":true");
#ifdef KIT_CHECK_RECORD_INPUTS
#ifdef KIT_CHECK_RECORD_IDENTITIES
        result.insert(result.size() - 1, ",\"observation\":\"identity\"");
#else
        result.insert(result.size() - 1, ",\"observation\":\"colour\"");
#endif
#endif
#endif
        if (step.mode == ceiling)
            result.insert(result.size() - 1, ",\"spatialScale\":" + std::to_string(spatialScale) +
                                                ",\"columns\":" + std::to_string(step.columns()));
        if (scaleFor(step.mode) != gpu::TemporalScale::off) {
            result.pop_back();
            result += ",\"technique\":\"" + history + "\"";
            if (!coverage.empty())
                result += ",\"coverage\":\"" + coverage + "\"";
            result += ",\"internal\":[" + std::to_string(internalWidth) + "," + std::to_string(internalHeight) + "]}";
        }
        return result;
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Indicative GPU cost: kit-check --temporal-cost in a build with -DKIT_CHECK_COST=ON. The camera
// walks sideways past a wall at 1920 x 1080. The second view hangs 2,304 turned cards before it,
// so about a fifth of the pixels are next to an outline that moves against what is behind it.
inline void cost(const std::filesystem::path& shaders) {
    struct Row {
        const char* name;
        gpu::TemporalScale scale;
        gpu::TemporalHistory history;
    };
    constexpr std::array rows{Row{"stock", gpu::TemporalScale::off, gpu::TemporalHistory::automatic},
                              Row{"native shared", gpu::TemporalScale::native, gpu::TemporalHistory::output},
                              Row{"native supersampled", gpu::TemporalScale::native, gpu::TemporalHistory::automatic},
                              Row{"67% supersampled", gpu::TemporalScale::percent67, gpu::TemporalHistory::automatic}};
    for (const bool cards : {false, true}) {
        render::MeshBuilder b;
        const auto dark = b.material({.name = "Wall", .base = {.2f, .2f, .2f, 1}, .roughness = .9f});
        const auto light = b.material({.name = "Card", .base = {.8f, .8f, .8f, 1}, .roughness = .9f});
        (void)b.mesh(b.geometry(render::plane(80, 60)), dark, glm::translate(glm::mat4(1), glm::vec3(0, 0, -20)));
        const auto card = b.geometry(render::plane(.09f, .09f));
        for (int i = 0; cards && i < 64 * 36; ++i)
            (void)b.mesh(card, light, glm::rotate(glm::translate(glm::mat4(1), glm::vec3((i % 64 - 31.5f) * .19f, (i / 64 - 17.5f) * .19f, 0)), .35f, glm::vec3(0, 0, 1)));
        auto scene = b.finish();
        std::array<std::vector<double>, rows.size()> times;
        for (int round = 0; round < 6; ++round)
            for (std::size_t step = 0; step < rows.size(); ++step) {
                const auto which = round % 2 ? rows.size() - 1 - step : step;
                gpu::Quality quality{.photometric = true};
                quality.benchmark = true;
                quality.temporalScale = rows[which].scale;
                quality.temporalHistory = rows[which].history;
                gpu::Pipeline pipeline(scene, {.width = 1920, .height = 1080, .shaderDirectory = shaders, .repeatable = true}, quality);
                gpu::Lighting lighting;
                gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = 0, .samples = 1};
                render::ViewInput view{.camera = {{0, 0, 8}, {0, 0, -1}, .8f, 16.f / 9, .1f, 100},
                                       .width = 1920, .height = 1080, .sampling = render::Sampling::temporal};
                for (int frame = 0; frame < 120; ++frame) {
                    view.time += 1.f / 60;
                    view.camera.eye.x = -.6f + .01f * float(frame);
                    pipeline.draw(view, lighting, fx);
                    pipeline.benchmarkWait();
                    if (frame >= 40)
                        times[which].push_back(pipeline.benchmarkSample().resolveMs);
                }
            }
        std::cout << (cards ? "2,304 cards before a wall" : "a wall") << ", resolve, median and range of middle half, ms\n"
                  << std::fixed << std::setprecision(3);
        for (std::size_t which = 0; which < rows.size(); ++which) {
            auto& t = times[which];
            std::ranges::sort(t);
            std::cout << "  " << rows[which].name << "  " << t[t.size() / 2] << "  " << t[t.size() / 4] << " to " << t[t.size() * 3 / 4] << '\n';
        }
    }
}
#endif
} // namespace temporalcheck
