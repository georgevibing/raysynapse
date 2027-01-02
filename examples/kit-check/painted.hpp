// SPDX-License-Identifier: MIT
#pragma once
// Pictures that the game paints, Quality::hostPictures and Pipeline::paint, on both players: kit-check
// --painted (docs/painted-pictures.md). A shader reads what this file paints a piece at a time while the
// frames run, or works out the same texels by itself. The two pictures must be equal, so a part that
// arrives a frame late, in the wrong place, with its channels mixed or not at all shows. The same with
// temporal scaling, four samples, shadows that a painted hole cuts, reflections, glass, outlines, occlusion,
// a render target and after the scene grew. baked.mjs compares the pairs and the refusals.
#include "baked.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <raysynapse/device/pictures.hpp>
#include <iomanip>
#include <iostream>

namespace paintcheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

enum Setup { stock, four, native, scale67, paged, rich };
enum Surface { painted, worked, texture };
enum Look { texels, filtered, holes };

struct Policy : render::ScenePolicy {
    unsigned marked = UINT32_MAX;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const { style.outline = id == marked ? 1 : 0; }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<std::array<std::string, 3>> equal;
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene;
    Policy policy;
    unsigned board = 0, print = 0, wall = 0, glass = 0, mirror = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;
    static constexpr unsigned side = 64;
    // The second picture is a part of a larger array of the game, which Pipeline::paint reads with a stride.
    static constexpr unsigned wide = 100, inset = 17;
    std::vector<std::uint8_t> sheet = std::vector<std::uint8_t>(std::size_t(wide) * (side + 9), 255);

    static std::array<std::uint8_t, 4> first(int x, int y, int step) {
        const bool band = y >= 20 && y < 28, now = band && x >= step && x < step + 8;
        const int v = now ? 230 : band && x < step ? 40 : ((x >> 3) ^ (y >> 3)) & 1 ? 128 : 64;
        return {std::uint8_t(v), std::uint8_t(255 - v), std::uint8_t(x * 4), std::uint8_t(y * 4)};
    }
    static std::vector<std::uint8_t> part(const gpu::PictureRect& r, int step) {
        std::vector<std::uint8_t> out;
        for (unsigned y = r.y; y < r.y + r.height; ++y)
            for (unsigned x = r.x; x < r.x + r.width; ++x)
                for (const auto v : first(int(x), int(y), step))
                    out.push_back(v);
        return out;
    }

