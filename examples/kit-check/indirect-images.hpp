// SPDX-License-Identifier: MIT
// kit-check --indirect. Preserve the supplied-panel captures in indirect.hpp.
#pragma once
#include "indirect-room.hpp"

namespace roomcheck {
enum class View { front, doorway, removed, pan, block, light, window, sealed, inside, yard, merged, house };
struct Shot {
    std::string file;
    Mode mode;
    View view = View::front;
    int channel = -1;
    unsigned tick = 0;
    unsigned warm = 0;
    bool traced = false; // Probes with OcclusionQuality::traced.
    unsigned samples = 1;
    gpu::LightPoints points = gpu::LightPoints::automatic;
    unsigned scale = 1; // Of width and height.
    bool pages = false; // Shadow pages. Direct3D 12 reads probes at light points only with them.
};

inline render::Scene yardScene() {
    render::MeshBuilder builder;
    const auto stone = builder.material({.name = "Stone", .base = {.62f, .6f, .56f, 1}});
    const auto clay = builder.material({.name = "Clay", .base = {.58f, .12f, .06f, 1}});
    const auto box = [&](auto material, vec3 centre, vec3 size) {
        builder.mesh(builder.geometry(render::box(size.x, size.y, size.z)), material, Room::at(centre));
    };
    box(stone, {0, -.05f, 0}, {12, .1f, 12});
    box(clay, {0, 1.5f, -2}, {7, 3, .15f});
    box(stone, {0, 3, -.75f}, {7, .15f, 2.5f});
    for (float x : {-3.f, 3.f})
        box(stone, {x, 1.5f, .3f}, {.2f, 3, .2f});
    builder.mesh(builder.geometry(render::sphere(.55f, 32, 16)), stone, Room::at({0, .55f, -1.1f}));
    return builder.finish();
}

// Closed on every side by walls of 10 cm, in bright sun and sky. Any light inside came through one. It
// stands where probes 1.5 m apart fall just outside.
inline render::Scene houseScene() {
    render::MeshBuilder builder;
    const auto plaster = builder.material({.name = "Plaster", .base = {.75f, .75f, .75f, 1}});
    const auto box = [&](vec3 centre, vec3 size) {
        builder.mesh(builder.geometry(render::box(size.x, size.y, size.z)), plaster, Room::at(centre + vec3(.6f, 0, .6f)));
    };
    for (float y : {-.05f, 3.05f})
        box({0, y, 0}, {8.8f, .1f, 6.8f});
    for (float x : {-4.35f, 4.35f})
        box({x, 1.5f, 0}, {.1f, 3, 6.8f});
    for (float z : {-3.35f, 3.35f})
        box({0, 1.5f, z}, {8.6f, 3, .1f});
    return builder.finish();
}
inline render::Perspective houseCamera() {
    const vec3 eye(2.9f, 1.4f, 2.4f);
    return {eye, glm::normalize(vec3(-3.6f, 2.1f, -3.3f) - eye), glm::radians(60.f), 16.f / 9, .03f, 60};
}

// A mesh can be a source of light even when the game excludes it from
// shadow casting. Test a fitting mesh, an oversized one and recovery.
inline void checkEmitterCoverage(const gpu::Config& config) {
    struct Panels : render::ScenePolicy {
        unsigned selected = 0;
        void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
            style.castsShadow = false;
            style.visible = id == selected;
        }
    } panels;
    render::MeshBuilder builder;
    const auto panel = builder.material({.name = "Emitter", .emissive = vec3(12)});
    for (unsigned n : {1u, 320u})
        builder.mesh(render::plane(1, 1, n, n), panel, Room::at({0, 2, 0}));
    auto scene = builder.finish();
    gpu::Quality q{.photometric = true};
    q.diffuseGrid = true;
    gpu::Pipeline pipeline(scene, config, q);
    gpu::Effects fx;
    fx.diffuseLight = Mode::shared;
    fx.indirect = 1;
    fx.reflections = 0;
    for (unsigned id : {0u, 1u, 0u}) {
        panels.selected = id;
        pipeline.draw({.camera = camera(), .width = width, .height = height}, lighting(), fx, panels);
        if (pipeline.diffuseLight() != gpu::DiffuseTechnique::surface || pipeline.diffuseLimited() != (id == 1))
            throw std::runtime_error("Incorrect coverage for non-casting emitter " + std::to_string(id));
    }
}

struct Images {
    gpu::Config config;
    std::vector<Shot> shots;
    Room room;
    Room enclosed{true};
    Room merged{false, 0, true};
    render::Scene yard = yardScene(), house = houseScene();
    render::Scene* current = nullptr;
    bool traced = false, pages = false; // The current pipeline reserves occlusion and shadow pages.
    unsigned samples = 1, scale = 1;
    std::unique_ptr<gpu::Pipeline> pipeline;

