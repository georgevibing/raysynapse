// SPDX-License-Identifier: MIT
#pragma once
// Quality::occlusionCulling on both players: kit-check --culling (docs/culling.md). One walk through rows of walls
// with objects behind them, with and without it. Every picture must be the same byte for byte: on foot, in a fast
// turn, after a cut, after a jump that nobody announces, when a wall vanishes and when objects leap from behind it.
#include "baked.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
#include <fstream>

namespace cullcheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

struct Look {
    const char* name;
    bool runs = true, reversed = true;
    unsigned samples = 1;
    bool temporal = false, mirror = false, clusters = false, target = false, baked = false;
    bool drag = false; // The window gets larger in each of eight frames.
};
constexpr std::array looks{
    Look{.name = "plain"},
    Look{.name = "sorted", .runs = false, .reversed = false}, // Front to back, one draw for each object.
    Look{.name = "samples", .samples = 4},
    Look{.name = "temporal", .temporal = true},
    Look{.name = "mirror", .mirror = true},
    Look{.name = "clusters", .clusters = true}, // Beside models that have clusters.
    Look{.name = "target", .target = true},     // In a render target, beside a window that looks elsewhere.
    Look{.name = "baked", .baked = true},       // With light that each vertex brings along.
    Look{.name = "drag", .drag = true},
};
struct Moment {
    const char* name;
    int frame;
};
// What happens in each frame: see frame().
constexpr std::array moments{Moment{"walk", 14}, Moment{"further", 25}, Moment{"turn", 28}, Moment{"cut", 30},
                                    Moment{"jump", 31}, Moment{"open", 32}, Moment{"leap", 33}, Moment{"shut", 34}};
struct Check {
    struct Shot {
        std::string name;
        const Look* look;
        bool on;
        int from, to;
        std::string state = "null";
        int without = 0; // Frames that did not test although they should.
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders, models;
    bool debug;
    std::string canvas;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    std::vector<stage::Object> things;
    std::vector<glm::mat4> homes;
    stage::Object wall;
    stage::Model bricks;
    int drawn = 0;

    stage::Model solid(render::Geometry geometry, render::Material material) {
        render::MeshBuilder b;
        (void)b.mesh(b.geometry(std::move(geometry)), b.material(std::move(material)), glm::mat4(1));
        return place->load(b.finish(), "solid");
    }
    static glm::mat4 at(glm::vec3 p, float size = 1) { return glm::scale(glm::translate(glm::mat4(1), p), glm::vec3(size)); }
    static glm::mat4 middle() { return at({0, 1.5f, -4}); }

