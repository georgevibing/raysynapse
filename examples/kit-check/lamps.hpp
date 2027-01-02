// SPDX-License-Identifier: MIT
#pragma once
// The shadows of lamps in a yard at night with stands, balls and up to eight lamps.
// kit-check --lamps-cost, in a build with -DKIT_CHECK_COST=ON, times them as the three levels of the starter draw
// them. In a browser ./dev lamps does, or index.html?lamps=cost. Each stage is one renderer. Its cases take turns, so
// what else the computer does falls on all of them alike.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
#include "busy.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace lampcheck {
using namespace raysynapse;
// examples/starter/template/raster.hpp, without bounce light, bloom and the exposure meter.
enum class Level { low, medium, high };
struct Stage {
    const char* name;
    Level level;
    unsigned page;        // Quality::pageSize, which lamps and sun cascades share.
    unsigned contact = 4; // ContactShadows::lamps, where the level draws contact shadows at all.
};
inline constexpr Stage stages[]{{"Low, pages of 256", Level::low, 256},      {"Low, pages of 512", Level::low, 512},
                                {"Medium", Level::medium, 1024},      {"Medium, contact shadows of the sun alone", Level::medium, 1024, 0},
                                {"High", Level::high, 1024}};
struct Case {
    const char* name;
    unsigned lamps, shadows; // How many are lit, and how many of them have shadows.
    bool round = false;      // Lamps that shine to all sides, with six pages each.
    bool moves = false;      // A ball in the light of each lamp moves, so every page is drawn again.
};
inline constexpr Case cases[]{{"4 spots, no shadows", 4, 0},      {"4 spots, 1 with a shadow", 4, 1}, {"4 spots, 2 with shadows", 4, 2},
                              {"4 spots, all with shadows", 4, 4}, {"the same, things move", 4, 4, false, true},
                              {"8 spots, no shadows", 8, 0},       {"8 spots, all with shadows", 8, 8},
                              {"2 round lamps, no shadows", 2, 0, true}, {"2 round lamps, 1 with a shadow", 2, 1, true},
                              {"2 round lamps, both", 2, 2, true}, {"the same, things move", 2, 2, true, true}};
// The case without shadows that a case is compared with.
inline constexpr unsigned plain(unsigned index) {
    while (cases[index].shadows)
        --index;
    return index;
}

struct Yard {
    glm::uvec2 size{1920, 1080};
    render::Scene scene;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Level level = Level::low;
    unsigned contact = 4;
    std::vector<unsigned> balls; // Draws, one for each lamp.
    std::vector<glm::vec3> homes;
    float time = 0;