    Images(const std::filesystem::path& shaders, bool debug)
        : config{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true} {
        config.offscreenClear = lighting().clear;
        std::vector<std::pair<Mode, std::string>> families;
        for (auto mode : modes)
            families.emplace_back(mode, name(mode));
        families.emplace_back(Mode::probes, "traced");
        for (const auto& [mode, family] : families) {
            const std::string prefix = "room-" + family + "-";
            const auto begin = shots.size();
            shots.push_back({prefix + "front", mode});
            if (mode == Mode::low)
                continue;
            // Probes follow a change over some frames, which the settle limits measure. Give them the
            // still shots' warmup before each pose that the reference shows at rest.
            const unsigned rest = mode == Mode::probes ? 60 : 0;
            for (int c = 0; c < 3; ++c) {
                const auto suffix = "-" + std::to_string(c);
                shots.push_back({prefix + "front" + suffix, mode, View::front, c, 0, rest});
                if (mode == Mode::off)
                    continue;
                shots.push_back({prefix + "doorway" + suffix, mode, View::doorway, c, 0, rest});
                shots.push_back({prefix + "removed" + suffix, mode, View::removed, c, 0, rest});
                // Each channel repeats exactly the same motion from the initial pose.
                for (auto view : {View::block, View::light}) {
                    const auto edit = prefix + (view == View::block ? "block-" : "light-");
                    for (unsigned tick = 0; tick <= 90; ++tick)
                        shots.push_back({edit + std::to_string(tick) + suffix, mode, view, c, tick, tick ? 0 : rest});
                }
            }
            if (mode != Mode::off) {
                for (unsigned i = 0; i < 30; ++i)
                    shots.push_back({prefix + "still-" + std::to_string(i), mode, View::front, -1, i, i ? 0u : 60u});
                for (unsigned i = 0; i <= 20; ++i)
                    shots.push_back({prefix + "pan-" + std::to_string(i), mode, View::pan, -1, i});
            }
            for (auto i = begin; i < shots.size(); ++i)
                shots[i].traced = family == "traced";
        }
        shots.push_back({"room-switch-a", Mode::shared});
        shots.push_back({"room-switch-b", Mode::automatic});
        shots.push_back({"room-switch-c", Mode::shared});
        shots.push_back({"room-switch-d", Mode::off});
        shots.push_back({"room-switch-e", Mode::enhanced});
        shots.push_back({"room-switch-f", Mode::shared});
        if (merged.scene.draws.size() + 2 != room.scene.draws.size() ||
            merged.scene.indices.size() != room.scene.indices.size())
            throw std::logic_error("Expected the same divider triangles in one draw instead of three");
        shots.push_back({"room-shared-merged-0", Mode::shared, View::merged, 0});
        shots.push_back({"room-shared-sealed-0", Mode::shared, View::sealed, 0});
        for (auto mode : {Mode::off, Mode::shared, Mode::automatic, Mode::enhanced, Mode::probes}) {
            const std::string prefix = std::string("room-") + name(mode) + "-";
            shots.push_back({prefix + "closed", mode, View::inside});
            shots.push_back({prefix + "sealed", mode, View::sealed});
            shots.push_back({prefix + "window", mode, View::window});
        }
        for (auto [pose, v] : {std::pair{"closed", View::inside}, {"sealed", View::sealed}, {"window", View::window}})
            shots.push_back({std::string("room-traced-") + pose, Mode::probes, v, -1, 0, 60, true});
        for (auto mode : {Mode::off, Mode::shared, Mode::automatic, Mode::enhanced, Mode::probes})
            shots.push_back({std::string("room-") + name(mode) + "-yard", mode, View::yard});
        shots.push_back({"room-traced-yard", Mode::probes, View::yard, -1, 0, 60, true});
        // The same settled probes, read at every pixel and at light points.
        shots.push_back({"room-off-open", Mode::off, View::doorway});
        for (unsigned count : {1u, 4u})
            for (auto [pose, v] : {std::pair{"front", View::front}, {"doorway", View::doorway}, {"yard", View::yard}})
                for (auto [read, points] : {std::pair{"every", gpu::LightPoints::everyPixel}, {"points", gpu::LightPoints::automatic}})
                    shots.push_back({"room-probes-" + std::to_string(count) + "x-" + pose + "-" + read, Mode::probes, v, -1, 0,
                                     60, false, count, points, 1, true});
        // A closed house stays dark, and rays from light points draw what a ray at every pixel draws.
        shots.push_back({"room-off-house", Mode::off, View::house});
        shots.push_back({"room-probes-house", Mode::probes, View::house, -1, 0, 60});
        shots.push_back({"room-traced-house", Mode::probes, View::house, -1, 0, 60, true});
        for (auto [read, points] : {std::pair{"every", gpu::LightPoints::everyPixel}, {"points", gpu::LightPoints::automatic}})
            shots.push_back({std::string("room-traced-large-") + read, Mode::probes, View::front, -1, 0, 150, true, 1, points, 4, true});
    }

