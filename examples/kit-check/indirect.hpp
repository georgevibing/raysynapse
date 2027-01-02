// SPDX-License-Identifier: MIT
// Frozen S4 fixtures. indirect-reference.mjs independently integrates diffuse paths.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <chrono>
#include <iostream>

namespace indirectcheck {
using namespace raysynapse;
using glm::vec3;
using Patch = gpu::IndirectSurface;
constexpr unsigned width = 257, height = 145;
enum Fixture { sun, spot, panel, rooms, point };
enum Variant { off, on, absent, legacy, four, ao, fill, fillAo, target, paired };
struct Shot {
    std::string name;
    Fixture fixture;
    Variant variant;
    int channel = -1;
    int frame = -1;
    int pan = -1;
    int pair = -1; // 0..3 select diffuse and specular. 4 removes the proxy, 5 cuts every frame.
};

// Fail the test if an unrelated validation error hides a missing guard.
template <class Draw>
void expectRefusal(Draw draw, std::string_view setting, std::string_view reason) {
    try {
        draw();
    } catch (const std::invalid_argument& error) {
        const std::string_view message = error.what();
        if (message.contains(setting) && message.contains(reason))
            return;
        throw;
    }
    throw std::runtime_error("Missing refusal for " + std::string(setting));
}

struct Check {
    gpu::Config config;
    std::vector<Shot> shots;
    render::Scene scene;
    std::vector<Patch> surfaces;
    std::unique_ptr<gpu::Pipeline> pipeline;
    int key = -1;
    Check(std::filesystem::path shaders, bool debug, std::string canvas = {})
        : config{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true} {
        if (!canvas.empty())
            config.canvas = canvas;
        config.offscreenClear = {0, 0, 0, 1};
        const auto measure = [&](std::string prefix, Fixture f, Variant v) {
            for (int c = 0; c < 3; ++c)
                shots.push_back({prefix + std::to_string(c), f, v, c});
        };
        for (auto [f, name] : {std::pair{sun, "sun"}, {spot, "spot"}, {panel, "panel"}, {rooms, "rooms"},
                               {point, "point"}}) {
            measure(std::string(name) + "-off", f, off);
            measure(name, f, on);
            shots.push_back({std::string(name) + "-view", f, on});
            if (f == rooms) {
                measure("opening", rooms, absent);
                measure("legacy-off", rooms, legacy);
                measure("legacy", rooms, legacy);
            }
        }
        measure("four", panel, four);
        for (int k = 0; k <= 125; ++k)
            shots.push_back({"move" + std::to_string(k), spot, on, -1, k});
        shots.push_back({"fresh", spot, on, -1, 126});
        for (int k = 0; k <= 36; ++k)
            shots.push_back({"turn" + std::to_string(k), sun, on, -1, -1, k});
        shots.push_back({"turnOff", sun, off, -1, -1, 36});
        shots.push_back({"bare", sun, on, 0, -1, 0});
        shots.push_back({"ao", sun, ao, 0, -1, 0});
        shots.push_back({"ambient", sun, fill, 0, -1, 0});
        shots.push_back({"ambientAo", sun, fillAo, 0, -1, 0});
        shots.push_back({"alone", panel, target});
        shots.push_back({"interleaved", panel, paired});
        shots.push_back({"other", panel, paired});
        for (auto v : {on, four})
            for (int mask = 0; mask < 6; ++mask)
                shots.push_back({std::string(v == four ? "gloss4-" : "gloss1-") + std::to_string(mask),
                                 sun, v, -1, -1, 0, mask});
    }
    void make(Fixture f, bool glossy = false) {
        render::MeshBuilder b;
        const auto white = b.material({.name = "Diffuse", .roughness = glossy ? .08f : 1.f});
        const auto black = b.material({.name = "Absorber", .base = {0, 0, 0, 1}, .doubleSided = true});
        const auto at = [](vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto sheet = [&](Patch s, auto material) {
            glm::mat4 transform(1);
            transform[0] = glm::vec4(glm::normalize(s.u), 0);
            transform[1] = glm::vec4(glm::normalize(s.v), 0);
            transform[2] = glm::vec4(glm::normalize(glm::cross(s.u, s.v)), 0);
            transform[3] = glm::vec4(s.center, 1);
            b.mesh(b.geometry(render::plane(2 * glm::length(s.u), 2 * glm::length(s.v))), material, transform);
        };
        Patch source{{0, 1, f == rooms ? -2.05f : 0}, {1.5f, 0, 0}, {0, 1, 0}, {.8f, .08f, .035f}};
        if (f == panel)
            source = {{0, 1.8f, 0}, {1, 0, 0}, {0, 0, .7f}, {}, {2, 1, .4f}};
        if (f == spot || f == point)
            source.albedo = {.06f, .55f, .82f};
        surfaces = {source};
        sheet(source, b.material({.name = "Source", .base = glm::vec4(source.albedo, 1), .emissive = source.emission}));
        if (f == spot || f == point)
            sheet({{0, 1, 2}, {-3, 0, 0}, {0, 2, 0}}, white);
        else
            sheet({{0, 0, 0}, {3, 0, 0}, {0, 0, -3}}, white);
        if (f == rooms) {
            // The camera is inside, looking down. The left cell has a skylight.
            // Two opaque faces represent the actual 10 cm separator.
            b.mesh(b.geometry(render::box(3, 2, .1f)), black, at({0, 1, 0}));
            for (float z : {-.05f, .05f})
                surfaces.push_back({{0, 1, z}, {1.5f, 0, 0}, {0, 1, 0}});
            for (const Patch& s : std::array<Patch, 4>{{
                     {{0, 2, 1.05f}, {1.5f, 0, 0}, {0, 0, 1}},
                     {{0, 1, 2.05f}, {-1.5f, 0, 0}, {0, 1, 0}},
                     {{-1.5f, 1, 0}, {0, 0, -2.05f}, {0, 1, 0}},
                     {{1.5f, 1, 0}, {0, 0, 2.05f}, {0, 1, 0}}}}) {
                sheet(s, black);
                surfaces.push_back(s);
            }
        }
        scene = b.finish();
    }

    void draw(std::size_t index) {
        const auto& shot = shots.at(index);
        const auto f = shot.fixture;
        const auto v = shot.variant;
        const bool occlusion = v == ao || v == fillAo;
        const bool feed = v == target || v == paired;
        const bool glossy = shot.pair >= 0;
        const int setup = 32 * f + 16 * glossy + (v == legacy) + 2 * (v == four) + 4 * occlusion + 8 * feed;
        if (setup != key || shot.frame == 0 || shot.frame == 126 || feed) {
            pipeline.reset();
            make(f, glossy);
            gpu::Quality q{.shadowResolution = 512, .sceneSamples = v == four ? 4u : 1u, .photometric = true};
            q.ambientOcclusion = occlusion;
            q.screenReflections = glossy;
            q.indirectSurfaces = v != legacy;
            pipeline = std::make_unique<gpu::Pipeline>(scene, config, q);
            key = setup;
            if (index == 0) {
                auto invalid = surfaces;
                invalid[0].u = {};
                try {
                    pipeline->setIndirectSurfaces(invalid);
                    throw std::runtime_error("accepted a collapsed IndirectSurface");
                } catch (const std::invalid_argument& e) {
                    if (std::string_view(e.what()).find("IndirectSurface[0]") == std::string_view::npos)
                        throw;
                }
            }
        }
        if (v != legacy) {
            auto walls = surfaces;
            if (shot.pair == 4)
                walls.clear();
            if (v == absent)
                walls.erase(walls.begin() + 1, walls.begin() + 3);
            pipeline->setIndirectSurfaces(walls);
        }
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.ambient = light.radiance = vec3(0);
        if (f == sun || f == rooms) {
            light.direction = glm::normalize(f == sun ? vec3(0, 0, 1) : vec3(0, 2, 1));
            light.radiance = vec3(f == sun ? 5.f : 10.f);
        }
        if (f == spot) {
            const render::lights::Light lamp{.position = {shot.frame >= 120 ? 5.f : 0.f, 1, 1.5f},
                                             .intensity = vec3(20), .direction = {0, 0, -1},
                                             .outer = .95f, .inner = .45f};
            pipeline->setLights(std::span(&lamp, 1));
        }
        if (f == point) {
            light.pointPosition = {0, 1, 1.5f};
            light.pointIntensity = vec3(6);
        }
        gpu::Effects fx{.extent = 4, .indirect = v == off || shot.name.starts_with("legacy-off") ? 0.f : 1.f,
                        .bounceRadius = 8, .samples = 64};
        if (glossy) {
            const int mask = shot.pair < 4 ? shot.pair : 3;
            fx.indirect = (mask & 1) ? 1.f : 0.f;
            fx.reflections = (mask & 2) ? 1.f : 0.f;
        }
        if (v == fill || v == fillAo) {
            light.ambient = vec3(.5f);
            fx.indirect = 0;
        }
        if (occlusion)
            fx.ambientOcclusion.enabled = true;
        if (shot.channel >= 0) {
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = unsigned(shot.channel);
        }
        render::Perspective camera{{0, 1.45f, f == sun ? .6f : 0.f}, {0, -1, 0}, .9f, float(width) / height,
                                   .01f, 12, {0, 0, -1}, 2.4f};
        if (f == spot || f == point)
            camera = {{0, 1, .25f}, {0, 0, 1}, .9f, float(width) / height, .01f, 12, {0, 1, 0}, 2.4f};
        if (shot.pan >= 0) {
            const float a = float(shot.pan) * glm::pi<float>() / 36;
            const auto dir = glm::normalize(vec3(std::sin(a), -.7f, -std::cos(a)));
            camera = {vec3(0, 0, .6f) - dir * 2.f, dir, .85f, float(width) / height, .01f, 12};
        }
        const bool moving = shot.frame >= 0;
        fx.continuousLighting = moving;
        render::ViewInput view{.camera = camera, .width = width, .height = height,
                               .sampling = moving || feed ? render::Sampling::temporal : render::Sampling::single,
                               .jitter = moving || feed, .cut = !moving || shot.frame == 0};
        if (index == 0) {
            auto mist = light;
            mist.fogDensity = .01f;
            expectRefusal([&] { pipeline->draw(view, mist, fx); }, "Quality::indirectSurfaces", "Lighting::fogDensity");
            // One reflector and 15 black dividers exactly fill the grid-4 budget.
            auto walls = surfaces;
            auto divider = surfaces.front();
            divider.albedo = {};
            walls.resize(16, divider);
            pipeline->setIndirectSurfaces(walls);
            auto active = fx;
            active.indirect = 1;
            pipeline->draw(view, light, active);
            walls.push_back(divider);
            pipeline->setIndirectSurfaces(walls);
            expectRefusal([&] { pipeline->draw(view, light, active); }, "Effects::indirectGrid", "256");
            active.indirectGrid = 3;
            pipeline->draw(view, light, active); // Retry the same list.
            pipeline->draw(view, light, fx); // Strength zero skips the work.
            pipeline->setIndirectSurfaces(surfaces);
        }
        if (feed) {
            const std::array<gpu::RenderTarget, 2> outputs{{{width, height}, {width, height}}};
            pipeline->setTargets(outputs);
            for (int k = 0; k < 8; ++k) {
                view.cut = k == 0;
                if (v == paired) {
                    auto other = fx;
                    other.indirect = 0;
                    pipeline->renderTo(1, view, light, other);
                }
                pipeline->renderTo(0, view, light, fx);
                gpu::Hud hud;
                hud.target(shot.name == "other" ? 1 : 0, {0, 0, float(width), float(height)});
                pipeline->present(hud);
            }
        } else {
            for (int k = 0; k < (occlusion || glossy ? 8 : 1); ++k) {
                pipeline->draw(view, light, fx);
                view.cut = shot.pair == 5;
            }
        }
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
inline void cost(const std::filesystem::path& shaders) {
    Check c(shaders, false);
    c.make(sun);
    // Down-facing 30 cm panels at 1 m, all in range of the white receiver.
    std::array<Patch, 32> ceiling;
    for (unsigned i = 0; i < ceiling.size(); ++i)
        ceiling[i] = {{.4f * (float(i % 8) - 3.5f), 1, .4f * (float(i / 8) - 1.5f)},
                      {.15f, 0, 0}, {0, 0, .15f}, {}, {2, 1, .4f}};
    struct Row { unsigned grid, panels; };
    for (auto [grid, panels] : {Row{0, 0}, {4, 0}, {2, 0}, {8, 0}, {4, 0}, {0, 0},
                                {2, 8}, {4, 4}, {8, 2}, {2, 32}, {4, 32}, {8, 32}}) {
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.indirectSurfaces = grid != 0;
        q.benchmark = true;
        const auto start = std::chrono::steady_clock::now();
        gpu::Pipeline p(c.scene, {.width = 1672, .height = 941, .shaderDirectory = shaders, .repeatable = true}, q);
        if (panels)
            p.setIndirectSurfaces(std::span(ceiling).first(panels));
        else if (grid)
            p.setIndirectSurfaces(c.surfaces);
        gpu::Effects fx{.indirect = grid ? 1.f : 0.f, .bounceRadius = 8};
        fx.indirectGrid = grid ? grid : 4;
        gpu::Lighting light;
        light.direction = {0, 0, 1};
        render::ViewInput view{.camera = {{0, 1.45f, 1.2f}, {0, -1, 0}, .9f, 1672.f / 941,
                                          .01f, 12, {0, 0, -1}, 2.4f},
                               .width = 1672, .height = 941};
        if (panels == ceiling.size()) {
            expectRefusal([&] { p.draw(view, light, fx); }, "Effects::indirectGrid", "256");
            std::cout << p.adapter() << " 1672x941 grid " << grid << " panels " << panels
                      << " refused before submission (Effects::indirectGrid, limit 256)\n";
            continue;
        }
        std::vector<double> camera, total;
        double first = 0;
        for (unsigned i = 0; i < 180; ++i) {
            p.draw(view, light, fx);
            p.benchmarkWait();
            if (!i)
                first = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (i >= 60) {
                camera.push_back(p.benchmarkSample().sceneMs);
                total.push_back(p.benchmarkSample().gpuMs);
            }
        }
        std::ranges::sort(camera);
        std::ranges::sort(total);
        std::cout << p.adapter() << " 1672x941 grid " << grid << " panels " << panels
                  << " startup " << first << " camera median "
                  << camera[60] << " GPU median " << total[60] << " p95 " << total[113] << " ms\n";
    }
}
#endif
} // namespace indirectcheck