    // Full and empty channels alone read the same with and without the colour curve of a stock map.
    static std::vector<std::uint8_t> stark() {
        auto out = part({0, 0, side, side}, 20);
        for (std::size_t i = 0; i < out.size(); ++i)
            out[i] = i % 4 == 3 || out[i] > 100 ? 255 : 0;
        return out;
    }

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        const auto draw = [&](render::Geometry geometry, render::Material material, glm::vec3 place, render::MeshBuilder::Maps maps = {}) {
            return unsigned(b.mesh(b.geometry(std::move(geometry)), b.material(std::move(material), maps), at(place)).index());
        };
        render::Material own{.name = "Painted", .base = {1, 1, 1, 1}, .roughness = .8f};
        own.shader = 1;
        own.cutoff = .5f, own.doubleSided = true;
        render::Texture still{"Pattern", side, side, 1, render::Format::srgb8, stark()};
        const auto albedo = b.texture(std::move(still));
        wall = draw(render::plane(14, 9), {.name = "Wall", .base = {.5f, .5f, .5f, 1}, .roughness = 1}, {0, 0, -1.5f});
        board = draw(render::plane(6, 4), own, {0, 0, 0});
        print = draw(render::plane(6, 4), {.name = "Print", .base = {1, 1, 1, 1}, .roughness = .8f}, {0, 0, 0}, {.albedo = albedo});
        render::Material pane{.name = "Glass", .base = {.6f, .8f, .7f, 1}, .roughness = .1f};
        pane.lobes.transmission = 1;
        glass = draw(render::plane(1.5f, 1.5f), pane, {-1.6f, -.6f, .6f});
        mirror = draw(render::plane(1.6f, 3), {.name = "Mirror", .base = {.9f, .9f, .9f, 1}, .roughness = .08f, .metallic = 1}, {0, 0, 0});
        scene = b.finish();
        scene.nodes[scene.draws[mirror].node].local = glm::translate(glm::mat4(1), {3.4f, 0, .7f}) * glm::rotate(glm::mat4(1), -1.1f, {0, 1, 0});
        scene.updateWorld();
        makeShots();
    }

    gpu::Quality quality(Setup setup) const {
        gpu::Quality q{.photometric = true};
        q.shaders = {"plain", "painted"};
        q.hostPictures = {{.width = side, .height = side}, {.width = side, .height = side, .format = gpu::Picture::r8}};
        if (setup == four)
            q.sceneSamples = 4;
        if (setup == native || setup == rich)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == paged || setup == rich)
            q.shadowPages = 4, q.sunCascades = 2, q.sunDistance = 20;
        if (setup == rich)
            q.lobes = q.screenReflections = q.ambientOcclusion = q.outputPass = true, q.outlineSamples = 4;
        return q;
    }
    std::unique_ptr<gpu::Pipeline> make(const gpu::Quality& q) {
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        return std::make_unique<gpu::Pipeline>(scene, c, q);
    }
    void renew(Setup setup) {
        pipeline.reset(); // One pipeline per window. Its pictures start as zeros.
        if (draws)
            shrink();
        pipeline = make(quality(setup));
    }

    // What changed from the step before, and the whole second picture out of the larger array.
    void paint(int step, bool whole) {
        if (whole) {
            (void)pipeline->paint(0, {0, 0, side, side}, part({0, 0, side, side}, step));
        } else {
            const gpu::PictureRect brush{unsigned(step - 1), 20, 9, 8};
            if (pipeline->paint(0, brush, part(brush, step)) != 9 * 8 * 4)
                throw std::runtime_error("Pipeline::paint does not say what it took");
        }
        for (unsigned y = 0; y < side; ++y)
            for (unsigned x = 0; x < side; ++x)
                sheet[std::size_t(y + 4) * wide + inset + x] = std::uint8_t((x * 3 + y * 5 + unsigned(step) * 2) & 255);
        (void)pipeline->paint(1, {0, 0, side, side}, std::span(sheet).subspan(4 * wide + inset), wide);
    }

    struct Frame {
        Setup setup = stock;
        Surface surface = painted;
        Look look = texels;
        bool touched = true;  // False before anything was painted.
        bool pieces = false;  // A piece a frame, while the picture runs.
        bool target = false;  // Through a render target.
        bool grown = false;   // After the scene took more materials and draws than its tables had room for.
        bool kept = false;    // Draw what the pipeline has.
        int step = 20;
    };
    void render(const Frame& f) {
        if (!f.kept)
            renew(f.setup);
        const auto show = [&](unsigned draw, bool on) { scene.nodes[scene.draws[draw].node].visible = on; };
        const bool all = f.setup == rich;
        show(board, f.surface != texture), show(print, f.surface == texture);
        show(glass, all), show(mirror, all);
        scene.updateWorld();
        policy.marked = all ? board : UINT32_MAX;
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.35f, .3f, 1));
        light.radiance = glm::vec3(2);
        light.ambient = glm::vec3(.5f);
        light.exposure = 1;
        gpu::Effects fx{.extent = 12, .indirect = 0};
        fx.reflections = all ? 1.f : 0.f;
        fx.shadows = true;
        if (all) {
            fx.ambientOcclusion.enabled = true;
            fx.outlines[0] = {.line = {1, .5f, .1f, 1}, .width = 3};
        }
        const bool temporal = f.setup == native || f.setup == scale67 || all;
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (f.target)
            pipeline->setTargets(std::span(&shape, 1));
        const int frames = f.pieces ? f.step + 1 : temporal ? 24 : 2;
        // Looked up each time, because grow() moves the materials.
        const auto look = [&]() -> glm::vec4& { return scene.materials[scene.draws[board].material].parameters; };
        for (int i = 0; i < frames; ++i) {
            const int step = f.pieces ? i : f.step;
            if (!f.kept && f.touched && f.surface == painted && (f.pieces || i == 0))
                paint(step, i == 0);
            if (f.look == filtered && i == 0)
                (void)pipeline->paint(0, {0, 0, side, side}, stark());
            if (f.grown && i == 0) {
                const render::ViewInput early{.camera = lens(), .width = width, .height = height, .cut = true};
                look() = {0, float(step), 0, 0};
                pipeline->draw(early, light, fx, policy); // The parts are on the card, and gone from the list.
                grow();
            }
            // The step in the parameters also redraws the cached shadow of a painted hole.
            look() = {f.surface == worked ? 1.f : 0.f, float(step), float(f.look), f.touched ? 0.f : 1.f};
            const render::ViewInput view{.camera = lens(), .width = width, .height = height, .time = float(i) / 60,
                                         .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0};
            if (f.target) {
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                pipeline->renderTo(0, view, light, fx, policy);
                pipeline->present(hud);
            } else
                pipeline->draw(view, light, fx, policy);
        }
    }
    static render::Perspective lens() { return {{.5f, .4f, 5.6f}, glm::normalize(glm::vec3(-.06f, -.07f, -1)), .8f, float(width) / height, .1f, 40}; }

    // Many small cards behind the wall, each with a material of its own.
    std::size_t materials = 0, draws = 0, nodes = 0;
    void grow() {
        materials = scene.materials.size(), draws = scene.draws.size(), nodes = scene.nodes.size();
        const auto model = scene.draws[wall];
        const auto material = scene.materials[model.material];
        for (int i = 0; i < 300; ++i) {
            scene.materials.push_back(material);
            scene.nodes.push_back(scene.nodes[model.node]);
            scene.nodes.back().local = glm::translate(glm::mat4(1), {0, 0, -3});
            auto next = model;
            next.node = unsigned(scene.nodes.size() - 1), next.material = unsigned(scene.materials.size() - 1);
            scene.draws.push_back(next);
        }
        scene.updateWorld();
        (void)pipeline->edit({});
    }
    void shrink() {
        scene.materials.resize(materials), scene.draws.resize(draws), scene.nodes.resize(nodes);
        scene.updateWorld();
        draws = 0;
    }

    void refuse() {
        std::string out = "[";
        const auto attempt = [&](const char* name, const char* expected, const std::function<void()>& run) {
            std::string message = "accepted";
            try {
                run();
            } catch (const std::exception& e) {
                message = e.what();
            }
            for (auto& c : message)
                if (c == '"' || c == '\\' || c == '\n')
                    c = ' ';
            out += std::string(out.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","expected":")" + expected + R"(","message":")" + message + "\"}";
        };
        pipeline.reset();
        if (draws)
            shrink();
        const auto without = [&](std::size_t kept) {
            auto q = quality(stock);
            q.hostPictures.resize(kept);
            (void)make(q);
        };
        attempt("a shader that reads pictures the pipeline has not", "Host shader painted reads hostPicture1. List 2 pictures in Quality::hostPictures, not 0", [&] { without(0); });
        attempt("one picture for a shader that reads two", "List 2 pictures in Quality::hostPictures, not 1", [&] { without(1); });
        attempt("pictures without a shader", "Quality::hostPictures requires Quality::shaders", [&] {
            auto q = quality(stock);
            q.shaders.clear();
            (void)make(q);
        });
        renew(stock);
        paint(20, true);
        const std::vector<std::uint8_t> four(16);
        attempt("a picture it has not", "picture 2 is not in Quality::hostPictures", [&] { (void)pipeline->paint(2, {0, 0, 2, 2}, four); });
        attempt("a part outside", "lies outside picture 0 of 64 by 64", [&] { (void)pipeline->paint(0, {63, 0, 2, 2}, four); });
        attempt("too few bytes", "got 16 bytes for a rectangle that takes 36", [&] { (void)pipeline->paint(0, {0, 0, 3, 3}, four); });
        attempt("rows that overlap", "stride of 1 texels is shorter", [&] { (void)pipeline->paint(1, {0, 0, 2, 2}, four, 1); });
        refusals = out + "]";
    }

    void compare(const std::string& name, const Frame& a, const std::string& other, const Frame& b, int limit) {
        for (const auto& [shot, frame] : {std::pair{name, a}, std::pair{other, b}})
            if (std::ranges::none_of(shots, [&](const Shot& s) { return s.name == shot; }))
                shots.push_back({shot, [this, frame] { render(frame); }});
        equal.push_back({name, other, std::to_string(limit)});
    }
    void makeShots() {
        // A piece and a whole picture painted in every frame, against the shader's own arithmetic.
        for (const auto& [name, setup] : {std::pair{"stock", stock}, {"four", four}, {"native", native}, {"scale67", scale67}, {"paged", paged}, {"rich", rich}}) {
            const std::string base = name;
            compare(base + "-pieces", {.setup = setup, .pieces = true}, base + "-worked", {.setup = setup, .surface = worked, .pieces = true}, 1);
        }
        // The pieces add up to the picture that is painted at once.
        compare("stock-pieces", {.setup = stock, .pieces = true}, "stock-whole", {.setup = stock}, 0);
        // Filtered between its texels as the texture of a stock surface is.
        compare("filtered", {.look = filtered}, "print", {.surface = texture}, 1);
        // A hole that moves, and its shadow on the wall.
        compare("holes", {.setup = paged, .look = holes, .pieces = true}, "holes-worked", {.setup = paged, .surface = worked, .look = holes, .pieces = true}, 1);
        compare("holes-map", {.setup = stock, .look = holes, .pieces = true}, "holes-map-worked", {.setup = stock, .surface = worked, .look = holes, .pieces = true}, 1);
        compare("target", {.setup = native, .pieces = true, .target = true}, "target-worked", {.setup = native, .surface = worked, .pieces = true, .target = true}, 1);
        compare("grown", {.setup = paged, .grown = true}, "ungrown", {.setup = paged}, 0);
        compare("untouched", {.touched = false}, "untouched-worked", {.surface = worked, .touched = false}, 0);
        // Refusals change nothing: the picture painted before them still draws.
        shots.push_back({"refused", [this] {
            refuse();
            render({.kept = true});
        }});
        equal.push_back({"refused", "stock-whole", "0"});
    }

    void draw(std::size_t shot) { shots.at(shot).draw(); }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"reads":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ']';
        text << R"(],"refusals":)" << refusals << '}';
        return text.str();
    }
};
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
// kit-check --painted-cost: what one part a frame of a 1024 x 1024 picture takes, in turns.
inline void cost(const std::filesystem::path& shaders, unsigned rounds = 3) {
    constexpr unsigned large = 1024;
    constexpr std::array<unsigned, 5> parts{0, 32, 64, 256, large};
    using Clock = std::chrono::steady_clock;
    std::vector<double> card[parts.size()], call[parts.size()], frame[parts.size()];
    const std::vector<std::uint8_t> pixels(std::size_t(large) * large * 4, 128);
    for (unsigned round = 0; round < rounds; ++round)
        for (std::size_t k = 0; k < parts.size(); ++k) {
            const auto which = (k + round) % parts.size();
            const auto part = parts[which];
            Check check(shaders, false);
            auto quality = check.quality(stock);
            quality.benchmark = true;
            quality.hostPictures = {{.width = large, .height = large}, {.width = 1, .height = 1}};
            check.pipeline = check.make(quality);
            check.scene.nodes[check.scene.draws[check.glass].node].visible = false;
            check.scene.nodes[check.scene.draws[check.mirror].node].visible = false;
            check.scene.updateWorld();
            for (unsigned i = 0; i < 300; ++i) {
                const auto start = Clock::now();
                if (part)
                    (void)check.pipeline->paint(0, {i * 37 % (large - part + 1), i * 53 % (large - part + 1), part, part}, pixels, large);
                const auto painted = Clock::now();
                check.pipeline->draw({.camera = Check::lens(), .width = width, .height = height, .time = float(i) / 60}, {}, {.extent = 12}, check.policy);
                const auto end = Clock::now();
                check.pipeline->benchmarkWait();
                if (i < 60)
                    continue;
                call[which].push_back(std::chrono::duration<double, std::milli>(painted - start).count());
                frame[which].push_back(std::chrono::duration<double, std::milli>(end - start).count());
                card[which].push_back(check.pipeline->benchmarkSample().gpuMs);
            }
        }
    const auto median = [](std::vector<double>& t) { return std::ranges::sort(t), t[t.size() / 2]; };
    std::cout << std::fixed << std::setprecision(3) << "A part of a 1024 x 1024 picture a frame. Median ms: Pipeline::paint, paint and draw on the CPU, the frame on the graphics card\n";
    for (std::size_t k = 0; k < parts.size(); ++k)
        std::cout << "  " << parts[k] << " x " << parts[k] << "  " << median(call[k]) << "  " << median(frame[k]) << "  " << median(card[k]) << "\n";
}
#endif
} // namespace paintcheck
