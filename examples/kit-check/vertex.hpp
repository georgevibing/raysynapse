// SPDX-License-Identifier: MIT
// GPU check for host shaders that move vertices (materialVertex in wave.slang). Draws fixed
// frames and writes the analytic shapes beside them. check.mjs --vertex compares the two.
#pragma once
#include <engine/device/debug.hpp>
#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/render/skinning.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace vertex {
using namespace engine;
constexpr unsigned width = 960, height = 540;
constexpr float pi = std::numbers::pi_v<float>;
// wave.slang: y += amplitude * sin(wavenumber * x - speed * time + phase). The host also moves
// the phase parameter by -speed per second, so time and parameters each carry half the motion.
constexpr float amplitude = .25f, wavenumber = pi, speed = 3, phase = .4f, start = .3f;
constexpr unsigned steps = 60; // Temporal frames at 60 Hz.
constexpr float lift = .8f, drop = 10.f, push = .5f; // Metres moved by the bounds and skinning checks.

// Modes and frames in draw order. Names become file names.
constexpr std::array modes{"sun", "pages", "msaa", "skin"};
constexpr std::array frames{"front", "rest", "top", "top-rest", "drawn", "culled", "shadow", "unshadowed",
                            "noplate", "temporal", "velocity", "single", "feed", "layers", "lines"};
enum Frame { front, rest, top, topRest, drawn, culled, shadow, unshadowed, noplate, temporal, velocity, single,
             feed, layers, lines };
// The reach the lines frame declares, less than the wave's amplitude: a host error made visible.
constexpr float underDeclared = .1f;
constexpr std::array skinFrames{"skin-hook", "skin-shift", "skin-before"};

inline glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
// Orthographic views with 180 pixels per metre.
inline render::Perspective frontCamera() {
    render::Perspective c{{0, 1, 10}, {0, 0, -1}, .8f, float(width) / height, .1f, 40};
    c.orthoHeight = 3;
    return c;
}
inline render::Perspective topCamera() {
    render::Perspective c{{0, 10, -1}, {0, -1, 0}, .8f, float(width) / height, .1f, 40};
    c.up = {0, 0, -1};
    c.orthoHeight = 3;
    return c;
}
inline render::Perspective sideCamera() {
    const glm::vec3 eye(0, 2.6f, 5.4f);
    return {eye, glm::normalize(glm::vec3(0, .6f, 0) - eye), .8f, float(width) / height, .1f, 40};
}

struct Check {
    int mode;
    render::Scene scene;
    unsigned ground = 0, wave = 0, plateA = 0, plateB = 0, bar = 0;
    std::optional<render::Skinning> skinning; // Borrowed by the pipeline, declared before it.
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::vector<render::Vertex> bindPose;
    std::vector<render::SkinWeights> weights;
    std::ostringstream log; // Analytic shapes for check.mjs, one JSON object per line.

