// SPDX-License-Identifier: MIT
// The motion comparison with Unreal (reference/README.md): the bust that reference/motion-scene.mjs wrote, in
// four moves of 120 frames, drawn by the stock path at the starter's High level. Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <raysynapse/stage/stage.hpp>

#include <fstream>
#include <iomanip>

namespace lobecheck {
// As examples/worlds/flats/scene.hpp dresses the driver.
inline void dressBust(stage::Stage& stage, stage::Model model) {
    const auto find = [&](const char* part) -> render::Material& { return *stage.material(model, part); };
    auto& face = find("face");
    face.coat = .22f;
    face.lobes = {.coatRoughness = .34f, .coatNormalMap = face.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    (void)stage.bakeThickness(model, "face");
    auto& limb = find("limb");
    limb.coat = .15f;
    limb.lobes = {.coatRoughness = .35f, .coatNormalMap = limb.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    find("eye").lobes = {.ior = 1.336f, .iris = .236f, .pupil = .32f};
    (void)stage.fitCornea(model, "eye");
    find("hair").lobes = {.ior = 1.55f, .hair = .003f, .hairAcross = .3f};
    for (const char* part : {"lash", "brow"})
        find(part).reflection = .2f;
    find("cloth").lobes = {.sheenColour = glm::vec3(.10f, .10f, .11f), .sheenRoughness = .5f};
}
struct MotionScene {
    struct Frame {
        glm::vec3 eye{}, sun{};
        float yaw = 0;
    };
    unsigned wide = 0, high = 0, rate = 0;
    float fov = 0;
    glm::vec3 sunlight{}, even{};
    std::vector<std::pair<std::string, std::vector<Frame>>> moves;
    std::vector<char> model;
    materials::Environment light;

    explicit MotionScene(const fs::path& folder) {
        std::ifstream text(folder / "scene.txt");
        unsigned count = 0, frames = 0;
        if (!(text >> wide >> high >> rate >> fov >> sunlight.x >> sunlight.y >> sunlight.z >> even.x >> even.y >> even.z >> count >> frames) || count > 8)
            throw std::runtime_error("No scene.txt from reference/motion-scene.mjs in " + folder.string());
        moves.resize(count);
        for (auto& [name, list] : moves) {
            text >> name;
            list.resize(frames);
            for (auto& f : list)
                text >> f.eye.x >> f.eye.y >> f.eye.z >> f.yaw >> f.sun.x >> f.sun.y >> f.sun.z;
        }
        if (!text)
            throw std::runtime_error("scene.txt ends early");
        std::ifstream file(folder / "bust.pack", std::ios::binary);
        model.assign(std::istreambuf_iterator<char>(file), {});
        light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, even), 32, 64);
    }
    // examples/starter/template/raster.hpp at High, without its bloom, tone curve and metering, which the
    // comparison leaves out.
    [[nodiscard]] gpu::Quality quality() const {
        gpu::Quality q{.shadowResolution = 2048, .photometric = true, .environment = &light};
        q.lobes = q.scatterBlur = true;
        q.temporalScale = gpu::TemporalScale::native;
        q.screenReflections = true;
        q.sunCascades = 4;
        q.pageSize = 1024;
        q.sunDistance = 80;
        q.sunPoolMiB = render::shadows::SUN_POOL_MIB;
        return q;
    }
    [[nodiscard]] static gpu::Effects effects() {
        gpu::Effects e;
        e.extent = 12;
        e.bias = .01f;
        e.indirect = e.bounceRadius = 0;
        e.samples = 1;
        e.reflections = 1;
        return e;
    }
    [[nodiscard]] gpu::Lighting lighting(bool dark = false) const {
        gpu::Lighting l;
        l.radiance = dark ? glm::vec3(0) : sunlight;
        l.ambient = glm::vec3(0);
        l.clear = {0, 0, 0, 1};
        return l;
    }
    [[nodiscard]] render::ViewInput view(glm::vec3 eye, float time) const {
        return {.camera = {eye, glm::normalize(-eye), fov, float(wide) / float(high), .05f, 40}, .width = wide, .height = high,
                .time = time, .sampling = render::Sampling::temporal};
    }
};
// Writes ours/<move>-<frame>.png as a player sees the frame and ours/<move>-<frame>-<0..3>.png of the same pose
// held until it settles. The move `cover` is the camera backing away from white hair in front of black.
inline void drawMotionScene(const fs::path& root, const fs::path& folder, bool debug) {
    constexpr unsigned settle = 40, stills = 4, first = 19;
    const MotionScene scene(folder);
    auto all = scene.moves;
    all.push_back({"cover", all.back().second});
    fs::create_directories(folder / "ours");
    for (const auto& [name, list] : all) {
        stage::Stage stage;
        const auto model = stage.load(std::as_bytes(std::span(scene.model)), "bust");
        dressBust(stage, model);
        const auto find = [&](const char* part) -> render::Material& { return *stage.material(model, part); };
        const bool cover = name == "cover";
        if (cover)
            for (const char* part : {"face", "limb", "eye", "hair", "lash", "brow", "cloth", "band"}) {
                auto& m = find(part);
                const bool hair = std::string_view(part) == "hair";
                m.lobes = {};
                m.unlit = true;
                m.coat = 0;
                // The map keeps its cut-out and loses its colour.
                m.base = glm::vec4(glm::vec3(0), m.base.a);
                m.emissive = glm::vec3(hair ? 1.f : 0.f);
            }
        const auto bust = stage.spawn(model);

        gpu::Config config{.width = scene.wide, .height = scene.high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        auto quality = scene.quality();
        if (cover)
            quality.lobes = quality.scatterBlur = false;
        gpu::Pipeline pipeline(stage.scene(), config, quality);
        auto effects = scene.effects();
        effects.environmentScale = cover ? 0.f : 1.f;
        effects.continuousLighting = name == "sun"; // As the day and night recipe tells a game to.
        auto lighting = scene.lighting(cover);
        float time = 0;
        const auto draw = [&](const MotionScene::Frame& f, bool cut) {
            stage.move(bust, glm::rotate(glm::mat4(1), f.yaw, glm::vec3(0, 1, 0)), cut ? stage::Motion::teleport : stage::Motion::continuous);
            stage.update(1.f / float(scene.rate));
            (void)stage.sync(pipeline);
            lighting.direction = f.sun;
            auto view = scene.view(f.eye, time);
            view.cut = cut;
            pipeline.draw(view, lighting, effects, stage.policy());
            time += 1.f / float(scene.rate);
        };
        const auto path = [&](std::size_t i, const char* tail) {
            char number[8];
            std::snprintf(number, sizeof(number), "%03u", unsigned(i));
            return folder / "ours" / (name + "-" + number + tail + ".png");
        };
        const auto hold = [&](const MotionScene::Frame& f) {
            for (unsigned k = 0; k < settle; ++k)
                draw(f, k == 0);
        };
        const auto wanted = [&](std::size_t i) { // The white hair at 0.7, 2, 4 and 7 metres.
            return cover ? i == 0 || i == 54 || i == 90 || i == 119 : i >= first;
        };
        hold(list.front());
        for (std::size_t i = 0; i < list.size(); ++i) {
            draw(list[i], false);
            if (wanted(i))
                pipeline.capture(path(i, ""));
        }
        std::cout << name << ' ' << pipeline.adapter() << ", history " << int(pipeline.temporalState().technique) << ", skin "
                  << int(pipeline.scatterMode()) << std::endl;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (!wanted(i))
                continue;
            hold(list[i]);
            for (unsigned k = 0; k < stills; ++k) {
                const std::string tail = "-" + std::to_string(k);
                pipeline.capture(path(i, tail.c_str()));
                draw(list[i], false);
            }
        }
    }
}
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// What skin costs with the face filling the view: kit-check <folder> --motion-cost in a build with
// -DKIT_CHECK_COST=ON. The camera goes a little to and fro, as in play. `blur` is the starter at High and `edge`
// its fallback. The other two have no skin, with and without the blur reserved.
inline void motionCost(const fs::path& shaders, const fs::path& folder) {
    struct Row {
        const char* name;
        bool skin, blur, reserved;
    };
    constexpr std::array rows{Row{"blur", true, true, true}, Row{"edge", true, false, true}, Row{"no skin", false, true, true},
                              Row{"no skin, no blur reserved", false, true, false}};
    const MotionScene scene(folder);
    std::array<std::vector<double>, rows.size()> times;
    for (int round = 0; round < 6; ++round)
        for (std::size_t step = 0; step < rows.size(); ++step) {
            const auto which = round % 2 ? rows.size() - 1 - step : step;
            stage::Stage stage;
            const auto model = stage.load(std::as_bytes(std::span(scene.model)), "bust");
            dressBust(stage, model);
            if (!rows[which].skin)
                for (const char* part : {"face", "limb"}) {
                    auto& l = stage.material(model, part)->lobes;
                    l.scatter = 0, l.scatterMap = -1, l.thickness = 0;
                }
            (void)stage.spawn(model);
            auto quality = scene.quality();
            quality.benchmark = true;
            quality.scatterBlur = rows[which].reserved;
            gpu::Pipeline pipeline(stage.scene(), {.width = scene.wide, .height = scene.high, .shaderDirectory = shaders, .repeatable = true}, quality);
            auto effects = scene.effects();
            effects.scatterBlur = rows[which].blur;
            auto lighting = scene.lighting();
            lighting.direction = scene.moves.front().second.front().sun;
            for (int frame = 0; frame < 160; ++frame) {
                const float a = .1f * std::sin(.05f * float(frame));
                stage.update(1.f / 60);
                (void)stage.sync(pipeline);
                pipeline.draw(scene.view(.36f * glm::vec3(std::sin(a), 0, std::cos(a)), float(frame) / 60), lighting, effects, stage.policy());
                pipeline.benchmarkWait();
                if (frame >= 60)
                    times[which].push_back(pipeline.benchmarkSample().gpuMs);
            }
            constexpr std::array modes{gpu::ScatterMode::blur, gpu::ScatterMode::edge, gpu::ScatterMode::none, gpu::ScatterMode::none};
            if (pipeline.scatterMode() != modes[which])
                throw std::runtime_error(std::string("The row drew something else: ") + rows[which].name);
        }
    std::cout << "A face that fills 1920 x 1080, whole frame on the graphics card, median and middle half, ms\n" << std::fixed << std::setprecision(3);
    for (std::size_t which = 0; which < rows.size(); ++which) {
        auto& t = times[which];
        std::ranges::sort(t);
        std::cout << "  " << rows[which].name << "  " << t[t.size() / 2] << "  " << t[t.size() / 4] << " to " << t[t.size() * 3 / 4] << '\n';
    }
}
#endif
} // namespace lobecheck
