// SPDX-License-Identifier: MIT
// Synthetic counterpart of ../light-room/room.json. The reference is rendered in
// Cycles from Blender geometry. This side builds primitives without the importer.
#pragma once

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>

namespace roomcheck {
using namespace raysynapse;
using glm::vec3;
inline constexpr unsigned width = 320, height = 180;
inline constexpr unsigned scaleTriangles = 106528;

struct Room {
    render::Scene scene;
    std::array<unsigned, 3> divider{};
    unsigned block = 0, emitter = 0, shutter = 0;

    static glm::mat4 at(vec3 p) { return glm::translate(glm::mat4(1), p); }
    static glm::mat4 shortBlock(float phase) {
        return glm::rotate(at(vec3(1.24f, .64f, .64f) + phase * vec3(.52f, 0, -1.65f)),
                           glm::radians(25.f), vec3(0, 1, 0));
    }
    static glm::mat4 lamp(float phase) {
        return glm::rotate(at({1.4f * phase, 3.98f, 0}), glm::radians(90.f), vec3(1, 0, 0));
    }
    explicit Room(bool enclosure = false, unsigned draws = 0, bool merge = false) {
        render::MeshBuilder b;
        const auto white = b.material({.name = "White", .base = {.72f, .72f, .72f, 1}, .roughness = 1});
        const auto red = b.material({.name = "Red", .base = {.65f, .035f, .025f, 1}, .roughness = 1});
        const auto green = b.material({.name = "Green", .base = {.04f, .52f, .06f, 1}, .roughness = 1});
        const auto panel = b.material({.name = "Panel", .base = {0, 0, 0, 1}, .emissive = vec3(12)});
        if (draws) {
            // Separate indexed meshes. Split two tiles in half for the 65-draw
            // control, preserving triangle count, coverage and lighting.
            for (unsigned i = 0; i < 60; ++i) {
                const unsigned parts = draws == 65 && i < 2 ? 2 : 1;
                const float w = .6f / float(parts);
                for (unsigned j = 0; j < parts; ++j) {
                    const vec3 p(-3 + .6f * float(i % 10) + w * (float(j) + .5f), 0, 2.5f - float(i / 10));
                    b.mesh(b.geometry(render::plane(w, 1, 28 / parts, 30)), white,
                           glm::rotate(at(p), glm::radians(-90.f), vec3(1, 0, 0)));
                }
            }
            for (const float x : {-1.5f, 1.5f})
                b.mesh(b.geometry(render::plane(3, 4, 31, 46)), white, at({x, 2, -3}));
            b.mesh(b.geometry(render::plane(1.6f, 1.4f, 12, 1)), panel, lamp(0));
            scene = b.finish();
            if (scene.draws.size() != draws || scene.indices.size() != 3 * scaleTriangles)
                throw std::logic_error("Unexpected scale scene geometry");
            return;
        }
        const auto box = [&](auto material, vec3 centre, vec3 size) {
            return unsigned(b.mesh(b.geometry(render::box(size.x, size.y, size.z)), material, at(centre)).index());
        };
        box(white, {0, -.05f, 0}, {6, .1f, 6});
        box(white, {0, 4.05f, 0}, {6, .1f, 6});
        box(red, {-3.05f, 2, 0}, {.1f, 4, 6});
        box(green, {3.05f, 2, 0}, {.1f, 4, 6});
        if (merge) {
            // One indexed mesh with a hole. A solid draw bound seals the doorway.
            render::Geometry wall;
            const auto part = [&](vec3 centre, vec3 size) {
                auto piece = render::box(size.x, size.y, size.z);
                for (auto index : piece.indices)
                    wall.indices.push_back(unsigned(wall.vertices.size()) + index);
                for (auto vertex : piece.vertices) {
                    vertex.position += centre;
                    wall.vertices.push_back(vertex);
                }
            };
            part({-1.8f, 2, 0}, {2.4f, 4, .06f});
            part({1.8f, 2, 0}, {2.4f, 4, .06f});
            part({0, 3.175f, 0}, {1.2f, 1.65f, .06f});
            divider.fill(unsigned(b.mesh(b.geometry(wall), white, at({0, 0, -3.03f})).index()));
        } else {
            divider = {box(white, {-1.8f, 2, -3.03f}, {2.4f, 4, .06f}),
                       box(white, {1.8f, 2, -3.03f}, {2.4f, 4, .06f}),
                       box(white, {0, 3.175f, -3.03f}, {1.2f, 1.65f, .06f})};
        }
        box(white, {0, -.05f, -3.03f}, {6, .1f, .06f});
        box(white, {0, -.05f, -4.53f}, {6, .1f, 2.94f});
        box(white, {0, 4.05f, -4.53f}, {6, .1f, 2.94f});
        box(white, {0, 2, -6.05f}, {6, 4, .1f});
        for (const float x : {-3.05f, 3.05f})
            box(white, {x, 2, -4.53f}, {.1f, 4, 2.94f});
        b.mesh(b.geometry(render::box(1.48f, 2.56f, 1.48f)), white,
               glm::rotate(at({-1.26f, 1.28f, -.75f}), glm::radians(-25.f), vec3(0, 1, 0)));
        block = unsigned(b.mesh(b.geometry(render::box(1.44f, 1.28f, 1.44f)), white, shortBlock(0)).index());
        b.mesh(b.geometry(render::sphere(.53f, 48, 24)), white, at({-.59f, .53f, 1.53f}));
        emitter = unsigned(b.mesh(b.geometry(render::plane(1.6f, 1.4f)), panel, lamp(0)).index());
        if (enclosure) {
            box(white, {0, 2, 3.05f}, {6, 4, .1f});
            box(white, {0, .45f, -3.03f}, {1.2f, .9f, .06f});
            shutter = box(white, {0, 1.625f, -3.03f}, {1.2f, 1.45f, .06f});
        }
        scene = b.finish();
    }