    Check(const gpu::Config& base, int mode) : mode(mode) {
        render::MeshBuilder b;
        const auto grey = b.material({.name = "Ground", .base = {.5f, .5f, .52f, 1}, .roughness = .9f});
        auto red = render::Material{.name = "Wave", .base = {.8f, .1f, .08f, 1}, .roughness = .6f};
        red.doubleSided = true;
        const auto waveMaterial = b.material(red);
        const auto blue = b.material({.name = "Lift", .base = {.1f, .3f, .9f, 1}, .roughness = .5f});
        const auto green = b.material({.name = "Drop", .base = {.2f, .7f, .2f, 1}, .roughness = .5f});
        ground = unsigned(b.mesh(b.geometry(render::plane(8, 8)), grey,
                                 glm::rotate(glm::mat4(1), -pi / 2, {1, 0, 0}))
                              .index());
        if (mode == 3) {
            scene = b.finish();
            // A bar standing on its end in bind space. Its one joint lays it on its side.
            const auto shape = render::box(.3f, 1.2f, .3f);
            scene.deform.firstDraw = std::uint32_t(scene.draws.size());
            scene.deform.firstVertex = std::uint32_t(scene.vertices.size());
            const auto first = std::uint32_t(scene.indices.size()), offset = std::uint32_t(scene.vertices.size());
            for (auto index : shape.indices)
                scene.indices.push_back(offset + index);
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (const auto& v : shape.vertices) {
                lo = glm::min(lo, v.position);
                hi = glm::max(hi, v.position);
            }
            bindPose = shape.vertices;
            scene.vertices.insert(scene.vertices.end(), bindPose.begin(), bindPose.end());
            scene.nodes.push_back({.name = "Bar"});
            scene.materials.push_back(red);
            scene.materials.back().displacement = push;
            this->bar = std::uint32_t(scene.draws.size());
            scene.draws.push_back({std::uint32_t(scene.nodes.size() - 1), std::uint32_t(scene.materials.size() - 1),
                                   first, std::uint32_t(shape.indices.size()), lo, hi});
            scene.updateWorld();
            weights.assign(bindPose.size(), {});
            for (auto& w : weights)
                w.weights[0] = 1;
            const render::SkinActor actor{.rest = bindPose, .weights = weights, .joints = 1,
                                          .firstVertex = scene.deform.firstVertex};
            skinning.emplace(scene, std::span(&actor, 1));
        } else {
            wave = unsigned(b.mesh(b.geometry(render::plane(4, 1, 160, 4)), waveMaterial, at({0, 1, 0})).index());
            plateA = unsigned(b.mesh(b.geometry(render::box(.6f, .6f, .1f)), blue, at({1.5f, 3.3f, 0})).index());
            plateB = unsigned(b.mesh(b.geometry(render::box(1, .1f, 1)), green, at({0, 14, 0})).index());
            scene = b.finish();
        }
        gpu::Quality quality{.photometric = true, .shadowPages = mode == 1 ? 24u : 0u};
        quality.sceneSamples = mode == 2 ? 4 : 1;
        quality.layerInspection = mode != 3;
        quality.shaders = {"wave"};
        quality.skinning = skinning ? &*skinning : nullptr;
        pipeline = std::make_unique<gpu::Pipeline>(scene, base, quality);
        if (mode == 1) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
    }

    render::Material& material(unsigned draw) { return scene.materials[scene.draws[draw].material]; }
    void show(std::initializer_list<unsigned> draws) {
        for (auto& node : scene.nodes)
            node.visible = false;
        for (auto id : draws)
            scene.nodes[scene.draws[id].node].visible = true;
    }
    // A wave at step i, as the temporal frames advance it.
    void moveWave(bool selected, unsigned step) {
        auto& m = material(wave);
        m.shader = selected ? 0 : -1;
        m.parameters = {amplitude, wavenumber, speed, phase - speed * float(step) / 60};
        m.displacement = amplitude;
    }
    // Shift a whole mesh by y metres through the vertex function, declaring the given reach.
    void shift(unsigned draw, float y, float declared) {
        auto& m = material(draw);
        m.shader = 0;
        m.parameters = {y, 0, 0, pi / 2};
        m.displacement = declared;
    }
    gpu::Effects effects() const {
        gpu::Effects e{.extent = 6, .indirect = 0, .feedback = .9f, .reflections = 0, .samples = 1};
        return e;
    }
    void record(const char* frame, const render::Perspective& camera, float time, glm::vec3 toSun) {
        // Full float precision for the analytic curves in check.mjs.
        log.precision(9);
        const auto vec = [&](glm::vec3 v) { log << '[' << v.x << ',' << v.y << ',' << v.z << ']'; };
        const auto px = [&](glm::vec3 p) {
            const auto projected = camera.project(p);
            const auto uv = projected ? projected->uv * glm::vec2(width, height) : glm::vec2(-1);
            log << '[' << uv.x << ',' << uv.y << ']';
        };
        log << "{\"mode\":\"" << modes[std::size_t(mode)] << "\",\"frame\":\"" << frame << "\",\"time\":" << time
            << ",\"amplitude\":" << amplitude << ",\"wavenumber\":" << wavenumber << ",\"speed\":" << speed
            << ",\"phase\":" << phase << ",\"extent\":" << effects().extent << ",\"resolution\":1024"
            << ",\"pages\":" << (mode == 1 ? "true" : "false") << ",\"ortho\":" << camera.orthoHeight << ",\"eye\":";
        vec(camera.eye);
        log << ",\"toSun\":";
        vec(toSun);
        // Where the lifted plate and the shadow of the dropped plate must appear in the side view.
        log << ",\"lifted\":";
        px({1.5f, 3.3f - lift, 0});
        const glm::vec3 dropped(0, 14 - drop, 0);
        log << ",\"shadowAt\":";
        px(dropped - toSun * (dropped.y / toSun.y));
        log << "}\n";
    }