    static glm::vec3 lampAt(unsigned i, bool round) {
        const float x = float(i % 4) * 4.5f - 6.75f, z = i < 4 ? -2.f : -8.f;
        return {x + (round ? 2.25f : 0), round ? 2.6f : 4.f, z};
    }
    Yard() {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        const auto floor = b.material({.name = "Paving", .base = {.42f, .41f, .38f, 1}, .roughness = .9f});
        const auto wall = b.material({.name = "Wall", .base = {.5f, .36f, .28f, 1}, .roughness = .85f});
        const auto metal = b.material({.name = "Rail", .base = {.6f, .6f, .62f, 1}, .roughness = .35f, .metallic = 1});
        const auto paint = b.material({.name = "Ball", .base = {.25f, .4f, .6f, 1}, .roughness = .5f});
        (void)b.mesh(b.geometry(render::box(40, .2f, 40)), floor, at({0, -.1f, 0}));
        (void)b.mesh(b.geometry(render::box(40, 6, .4f)), wall, at({0, 3, -12}));
        const auto stand = b.geometry(render::box(.9f, 1.1f, .9f)), rail = b.geometry(render::box(.06f, 1.3f, .06f)), beam = b.geometry(render::box(3.6f, .08f, .08f));
        const auto ball = b.geometry(render::sphere(.32f, 64, 32)); // 4,096 triangles, as a prop of a game.
        for (unsigned i = 0; i < 8; ++i) {
            const auto foot = lampAt(i, false) * glm::vec3(1, 0, 1);
            (void)b.mesh(stand, wall, at(foot + glm::vec3(-1.1f, .55f, -.7f)) * glm::rotate(glm::mat4(1), .4f * float(i), {0, 1, 0}));
            for (int k = 0; k < 8; ++k)
                (void)b.mesh(rail, metal, at(foot + glm::vec3(-1.75f + .5f * float(k), .65f, .9f)));
            (void)b.mesh(beam, metal, at(foot + glm::vec3(0, 1.3f, .9f)));
            for (int k = 0; k < 4; ++k)
                (void)b.mesh(ball, paint, at(foot + glm::vec3(.5f + .45f * float(k % 2), .32f + .6f * float(k / 2), -.5f)));
            homes.push_back(foot + glm::vec3(1.4f, .9f, .2f));
            balls.push_back(unsigned(b.mesh(ball, paint, at(homes.back())).index()));
        }
        scene = b.finish();
    }
    void open(const std::filesystem::path& shaders, unsigned stage, bool timed) {
        const auto& s = stages[stage];
        level = s.level, contact = s.contact;
        pipeline.reset(); // One for each window.
        const bool low = level == Level::low;
        gpu::Quality q{.shadowResolution = low ? 512u : 1024u, .photometric = true};
        q.outputPass = true;
        q.temporalScale = low ? gpu::TemporalScale::off : gpu::TemporalScale::native;
        q.temporalHistory = level == Level::medium ? gpu::TemporalHistory::output : gpu::TemporalHistory::automatic;
        q.sunCascades = low ? 0 : level == Level::medium ? 3 : 4;
        q.sunDistance = low ? 0.f : level == Level::medium ? 40.f : 80.f;
        q.contactShadows = !low;
        q.pageSize = s.page;
        q.sunPoolMiB = level == Level::high ? render::shadows::SUN_POOL_MIB : 0;
        q.shadowPages = std::min(q.sunCascades + 12, render::shadows::capacity(s.page));
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        q.benchmark = timed;
#else
        (void)timed;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(scene, gpu::Config{.width = size.x, .height = size.y, .shaderDirectory = shaders, .repeatable = true}, q);
        time = 0;
    }
    // False where the renderer has too few pages for a case.
    [[nodiscard]] static bool fits(unsigned stage, unsigned which) {
        const auto& s = stages[stage];
        const unsigned sun = s.level == Level::low ? 0 : s.level == Level::medium ? 3 : 4, of = cases[which].round ? 6 : 1;
        return sun + of * cases[which].shadows <= std::min(sun + 12, render::shadows::capacity(s.page));
    }
    void setLamps(const Case& c) {
        std::vector<render::lights::Light> lamps(c.lamps);
        for (unsigned i = 0; i < c.lamps; ++i) {
            auto& l = lamps[i];
            l.position = lampAt(i, c.round);
            l.range = 11;
            l.intensity = glm::vec3(38, 30, 20);
            l.radius = .05f;
            l.direction = glm::normalize(glm::vec3(.12f, -1, .1f));
            if (!c.round)
                l.outer = 1.f, l.inner = .7f;
        }
        render::shadows::Options shadows;
        if (level != Level::low)
            shadows = render::shadows::Options::sun(level == Level::medium ? 3 : 4, level == Level::medium ? 40.f : 80.f);
        shadows.divisions = 1;
        // First without shadows. Those of the case before could need more pages with the new lamps than there are.
        pipeline->setShadowPages(shadows);
        pipeline->setLights(lamps);
        for (unsigned i = 0; i < c.shadows; ++i)
            shadows.lights.push_back(i);
        pipeline->setShadowPages(shadows);
    }
    void draw(unsigned which, bool first) {
        const auto& c = cases[which];
        if (first)
            setLamps(c);
        for (unsigned i = 0; i < balls.size(); ++i)
            lift(i, c.moves ? .25f * std::sin(6 * time + float(i)) : 0.f);
        show(.06f * std::sin(.8f * time), level == Level::low ? render::Sampling::single : render::Sampling::temporal);
        time += 1.f / 60;
    }
    void lift(unsigned ball, float up) {
        auto& node = scene.nodes[scene.draws[balls[ball]].node];
        node.local = node.world = glm::translate(glm::mat4(1), homes[ball] + glm::vec3(0, up, 0));
    }
    void show(float turn, render::Sampling sampling) {
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.4f, .8f, .3f));
        light.radiance = glm::vec3(.05f, .06f, .09f); // The moon.
        light.ambient = glm::vec3(.02f, .025f, .035f);
        light.clear = {.004f, .006f, .012f, 1};
        gpu::Effects e{.extent = 20, .indirect = 0, .reflections = 0, .samples = 1};
        e.contactShadows.enabled = level != Level::low;
        e.contactShadows.lamps = contact;
        const render::ViewInput view{.camera = {{0, 1.7f, 7}, glm::normalize(glm::vec3(turn, -.09f, -1)), .9f, float(size.x) / size.y, .1f, 100},
                               .width = size.x, .height = size.y, .time = time, .sampling = sampling};
        pipeline->draw(view, light, e);
    }
};