    void move(float blockPhase, float lightPhase, bool removeWall = false) {
        scene.nodes[block].local = shortBlock(blockPhase);
        scene.nodes[emitter].local = lamp(lightPhase);
        for (const auto i : divider)
            scene.nodes[i].visible = !removeWall;
        scene.updateWorld();
    }
};

inline render::Perspective camera(bool doorway = false, float shift = 0) {
    const vec3 eye(.13f, 1.55f, -4.9f);
    if (doorway)
        return {eye, glm::normalize(vec3(0, .18f, -3.35f) - eye), glm::radians(70.f), 16.f / 9, .03f, 60};
    return {{shift, 2, 8.35f}, {0, 0, -1}, glm::radians(45.f), 16.f / 9, .03f, 60};
}

using Mode = gpu::DiffuseLight;

inline gpu::Lighting lighting() {
    gpu::Lighting light;
    light.clear = {0, 0, 0, 1};
    light.radiance = light.ambient = vec3(0);
    return light;
}

inline const char* active(const gpu::Pipeline& pipeline) {
    switch (pipeline.diffuseLight()) {
    case gpu::DiffuseTechnique::off: return "off";
    case gpu::DiffuseTechnique::surface: return "surface";
    case gpu::DiffuseTechnique::rayTraced: return "rayTraced";
    case gpu::DiffuseTechnique::probes: return "probes";
    case gpu::DiffuseTechnique::hardwareProbes: return "hardwareProbes";
    default: throw std::runtime_error("Unknown diffuse technique");
    }
}

struct Trial {
    Mode mode;
    unsigned samples;
    bool moving;
    unsigned draws = 0;
};
inline constexpr std::array modes{Mode::off, Mode::shared, Mode::automatic, Mode::low, Mode::enhanced, Mode::probes};
inline constexpr std::array names{"off", "shared", "automatic", "low", "enhanced", "probes"};
inline const char* name(Mode mode) { return names.at(std::size_t(std::ranges::find(modes, mode) - modes.begin())); }

struct Cost {
    Room room;
    Trial trial;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Cost(const std::filesystem::path& shaders, Trial test) : room(false, test.draws), trial(test) {
        gpu::Quality q{.shadowResolution = 2048, .photometric = true};
        q.diffuseGrid = true;
        q.outputPass = q.bloomPyramid = true;
        q.sunCascades = 4;
        q.sunDistance = 80;
        q.pageSize = 1024;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        q.benchmark = true;
#endif
        gpu::Config config{.width = 1920, .height = 1080, .shaderDirectory = shaders, .repeatable = true};
        config.offscreenClear = lighting().clear;
        pipeline = std::make_unique<gpu::Pipeline>(room.scene, config, q);
    }

    void draw(unsigned tick) {
        const float phase = trial.moving ? .5f - .5f * std::cos(float(tick) * glm::pi<float>() / 60) : 0;
        if (!trial.draws)
            room.move(phase, phase);
        gpu::Effects fx;
        fx.diffuseLight = trial.mode;
        fx.diffuseSamples = trial.samples;
        fx.indirect = trial.mode == Mode::off ? 0.f : 1.f;
        fx.reflections = 0;
        fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
        fx.finish.bloom = .15f;
        fx.continuousLighting = true;
        render::ViewInput view{.camera = camera(), .width = 1920, .height = 1080, .time = float(tick) / 60,
                               .sampling = render::Sampling::temporal, .cut = tick == 0};
        pipeline->draw(view, lighting(), fx);
    }