    const char* draw(std::size_t index) {
        if (!index)
            checkEmitterCoverage(config);
        const auto& shot = shots.at(index);
        const auto v = shot.view;
        const bool closed = v == View::window || v == View::sealed || v == View::inside;
        auto& next = closed ? enclosed.scene : v == View::yard ? yard : v == View::house ? house : v == View::merged ? merged.scene : room.scene;
        const bool opening = v == View::doorway || v == View::removed || v == View::window ||
                             v == View::sealed || v == View::merged;
        const float shift = v == View::pan ? .015f * (10.f - std::abs(float(shot.tick) - 10.f)) : 0;
        render::ViewInput view{.camera = v == View::house ? houseCamera() : camera(opening, shift),
                               .width = width * shot.scale, .height = height * shot.scale,
                               .time = float(shot.tick) / 60, .jitter = false};
        auto light = lighting();
        if (closed) {
            next.nodes[enclosed.shutter].visible = v != View::window;
            if (v == View::inside)
                view.camera.eye.z = 2.9f;
        } else if (v == View::yard || v == View::house) {
            light.direction = glm::normalize(vec3(.4f, 1, .2f));
            light.radiance = vec3(5);
            if (v == View::house)
                light.ambient = vec3(1);
        } else if (v != View::merged) {
            room.move(v == View::block && shot.tick ? 1.f : 0.f, v == View::light && shot.tick ? 1.f : 0.f,
                      v == View::removed);
        }
        if (current != &next || traced != shot.traced || samples != shot.samples || scale != shot.scale ||
            pages != shot.pages) {
            pipeline.reset();
            gpu::Quality q{.photometric = true};
            q.diffuseGrid = true;
            q.ambientOcclusion = shot.traced;
            q.sceneSamples = shot.samples;
            q.shadowPages = shot.pages ? 4 : 0;
            auto sized = config;
            sized.width *= shot.scale;
            sized.height *= shot.scale;
            pipeline = std::make_unique<gpu::Pipeline>(next, sized, q);
            current = &next;
            traced = shot.traced;
            samples = shot.samples;
            scale = shot.scale;
            pages = shot.pages;
        }
        gpu::Effects fx;
        fx.diffuseLight = shot.mode;
        fx.lightPoints = shot.points;
        fx.indirect = shot.mode == Mode::off ? 0.f : 1.f;
        fx.reflections = 0;
        fx.ambientOcclusion = {.enabled = shot.traced, .quality = gpu::OcclusionQuality::traced};
        if (shot.channel >= 0) {
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = unsigned(shot.channel);
        }
        if (shot.file == "room-switch-c") {
            auto invalid = fx;
            invalid.diffuseSamples = 0;
            const auto previous = pipeline->diffuseLight();
            try {
                pipeline->draw(view, light, invalid);
                throw std::runtime_error("Accepted zero samples");
            } catch (const std::invalid_argument& error) {
                if (!std::string_view(error.what()).contains("Effects::diffuseSamples") ||
                    pipeline->diffuseLight() != previous)
                    throw;
            }
        }
        for (unsigned i = 0; i <= shot.warm; ++i)
            pipeline->draw(view, light, fx);
        if (pipeline->occlusionTraced() != shot.traced)
            throw std::runtime_error("Unexpected occlusion in " + shot.file);
        const bool points = shot.mode == Mode::probes && shot.points == gpu::LightPoints::automatic;
#ifdef __EMSCRIPTEN__
        const bool possible = true;
#else
        const bool possible = shot.pages;
#endif
        if (pipeline->lightPoints().probes != (points && possible))
            throw std::runtime_error("Unexpected light points in " + shot.file);
        // Rays start at light points in a large view and at every pixel in a small one.
        if (pipeline->lightPoints().occlusion != (shot.traced && points && pipeline->lightPoints().probes && shot.scale > 1))
            throw std::runtime_error("Unexpected points for rays in " + shot.file);
        const auto technique = pipeline->diffuseLight();
        const auto expected = shot.mode == Mode::off ? gpu::DiffuseTechnique::off
                              : shot.mode == Mode::probes ? gpu::DiffuseTechnique::probes : gpu::DiffuseTechnique::surface;
        if (technique != expected && !(shot.mode == Mode::enhanced && technique == gpu::DiffuseTechnique::rayTraced))
            throw std::runtime_error("Unexpected technique in " + shot.file);
        return active(*pipeline);
    }
};
} // namespace roomcheck