// What the page asks for. Cases that a stage has too few pages for are left out.
inline std::string plan() {
    std::string out = "{\"stages\":[";
    for (unsigned s = 0; s < std::size(stages); ++s) {
        out += std::string(s ? "," : "") + "{\"name\":\"" + stages[s].name + "\",\"cases\":[";
        bool any = false;
        for (unsigned c = 0; c < std::size(cases); ++c)
            if (Yard::fits(s, c))
                out += (std::exchange(any, true) ? "," : "") + std::to_string(c);
        out += "]}";
    }
    out += "],\"cases\":[";
    for (unsigned c = 0; c < std::size(cases); ++c)
        out += std::string(c ? "," : "") + "{\"name\":\"" + cases[c].name + "\",\"plain\":" + std::to_string(plain(c)) + "}";
    return out + "]}";
}
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
// Milliseconds of the graphics card, the middle of many frames: the whole frame, then what it takes more than the
// same lamps without shadows, and of that the drawing of the pages.
inline void cost(const std::filesystem::path& shaders) {
    Yard yard;
    costcheck::Busy busy;
    const auto middle = [](std::vector<double>& v) {
        std::ranges::sort(v);
        return v[v.size() / 2];
    };
    std::cout << std::fixed << std::setprecision(3);
    for (unsigned s = 0; s < std::size(stages); ++s) {
        yard.open(shaders, s, true);
        std::cout << stages[s].name << ", " << yard.pipeline->adapter() << "\n  frame, all shadows, drawing them\n";
        std::vector<double> frames[std::size(cases)], pages[std::size(cases)];
        for (int round = 0; round < 5; ++round) // The first round compiles and does not count.
            for (unsigned c = 0; c < std::size(cases); ++c)
                for (int i = 0; yard.fits(s, c) && i < 40; ++i) {
                    yard.draw(c, i == 0);
                    yard.pipeline->benchmarkWait();
                    if (round && i >= 10) {
                        const auto sample = yard.pipeline->benchmarkSample();
                        frames[c].push_back(sample.gpuMs), pages[c].push_back(sample.lightMs);
                    }
                    busy();
                }
        double times[std::size(cases)][2]{};
        for (unsigned c = 0; c < std::size(cases); ++c)
            if (!frames[c].empty()) {
                times[c][0] = middle(frames[c]), times[c][1] = middle(pages[c]);
                const auto* base = times[plain(c)];
                std::cout << "  " << times[c][0] << "  " << times[c][0] - base[0] << "  " << times[c][1] - base[1] << "  " << cases[c].name << std::endl;
            }
    }
}
#endif
} // namespace lampcheck