    void draw(unsigned frame) {
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(2);
        light.ambient = glm::vec3(.35f);
        auto fx = effects();
        render::ViewInput view{.camera = frontCamera(), .width = width, .height = height, .time = start,
                               .sampling = render::Sampling::single, .jitter = false};
        moveWave(true, 0);
        if (mode == 3) {
            skinFrame(frame, light, fx, view);
            return;
        }
        switch (Frame(frame)) {
        case front:
        case rest:
        case feed:
        case layers:
        case lines:
            show({ground, wave});
            moveWave(frame != rest, 0);
            if (frame == layers)
                fx.finish.debug = gpu::Finish::layers;
            break;
        case top:
        case topRest:
            show({ground, wave});
            moveWave(frame == top, 0);
            view.camera = topCamera();
            light.direction = {0, 1, 1};
            break;
        case drawn:
        case culled:
            show({ground, plateA});
            shift(plateA, -lift, frame == drawn ? lift : 0);
            view.camera = sideCamera();
            break;
        case shadow:
        case unshadowed:
        case noplate:
            show(frame == noplate ? std::initializer_list<unsigned>{ground} : std::initializer_list<unsigned>{ground, plateB});
            shift(plateB, -drop, frame == shadow ? drop : 0);
            view.camera = sideCamera();
            break;
        case temporal: { // 60 frames at a constant phase speed, then one more in the velocity view.
            show({ground, wave});
            view.camera = sideCamera();
            view.sampling = render::Sampling::temporal;
            for (unsigned i = 0; i < steps; ++i) {
                moveWave(true, i);
                view.time = start + float(i) / 60;
                pipeline->draw(view, light, fx);
            }
            const auto& camera = view.camera;
            record("temporal", camera, view.time, light.direction);
            return;
        }
        case velocity:
            show({ground, wave});
            view.camera = sideCamera();
            view.sampling = render::Sampling::temporal;
            moveWave(true, steps);
            view.time = start + float(steps) / 60;
            fx.finish.debug = 2;
            break;
        case single:
            show({ground, wave});
            view.camera = sideCamera();
            moveWave(true, steps - 1);
            view.time = start + float(steps - 1) / 60;
            break;
        }
        record(frames[frame], view.camera, view.time, light.direction);
        if (frame == lines) {
            // The bounds culling and shadows use, drawn over the image. The crests leave them.
            material(wave).displacement = underDeclared;
            const auto& d = scene.draws[wave];
            render::DebugLines box;
            box.box(d.minimum - underDeclared, d.maximum + underDeclared, scene.nodes[d.node].world, {1, 1, 0, 1}, 2);
            gpu::Hud hud;
            (void)gpu::drawDebug(hud, box, view.camera, {0, 0, width, height});
            pipeline->setHud(hud);
            pipeline->draw(view, light, fx);
            pipeline->setHud({});
            return;
        }
        if (frame == feed) {
            const gpu::RenderTarget target{width, height};
            pipeline->setTargets(std::span(&target, 1));
            pipeline->renderTo(0, view, light, fx);
            gpu::Hud hud; // Show the target over the whole window.
            hud.target(0, {0, 0, width, height});
            pipeline->present(hud);
            pipeline->setTargets({});
            return;
        }
        pipeline->draw(view, light, fx);
    }

    // The bar is posed on its side by its palette. The vertex function then lifts it.
    void skinFrame(unsigned frame, gpu::Lighting& light, gpu::Effects& fx, render::ViewInput& view) {
        const glm::mat4 pose = at({0, .8f, 0}) * glm::rotate(glm::mat4(1), pi / 2, {0, 0, 1});
        if (!skinning->setPalette(0, std::span(&pose, 1)))
            throw std::runtime_error("Skinning rejected the palette");
        const auto box = skinning->bounds(0);
        auto& d = scene.draws[bar];
        d.minimum = box.minimum;
        d.maximum = box.maximum;
        auto& node = scene.nodes[d.node];
        auto& m = material(bar);
        m.shader = frame == 0 ? 0 : -1;
        m.parameters = {push, 0, 0, pi / 2};
        // Lifted after the pose, or the shift the bind-space lift would give after the pose.
        node.local = frame == 1 ? at({0, push, 0}) : frame == 2 ? at({-push, 0, 0}) : glm::mat4(1);
        scene.updateWorld();
        fx.packedMotion = true;
        view.cut = true;
        record(skinFrames[frame], view.camera, view.time, light.direction);
        pipeline->draw(view, light, fx);
    }
};
} // namespace vertex
