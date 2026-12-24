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

    explicit Town(const fs::path& folder) {
        std::ifstream text(folder / "scene.txt");
        std::size_t count = 0, frames = 0;
        if (!(text >> wide >> high >> rate >> fov >> nearest >> farthest >> sun.x >> sun.y >> sun.z >> sunlight.x >> sunlight.y >> sunlight.z >>
              even.x >> even.y >> even.z >> count) || count > 64)
            throw std::runtime_error("No scene.txt from reference/dense-scene.mjs in " + folder.string());
        std::vector<stage::Model> models(count);
        for (auto& model : models) {
            std::string name;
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
        light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, even), 32, 64);
    }
    // examples/starter/template/raster.hpp at High, without what the comparison leaves out in every engine:
    // reflections, bloom, tone curve and metering.
    [[nodiscard]] gpu::Quality quality() const {
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 4;
        q.pageSize = 1024;
        q.sunDistance = 80;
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
// Writes ours-<shot>-<frame>.png of the first, the middle and the last pose of each shot, held until it settles,
// and full-<shot>-<frame>.png of the same pose with every triangle. The two differ by what the detail levels change.
inline void draw(const fs::path& root, const fs::path& folder, bool debug) {
    Town town(folder);
    gpu::Config config{.width = town.wide, .height = town.high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
    config.debug = debug;
    const float usual = town.stage.detail();
    for (const bool full : {false, true}) {
        town.stage.detail(full ? 0 : usual);
        gpu::Pipeline pipeline(town.stage.scene(), config, town.quality());
        if (!full)
            std::cout << pipeline.adapter() << ", millions of triangles before the camera\n" << std::fixed << std::setprecision(2);
        float time = 0;
        for (const auto& [name, list] : town.shots)
            for (const std::size_t i : {std::size_t(0), list.size() / 2, list.size() - 1}) {
                gpu::FrameStats::Totals camera{};
                for (int hold = 0; hold < 40; ++hold) {
                    town.stage.update(1.f / float(town.rate));
                    (void)town.stage.sync(pipeline);
                    auto view = town.view(list[i], time);
                    view.cut = hold == 0;
                    pipeline.draw(view, town.lighting(), Town::effects(), town.stage.policy(), nullptr, &camera);
                    time += 1.f / float(town.rate);
                }
                pipeline.capture(folder / ((full ? "full-" : "ours-") + name + "-" + std::to_string(i) + ".png"));
                std::cout << "  " << (full ? "full " : "ours ") << name << ' ' << i << ' ' << double(camera.opaque.triangles) / 1e6 << std::endl;
            }
    }
    town.stage.detail(usual);
}
#ifdef ENGINE_STUDIO_BENCHMARK
// What the town costs: kit-check <folder> --dense-cost in a build with -DKIT_CHECK_COST=ON. Each shot plays
// twice, forwards and backwards, after it has settled on its first pose.
inline void cost(const fs::path& shaders, const fs::path& folder) {
    Town town(folder);
    auto quality = town.quality();
    quality.benchmark = true;
    gpu::Pipeline pipeline(town.stage.scene(), {.width = town.wide, .height = town.high, .shaderDirectory = shaders, .repeatable = true}, quality);
    const auto stats = town.stage.stats();
    std::cout << pipeline.adapter() << ", " << stats.objects << " objects, " << (stats.sceneBytes >> 20) << " MiB of geometry\n"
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
        }
        std::cout << "  " << std::setw(7) << std::left << name;
        for (auto& t : times) {
            std::ranges::sort(t);
            std::cout << "  " << t[t.size() / 2] << ' ' << t[t.size() * 95 / 100];
        }
        std::cout << "  | camera: " << camera.opaque.instances << " objects in " << camera.opaque.calls << " draws, "
                  << double(camera.opaque.triangles) / 1e6 << " M triangles" << std::endl;
    }
}
#endif
} // namespace densecheck