    const char* scaleDraw(unsigned tick) {
        draw(tick);
        return active(*pipeline);
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
inline void cost(const std::filesystem::path& shaders, const std::filesystem::path& out) {
    using Clock = std::chrono::steady_clock;
    const auto elapsed = [](auto start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    if (!std::filesystem::create_directories(out))
        throw std::runtime_error("Choose a fresh indirect-cost directory");
    std::ofstream log(out / "room.jsonl");
    // All probes use the timing route, including the same warmup and first measured tick.
    // Complete them first and keep their colour readbacks out of every measured frame.
    for (const bool moving : {false, true}) {
        std::string dark;
        for (const auto mode : modes) {
            const auto start = Clock::now();
            Cost c(shaders, {mode, 8, moving});
            auto& p = *c.pipeline;
            if (!p.adapter().contains("4090"))
                throw std::runtime_error("Expected RTX 4090, got " + p.adapter());
            c.draw(0);
            p.benchmarkWait();
            const auto first = elapsed(start);
            for (unsigned i = 1; i <= 60; ++i)
                c.draw(i);
            const auto base = std::string(moving ? "moving-" : "still-") + name(mode);
            const auto file = out / (base + ".png");
            p.capture(file);
            std::ifstream input(file, std::ios::binary);
            const std::string png(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
            if (mode == Mode::off)
                dark = png;
            else if (dark.empty() || png.empty() || png == dark || p.diffuseLight() == gpu::DiffuseTechnique::off)
                throw std::runtime_error("Timing probe found no diffuse light in " + base);
            log << "{\"probe\":\"" << base << "\",\"active\":\"" << active(p) << "\",\"firstMs\":" << first
                << ",\"working\":" << p.diffuseBytes() << ",\"adapter\":\"" << p.adapter() << "\"}\n";
            std::cout << base << " tick 60 " << p.adapter() << " " << active(p) << " first " << first << " ms\n";
        }
    }

    const auto run = [&](Trial t, unsigned repeat) {
        Cost c(shaders, t);
        auto& p = *c.pipeline;
        std::array<double, 360> cpu{}, gpu{};
        std::uint64_t peak = 0, working = 0;
        for (unsigned i = 0; i < 420; ++i) {
            const auto start = Clock::now();
            c.draw(i);
            const auto ms = elapsed(start);
            // Wait outside the CPU interval. No colour capture or presentation.
            const auto frame = p.benchmarkSample();
            peak = std::max(peak, frame.videoBytes);
            working = std::max(working, p.diffuseBytes());
            if (i >= 60) {
                cpu[i - 60] = ms;
                gpu[i - 60] = frame.gpuMs;
            }
        }
        log << "{\"mode\":\"" << name(t.mode) << "\",\"active\":\"" << active(p) << "\",\"moving\":"
            << int(t.moving) << ",\"samples\":" << t.samples << ",\"repeat\":" << repeat << ",\"bytes\":" << peak
            << ",\"working\":" << working;
        const auto array = [&](auto& data) {
            for (unsigned i = 0; i < data.size(); ++i)
                log << (i ? "," : "[") << data[i];
            log << "]";
        };
        log << ",\"cpu\":";
        array(cpu);
        log << ",\"gpu\":";
        array(gpu);
        log << "}\n" << std::flush;
        if (!log) throw std::runtime_error("Could not save room.jsonl");
    };
    for (unsigned repeat = 0; repeat < 3; ++repeat) {
        for (const bool moving : {false, true})
            for (unsigned i = 0; i < modes.size(); ++i)
                run({modes[repeat % 2 ? modes.size() - 1 - i : i], 8, moving}, repeat);
        for (unsigned bound : {4u, 16u})
            run({Mode::shared, bound, true}, repeat);
    }

    // Keep the larger fixture and its allocations out of every timing trial.
    std::ofstream scale(out / "scale.jsonl");
    for (unsigned repeat = 0; repeat < 4; ++repeat) {
        const unsigned draws = repeat == 3 ? 65 : 63;
        for (unsigned i = 0; i < modes.size(); ++i) {
            const auto mode = modes[repeat % 2 ? modes.size() - 1 - i : i];
            Cost c(shaders, {mode, 8, false, draws});
            auto& p = *c.pipeline;
            if (!p.adapter().contains("4090"))
                throw std::runtime_error("Expected RTX 4090, got " + p.adapter());
            std::uint64_t peak = 0, working = 0;
            std::string_view selected;
            for (unsigned tick = 0; tick < 6; ++tick) {
                selected = c.scaleDraw(tick);
                peak = std::max(peak, p.benchmarkSample().videoBytes);
                working = std::max(working, p.diffuseBytes());
            }
            scale << "{\"draws\":" << draws << ",\"triangles\":" << scaleTriangles << ",\"mode\":\""
                  << name(mode) << "\",\"active\":\"" << selected << "\",\"repeat\":" << repeat
                  << ",\"working\":" << working << ",\"bytes\":" << peak << "}\n" << std::flush;
            if (!scale) throw std::runtime_error("Could not save scale.jsonl");
        }
    }
}
#endif
} // namespace roomcheck