    void make(const Look& look, bool on) {
        pipeline = nullptr;
        place = std::make_unique<stage::Stage>();
        things.clear(), homes.clear();
        const auto paint = [](const char* name, glm::vec3 colour) { return render::Material{.name = name, .base = glm::vec4(colour, 1), .roughness = .7f}; };
        const auto floor = solid(render::box(40, .2f, 60), paint("Floor", {.45f, .45f, .42f}));
        (void)place->spawn(floor, at({0, -.1f, -18}));
        bricks = solid(render::box(7, 3, .3f), paint("Bricks", {.5f, .27f, .2f}));
        wall = place->spawn(bricks, middle());
        for (int row = 0; row < 4; ++row)
            for (int k = -2; k <= 2; ++k)
                if (row || k) // The middle one of the first row can go.
                    (void)place->spawn(bricks, at({8.2f * float(k) + 1.3f * float(row % 2), 1.5f, -4.f - 5.f * float(row)}));
        auto waving = paint("Waving", {.2f, .4f, .6f}), holes = paint("Holes", {.7f, .6f, .2f}), glossy = paint("Glossy", {.3f, .3f, .35f});
        waving.shader = 0, waving.displacement = .25f, waving.parameters = {.2f, 5, 0, .4f};
        holes.shader = 1, holes.cutoff = .5f, holes.doubleSided = true;
        glossy.roughness = .1f, glossy.metallic = 1;
        // So many triangles that a view which hides only a few of them keeps testing, in a browser too. See hidden::COST.
        std::vector<stage::Model> kinds{solid(render::sphere(.4f, 240, 180), paint("Ball", {.2f, .55f, .25f})), solid(render::sphere(.4f, 240, 180), waving),
                                        solid(render::sphere(.4f, 240, 180), holes), solid(render::sphere(.4f, 240, 180), glossy),
                                        solid(render::sphere(.4f, 8, 6), paint("Small", {.8f, .3f, .5f}))}; // Too few triangles for a test.
        if (look.clusters)
            for (const char* name : {"ring", "crown"}) {
                std::ifstream file(models / (std::string(name) + ".pack"), std::ios::binary);
                const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
                kinds.push_back(place->load(std::as_bytes(std::span(bytes)), name));
            }
        for (int i = 0; i < 260; ++i) {
            const auto kind = std::size_t(i / 5) % kinds.size(); // Neighbours of one kind draw together.
            const int row = i / 65, column = i % 65;
            auto home = at({.62f * float(column - 32), .45f + .8f * float(i % 3), -5.2f - 5.f * float(row) - .9f * float(i % 4)}, kind > 4 ? .3f : 1.f);
            if (i % 11 == 0)
                home = glm::scale(home, {-1, 1.4f, 1}); // Mirrored and stretched.
            homes.push_back(home);
            things.push_back(place->spawn(kinds[kind], home));
        }
        place->scene().instanceRuns = look.runs;
        gpu::Quality q{.sceneSamples = look.samples, .photometric = true, .reversedDepth = look.reversed, .environment = &light};
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.shaders = {"wave", "cut"};
        q.virtualGeometry = look.clusters ? 256 : 0;
        const gpu::ReflectionPlane pond{.center = {0, .002f, 0}, .halfExtent = glm::vec2(20), .maxRoughness = 1};
        if (look.mirror)
            q.screenReflections = true, q.reflectionPlanes = {&pond, 1};
        q.occlusionCulling = on;
        if (look.baked) {
            auto& scene = place->scene();
            for (const auto& v : scene.vertices)
                scene.baked.push_back(render::bakeLight(glm::abs(v.position) * glm::vec3(.3f, .1f, .2f), glm::fract(3 * v.position.y)));
            q.bakedLight = true;
        }
        if (look.temporal)
            q.temporalScale = gpu::TemporalScale::native;
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, q);
    }
    void frame(const Look& look, int i) {
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = 0;
        e.reflections = look.mirror ? 1.f : 0.f;
        e.samples = look.samples;
        if (look.mirror)
            e.screenReflections.maxRoughness = 1;
        if (i == 32)
            (void)place->remove(wall);
        if (i == 33)
            for (std::size_t k = 0; k < 40; ++k)
                (void)place->move(things[k], at({.4f * float(int(k) - 20), .5f, -2.5f}) * glm::translate(glm::mat4(1), -glm::vec3(homes[k][3])) * homes[k]);
        if (i == 34) {
            wall = place->spawn(bricks, middle());
            for (std::size_t k = 0; k < 40; ++k)
                (void)place->move(things[k], homes[k]);
        }
        place->update(1 / 60.f);
        (void)place->sync(*pipeline);
        // Sideways past the gaps, then a turn of 40 degrees a frame, then somewhere else.
        glm::vec3 eye{-3 + .22f * float(std::min(i, 25)), 1.6f, 3};
        float turned = i > 25 && i < 30 ? .7f * float(i - 25) : 0.f;
        if (i == 30)
            eye = {9, 2.2f, -11.5f}, turned = .5f;
        if (i == 31)
            eye = {-2, 1.5f, 1};
        if (i > 31)
            eye = {.3f, 1.5f, 1};
        render::ViewInput view{.camera = {eye, glm::normalize(glm::vec3(std::sin(turned), -.06f, -std::cos(turned))), .9f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = .5f + float(i) / 60,
                               .sampling = look.temporal ? render::Sampling::temporal : render::Sampling::single};
        view.cut = i == 0 || i == 30;
        if (look.drag && i > 14 && i < 24) {
            const unsigned more = i < 23 ? 16 * unsigned(i - 14) : 0;
            view.width += more, view.height += more, view.camera.aspect = float(view.width) / float(view.height);
            pipeline->resize(view.width, view.height);
        }
        if (!look.target)
            return pipeline->draw(view, l, e, place->policy());
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (i == 0) {
            pipeline->setTargets({&shape, 1});
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->setHud(hud);
        }
        pipeline->renderTo(0, view, l, e, place->policy());
        auto away = view;
        away.camera.eye = {0, 9, -30};
        away.camera.forward = glm::normalize(glm::vec3(0, -.4f, 1));
        pipeline->draw(away, l, e, place->policy());
    }

    Check(const std::filesystem::path& programs, const std::filesystem::path& folder, bool debugLayer, std::string selector = "#view")
        : shaders(programs), models(folder), debug(debugLayer), canvas(std::move(selector)) {
        for (const auto& look : looks)
            for (const bool on : {true, false}) {
                int from = 0;
                for (const auto& moment : moments) {
                    shots.push_back({std::string(look.name) + '-' + moment.name + (on ? "" : "-off"), &look, on, from, moment.frame});
                    from = moment.frame + 1;
                }
            }
    }
    // Draws one frame, as a page must so that answers of the graphics card arrive. False when the shot is done.
    bool draw(std::size_t shot) {
        auto& s = shots.at(shot);
        if (s.from == 0 && drawn == 0)
            make(*s.look, s.on);
        frame(*s.look, s.from + drawn++);
        s.without += s.on && pipeline->occlusionCulling(s.look->target ? 0 : UINT32_MAX).technique != gpu::CullingTechnique::occlusion;
        if (s.from + drawn <= s.to)
            return true;
        drawn = 0;
        const auto state = pipeline->occlusionCulling(s.look->target ? 0 : UINT32_MAX);
        std::ostringstream text;
        text << R"({"technique":")" << (state.technique == gpu::CullingTechnique::occlusion ? "occlusion" : "view") << R"(","reason":")" << state.reason
             << R"(","tested":)" << state.tested << R"(,"hidden":)" << state.hidden << R"(,"triangles":)" << state.triangles << R"(,"bytes":)" << state.bytes
             << R"(,"without":)" << s.without << R"(,"clusters":")" << (s.look->clusters ? pipeline->virtualGeometry(s.look->target ? 0 : UINT32_MAX).reason : "") << R"("})";
        s.state = text.str();
        return false;
    }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"equal":[)";
        bool more = false;
        for (const auto& s : shots)
            if (s.on)
                text << (std::exchange(more, true) ? "," : "") << "[\"" << s.name << "\",\"" << s.name << "-off\",0]";
        text << R"(],"reads":[],"patches":[],"states":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << shots[i].state;
        text << "}}";
        return text.str();
    }
};
} // namespace cullcheck
