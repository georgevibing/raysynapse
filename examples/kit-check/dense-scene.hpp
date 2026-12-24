// SPDX-License-Identifier: MIT
// The dense comparison with other engines (reference/README.md): the stone town that reference/dense-scene.mjs
// wrote, drawn by the stock path at the starter's High level. Included by main.cpp.
#pragma once
#include <engine/stage/stage.hpp>

#include <chrono>
#include <fstream>
#include <iomanip>

namespace densecheck {
namespace fs = std::filesystem;
namespace gpu = engine::gpu;
namespace materials = engine::materials;
namespace render = engine::render;
namespace stage = engine::stage;
struct Town {
    struct Pose {
        glm::vec3 eye{}, look{};
    };
    unsigned wide = 0, high = 0, rate = 0;
    float fov = 0, nearest = 0, farthest = 0;
    glm::vec3 sun{}, sunlight{}, even{};
    std::vector<std::pair<std::string, std::vector<Pose>>> shots;
    materials::Environment light;
    stage::Stage stage;
    bool windy = false; // Some materials move in the wind. See sway.slang.

    explicit Town(const fs::path& folder) {
        std::ifstream text(folder / "scene.txt");
        std::size_t count = 0, frames = 0;
        if (!(text >> wide >> high >> rate >> fov >> nearest >> farthest >> sun.x >> sun.y >> sun.z >> sunlight.x >> sunlight.y >> sunlight.z >>
              even.x >> even.y >> even.z >> count) || count > 64)
            throw std::runtime_error("No scene.txt from reference/dense-scene.mjs in " + folder.string());
        std::vector<stage::Model> models(count);
        std::vector<std::string> names(count);
        for (std::size_t i = 0; auto& model : models) {
            auto& name = names[i++];
            text >> name;
            std::ifstream file(folder / (name + ".pack"), std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            model = stage.load(std::as_bytes(std::span(bytes)), name);
        }
        text >> count;
        for (std::size_t i = 0; i < count && text; ++i) {
            std::size_t which = 0;
            glm::vec3 at{};
            float yaw = 0, size = 1;
            text >> which >> at.x >> at.y >> at.z >> yaw >> size;
            (void)stage.spawn(models.at(which), glm::scale(glm::rotate(glm::translate(glm::mat4(1), at), yaw, glm::vec3(0, 1, 0)), glm::vec3(size)));
        }
        text >> count >> frames;
        shots.resize(std::min<std::size_t>(count, 16));
        for (auto& [name, list] : shots) {
            text >> name;
            list.resize(frames);
            for (auto& p : list)
                text >> p.eye.x >> p.eye.y >> p.eye.z >> p.look.x >> p.look.y >> p.look.z;
        }
        if (!text)
            throw std::runtime_error("scene.txt ends early");
        if (!(text >> count))
            count = 0; // A scene that was made before some had wind.
        for (std::size_t i = 0; i < count; ++i) {
            std::size_t which = 0;
            glm::vec4 wind{};
            text >> which >> wind.x >> wind.y >> wind.z >> wind.w;
            auto* material = text ? stage.material(models.at(which), names[which]) : nullptr;
            if (!material)
                throw std::runtime_error("scene.txt names no material that moves");
            material->shader = 0;
            material->parameters = wind;
            material->displacement = wind.x + 2 * wind.z;
            windy = true;
        }
        light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, even), 32, 64);
    }
    // examples/starter/template/raster.hpp at High, without what the comparison leaves out in every engine:
    // reflections, bloom, tone curve and metering.
    // `clusters` takes Quality::virtualGeometry, for packs that were imported with it.
    [[nodiscard]] gpu::Quality quality(bool clusters = false, bool culling = true) const {
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 4;
        q.pageSize = 1024;
        q.sunDistance = 80;
        q.virtualGeometry = clusters ? 1024 : 0;
        q.occlusionCulling = culling;
        if (windy)
            q.shaders = {"sway"};
        return q;
    }
    [[nodiscard]] static gpu::Effects effects() {
        gpu::Effects e;
        e.extent = 80;
        e.bias = .01f;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        return e;
    }
    [[nodiscard]] gpu::Lighting lighting() const {
        gpu::Lighting l;
        l.direction = sun;
        l.radiance = sunlight;
        l.ambient = glm::vec3(0);
        l.clear = {even, 1};
        return l;
    }
    [[nodiscard]] render::ViewInput view(const Pose& p, float time) const {
        return {.camera = {p.eye, glm::normalize(p.look - p.eye), fov, float(wide) / float(high), nearest, farthest},
                .width = wide, .height = high, .time = time, .sampling = render::Sampling::temporal};
    }
};
inline void report(const gpu::Pipeline& pipeline) {
    if (const auto culling = pipeline.occlusionCulling(); culling.technique == gpu::CullingTechnique::occlusion)
        std::cout << "  hidden: " << culling.hidden << " of " << culling.tested << " objects, " << double(culling.triangles) / 1e6 << " M triangles, "
                  << double(culling.bytes) / 1048576 << " MiB" << std::endl;
    const auto state = pipeline.virtualGeometry();
    if (state.technique == gpu::GeometryTechnique::off)
        return;
    std::cout << "  virtual geometry: " << (state.technique == gpu::GeometryTechnique::clusters ? "clusters" : "levels") << ' ' << state.reason
              << ", " << state.draws << " objects, " << state.clusters << " clusters, " << double(state.triangles) / 1e6 << " M triangles with the shadows, "
              << (state.used >> 20) << " of " << (state.capacity >> 20) << " MiB and " << (state.working >> 20) << " MiB of lists, " << state.missing
              << " meshes missing, error x" << state.coarser << ", shadows x" << state.coarserShadows << (state.full ? ", FULL" : "") << std::endl;
}
#ifndef __EMSCRIPTEN__
// Writes ours-<shot>-<frame>.png of the first, the middle and the last pose of each shot, held until it settles,
// and full-<shot>-<frame>.png of the same pose with every triangle. The two differ by what the detail levels change.
// With packs that have clusters it also writes clusters-<shot>-<frame>.png. With `film` it writes the first 60
// frames of each shot as they play, to compare what changes from one to the next.
inline void draw(const fs::path& root, const fs::path& folder, bool debug, bool film) {
    Town town(folder);
    gpu::Config config{.width = town.wide, .height = town.high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
    config.debug = debug;
    const float usual = town.stage.detail();
    for (const std::string kind : {"ours", "full", "clusters"}) {
        const bool full = kind == "full", clusters = kind == "clusters";
        if (clusters && town.stage.scene().clusters.empty())
            break;
        town.stage.detail(full ? 0 : usual);
        gpu::Pipeline pipeline(town.stage.scene(), config, town.quality(clusters));
        if (kind == "ours")
            std::cout << pipeline.adapter() << ", millions of triangles before the camera\n" << std::fixed << std::setprecision(2);
        float time = 0;
        for (const auto& [name, list] : town.shots) {
            std::vector poses{std::size_t(0), list.size() / 2, list.size() - 1};
            if (film)
                for (poses.assign(1, 0); poses.size() < (std::min)(list.size(), std::size_t(60));)
                    poses.push_back(poses.size());
            for (const std::size_t i : poses) {
                gpu::FrameStats::Totals camera{};
                for (int hold = 0; hold < (film && i ? 1 : 40); ++hold) {
                    town.stage.update(1.f / float(town.rate));
                    (void)town.stage.sync(pipeline);
                    auto view = town.view(list[i], time);
                    view.cut = hold == 0 && !(film && i);
                    pipeline.draw(view, town.lighting(), Town::effects(), town.stage.policy(), nullptr, &camera);
                    time += 1.f / float(town.rate);
                }
                pipeline.capture(folder / (kind + "-" + name + "-" + std::to_string(i) + ".png"));
                std::cout << "  " << kind << ' ' << name << ' ' << i << ' ' << double(camera.opaque.triangles) / 1e6 << std::endl;
                report(pipeline);
            }
        }
    }
    town.stage.detail(usual);
}
#endif
#ifdef ENGINE_STUDIO_BENCHMARK
} // namespace densecheck
#include "busy.hpp"
namespace densecheck {
// What the town costs: kit-check <folder> --dense-cost in a build with -DKIT_CHECK_COST=ON. Each shot plays
// twice, forwards and backwards, after it has settled on its first pose. With and without the test for hidden objects.
inline void cost(const fs::path& shaders, const fs::path& folder) {
    Town town(folder);
    costcheck::Busy busy;
    for (const auto [clusters, culling] : {std::pair{false, false}, {false, true}, {true, false}, {true, true}}) {
        if (clusters && town.stage.scene().clusters.empty())
            break;
        auto quality = town.quality(clusters, culling);
        quality.benchmark = true;
        gpu::Pipeline pipeline(town.stage.scene(), {.width = town.wide, .height = town.high, .shaderDirectory = shaders, .repeatable = true}, quality);
        const auto stats = town.stage.stats();
        std::cout << pipeline.adapter() << ", " << stats.objects << " objects, " << (stats.sceneBytes >> 20) << " MiB of geometry, " << (clusters ? "clusters" : "levels") << (culling ? "" : " with all") << '\n'
                  << "median and 95th percentile, ms: processor | graphics card: shadows, scene, resolve, all\n" << std::fixed << std::setprecision(2);
        float time = 0;
        for (const auto& [name, list] : town.shots) {
            std::array<std::vector<double>, 5> times;
            gpu::FrameStats::Totals camera{};
            const int count = int(list.size());
            for (int i = -40; i < 2 * count; ++i) {
                const auto start = std::chrono::steady_clock::now();
                town.stage.update(1.f / float(town.rate));
                (void)town.stage.sync(pipeline);
                pipeline.draw(town.view(list[std::size_t(i < 0 ? 0 : i < count ? i : 2 * count - 1 - i)], time), town.lighting(), Town::effects(), town.stage.policy(), nullptr, i == count / 2 ? &camera : nullptr);
                const std::chrono::duration<double, std::milli> spent = std::chrono::steady_clock::now() - start;
                time += 1.f / float(town.rate);
                pipeline.benchmarkWait();
                const auto sample = pipeline.benchmarkSample();
                if (i >= 0)
                    for (std::size_t k = 0; const double value : {spent.count(), sample.lightMs, sample.sceneMs, sample.resolveMs, sample.gpuMs})
                        times[k++].push_back(value);
                busy();
            }
            std::cout << "  " << std::setw(7) << std::left << name;
            for (auto& t : times) {
                std::ranges::sort(t);
                std::cout << "  " << t[t.size() / 2] << ' ' << t[t.size() * 95 / 100];
            }
            std::cout << "  | camera: " << camera.opaque.instances << " objects in " << camera.opaque.calls << " draws, "
                      << double(camera.opaque.triangles) / 1e6 << " M triangles" << std::endl;
            report(pipeline);
        }
    }
}
#endif
#ifdef __EMSCRIPTEN__
// The same poses in a browser, one frame for each call. reference/dense-web.mjs puts the files into /dense.
struct Browser {
    Town town{"/dense"};
    std::optional<gpu::Pipeline> pipeline;
    float time = 0;
    void open(bool clusters, bool culling) {
        pipeline.reset();
        time = 0; // The same wind for both.
        pipeline.emplace(town.stage.scene(),
                         gpu::Config{.width = town.wide, .height = town.high, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true},
                         town.quality(clusters, culling));
    }
    void draw(std::size_t shot, std::size_t pose, bool cut) {
        town.stage.update(1.f / float(town.rate));
        (void)town.stage.sync(*pipeline);
        auto view = town.view(town.shots.at(shot).second.at(pose), time);
        view.cut = cut;
        pipeline->draw(view, town.lighting(), Town::effects(), town.stage.policy());
        time += 1.f / float(town.rate);
    }
};
#endif
} // namespace densecheck
