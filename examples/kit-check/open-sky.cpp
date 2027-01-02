// SPDX-License-Identifier: MIT
// The open sky with everything else that a view can have, on both players (docs/open-sky.md). A shot is a line of
// settings, such as `noon | sun=50 visibility=20 frames=12`, and open-sky.mjs holds those that it measures.
//   kit-check-open-sky <new folder> <file of shots> [--debug] [--software]
// It also builds with an engine that has no open sky yet. `node open-sky.mjs --off` compares the two.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#if __has_include(<raysynapse/render/open-sky.hpp>)
#define KIT_CHECK_OPEN_SKY 1
#include <raysynapse/render/lightning.hpp>
#endif
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include "land.hpp"
#ifdef KIT_CHECK_OPEN_SKY
#include <raysynapse/render/weather-sky.hpp>
#include <raysynapse/stage/stage.hpp>
#include "../starter/template/skies.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef _WIN32
void watchFaults(); // In faults.cpp.
#endif

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;

// A pass of the game that throws over its frame, for `lost=24`.
struct LosingPass final : gpu::LastPass {
    enum class Lost { yes };
    void draw(const Frame&) override { throw Lost::yes; }
};

struct Settings {
    std::map<std::string, float> values;
    explicit Settings(const std::string& line = {}) {
        std::istringstream in(line);
        for (std::string word; in >> word;) {
            const auto at = word.find('=');
            const auto name = word.substr(0, at);
            float value = 1;
            if (at != std::string::npos)
                value = std::stof(word.substr(at + 1));
            values[name] = value;
        }
    }
    [[nodiscard]] float operator()(const char* name, float otherwise = 0) const {
        const auto at = values.find(name);
        return at == values.end() ? otherwise : at->second;
    }
    [[nodiscard]] bool has(const char* name) const { return values.contains(name); }
};

// What the pipeline is built with. Everything else changes from frame to frame.
constexpr std::array reserved{"width", "height", "samples", "reversed", "scale", "fog", "volumes", "ao", "contact", "probes", "mirrors", "planes",
                              "lobes", "cutouts", "joint", "motion", "patches", "cascades", "output", "baked", "nosky", "plain", "rare", "alternate", "pages", "targets", "outlines", "yard", "panes", "rooms", "cloth", "seeing", "mountains", "wires", "weather", "card", "rays", "second",
                              "knobs", "clusters", "track"};

struct Check {
    fs::path shaders, models;
    bool debug = false, software = false, trace = false, landed = false;
    float card = 0, panes = 0;
    render::Scene scene;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    gpu::ReflectionPlane floor{{0, .06f, 6}, {0, 1, 0}, {1, 0, 0}, {5, 5}, .5f};
    std::unique_ptr<gpu::Pipeline> pipeline;
#ifdef KIT_CHECK_OPEN_SKY
    std::unique_ptr<stage::Stage> place; // With `knobs`, which come from a file.
#endif
    std::string made;
    unsigned width = 960, height = 540;
    std::string said;
    // `targets=1`: two views beside the window, drawn before it, and the HUD lays them over its left half. The first is half as wide
    // as the window and stands in the same place, so it shows the middle half of the same picture, a quarter further to the left. The
    // second has a quarter of the width, less than the 256 pixels that clouds of its own need, and looks from elsewhere. `hud=0`:
    // nobody sees them. `show=1`: the window looks as the second one does.
    std::array<gpu::RenderTarget, 2> beside{};

    bool yard = false, rooms = false, cloth = false, seeing = false, wired = false;

    explicit Check(fs::path programs, fs::path packs, bool debugLayer = false, bool processor = false, bool traced = false)
        : shaders(std::move(programs)), models(std::move(packs)), debug(debugLayer), software(processor), trace(traced) { build(); }
    void forget() { pipeline.reset(), made.clear(); }

    void build() {
        render::MeshBuilder b;
        const auto at = [](glm::vec3 p, glm::vec3 s = glm::vec3(1)) { return glm::scale(glm::translate(glm::mat4(1), p), s); };
        const auto ground = b.material({.name = "Ground", .base = {.18f, .18f, .18f, 1}, .roughness = 1});
        const auto white = b.material({.name = "White", .base = {.8f, .8f, .8f, 1}, .roughness = 1});
        const auto mirror = b.material({.name = "Mirror", .base = {1, 1, 1, 1}, .roughness = .02f, .metallic = 1});
        const auto metal = b.material({.name = "Metal", .base = {.9f, .9f, .9f, 1}, .roughness = .45f, .metallic = 1});
        const auto dark = b.material({.name = "Forest", .base = {.03f, .035f, .025f, 1}, .roughness = 1});
        const auto snow = b.material({.name = "Snow", .base = {.85f, .87f, .9f, 1}, .roughness = 1});
        const auto wet = b.material({.name = "Water", .base = {.02f, .03f, .035f, 1}, .roughness = .03f});
        const auto pane = b.material({.name = "Pane", .base = {.2f, .6f, .3f, .4f}, .roughness = .6f});
        render::Material clear{.name = "Glass", .base = {1, 1, 1, 1}, .roughness = .05f};
        if (cloth) // The same program without what lies behind it.
            clear.base = {.5f, .2f, .2f, 1}, clear.roughness = .8f, clear.lobes.sheenColour = glm::vec3(.5f), clear.lobes.sheenRoughness = .5f;
        else
            clear.lobes.transmission = 1;
        const auto glass = b.material(clear);
        // Round enough that no edge shows, with an even number of rings, so that one runs around the middle.
        const auto ball = b.geometry(render::sphere(1, 96, 48));
        const auto flat = b.geometry(render::plane(1, 1));
        const auto cube = b.geometry(render::box(1, 1, 1));
        const auto peak = b.geometry(render::cone(1, 1, 7));
        const auto lying = glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0});
        if (landed) { // `mountains=1`: mountains around a lake instead of the balls on a plain.
            const auto soil = b.material({.name = "Land", .roughness = 1});
            (void)b.mesh(land::ground(), soil);
            (void)b.mesh(land::spruces(), soil);
            (void)b.mesh(flat, wet, at({0, land::lake, 0}, {3e4f, 1, 3e4f}) * lying);
            if (card != 0) // `card=44.4`: a lying grey card at that height, to see where metering puts it.
                (void)b.mesh(flat, ground, at({0, card, 6.6f}, {.7f, 1, .9f}) * lying);
            scene = b.finish();
            return;
        }
        if (yard) { // Land, a wall and a ceiling of one white, and a mirror on the land. A narrow tower keeps the sun off the middle.
            const auto even = b.material({.name = "Even", .base = {.8f, .8f, .8f, 1}, .roughness = 1});
            // In pieces of 6 km. The software card of Windows gives the wrong depth to a sheet of 400 km, and rays that start there find no light.
            (void)b.mesh(b.geometry(render::plane(1, 1, 64, 64)), even, at({0, 0, 0}, {4e5f, 1, 4e5f}) * lying);
            (void)b.mesh(cube, dark, at(12.f * toward(0, 40) + glm::vec3(0, 20, 0), {1, 40, 1}));
            (void)b.mesh(cube, even, at({40, 2, 0}, {8, 4, .2f}));
            (void)b.mesh(cube, even, at({-40, 3, 0}, {6, .2f, 6}));
            (void)b.mesh(flat, mirror, at({0, .02f, 40}, {12, 1, 12}) * lying);
            // `panes=1`: three plates, each farther away. `panes=2`: the same ones, but they blend, with nothing to see through.
            // `panes=3`: the left half of each is solid and the right one blends.
            if (panes != 0) {
                const auto plate = [&](bool blend) { return b.material({.name = blend ? "Pane" : "Plate", .base = {.8f, .8f, .8f, 1}, .roughness = 1, .blend = blend}); };
                const auto left = plate(panes == 2), right = panes == 3 ? plate(true) : left;
                for (const auto& [side, away] : {std::pair(-.4f, 400.f), std::pair(0.f, 1500.f), std::pair(.4f, 5000.f)})
                    for (const float half : {-1.f, 1.f})
                        (void)b.mesh(flat, half < 0 ? left : right,
                                     at({300 + (side + .0625f * half) * away, 60 + .1f * away, 300 - away}, {.125f * away, .15f * away, 1}));
            }
            if (rooms) { // A room with a window that faces away from the sun, and a roof on posts.
                const glm::vec3 room{-40, 0, -40}, posts{40, 0, -40};
                const auto wall = [&](glm::vec3 p, glm::vec3 s) { (void)b.mesh(cube, even, at(room + p, s)); };
                wall({0, 1.4f, -2.1f}, {4.4f, 2.8f, .2f}), wall({-2.1f, 1.4f, 0}, {.2f, 2.8f, 4}), wall({2.1f, 1.4f, 0}, {.2f, 2.8f, 4});
                wall({0, 2.9f, 0}, {4.4f, .2f, 4.4f});
                wall({0, .45f, 2.1f}, {4.4f, .9f, .2f}), wall({0, 2.5f, 2.1f}, {4.4f, .6f, .2f});
                wall({-1.5f, 1.55f, 2.1f}, {1.4f, 1.3f, .2f}), wall({1.5f, 1.55f, 2.1f}, {1.4f, 1.3f, .2f});
                (void)b.mesh(cube, even, at(posts + glm::vec3(0, 3, 0), {6, .2f, 6}));
                for (const float x : {-2.8f, 2.8f})
                    for (const float z : {-2.8f, 2.8f})
                        (void)b.mesh(cube, even, at(posts + glm::vec3(x, 1.45f, z), {.2f, 2.9f, .2f}));
            }
            scene = b.finish();
            return;
        }
        (void)b.mesh(flat, ground, at({0, 0, 0}, {4e5f, 1, 4e5f}) * lying);
        (void)b.mesh(ball, white, at({-3.3f, 1, 0}));
        (void)b.mesh(ball, mirror, at({-1.1f, 1, 0}));
        (void)b.mesh(ball, metal, at({1.1f, 1, 0}));
        (void)b.mesh(ball, glass, at({3.3f, 1, 0}));
        (void)b.mesh(flat, wet, at({0, .06f, 6}, {10, 1, 10}) * lying);
        (void)b.mesh(flat, pane, at({5.6f, 1, 0}, {1.6f, 2, 1}));
        // Dark and bright hills side by side, each pair farther away and further to the right.
        float away = 120;
        for (int i = 0; i < 7; ++i, away *= 2.5f) {
            const float side = away * (-.62f + .19f * float(i));
            (void)b.mesh(peak, dark, at({side - .045f * away, .05f * away, -away}, {.05f * away, .1f * away, .05f * away}));
            (void)b.mesh(peak, snow, at({side + .045f * away, .05f * away, -away}, {.05f * away, .1f * away, .05f * away}));
        }
        if (seeing) { // A sheet that shows what is behind it, so nothing of it may be seen, and a pool.
            render::Material sheet{.name = "Sheet", .base = {1, 1, 1, 1}, .roughness = 1};
            sheet.doubleSided = true, sheet.shader = 0;
            auto pool = sheet;
            pool.name = "Pool", pool.parameters = {9, 0, 0, 0};
            (void)b.mesh(flat, b.material(sheet), at({0, 3, 3}, {7, 5, 1}));
            (void)b.mesh(flat, b.material(pool), at({6, .5f, 4}, {4, 1, 4}) * lying);
        }
        if (wired) { // Wires thinner than a pixel before the sky, a pane and a ball of glass.
            for (int i = 0; i < 5; ++i)
                (void)b.mesh(cube, dark, at({0, 7.f + .8f * float(i), -12}, {24, .012f, .012f}) * glm::rotate(glm::mat4(1), .002f * float(i * i), {0, 0, 1}));
            for (int i = 0; i < 4; ++i)
                (void)b.mesh(cube, white, at({-6.f + 4.f * float(i), 9, -12}, {.012f, 8, .012f}));
            (void)b.mesh(flat, pane, at({-3, 9, -11}, {4, 4, 1}));
            (void)b.mesh(ball, glass, at({4, 9, -11}, glm::vec3(1.6f)));
        }
        // A wall and a roof, for shade that only the sky lights.
        (void)b.mesh(cube, white, at({-9, 1.5f, -2}, {.2f, 3, 6}));
        (void)b.mesh(cube, white, at({-7.5f, 3, -2}, {3, .2f, 6}));
        scene = b.finish();
    }

    void prepare(const Settings& s) {
        std::string wanted;
        for (const auto* name : reserved)
            wanted += s.has(name) ? std::string(name) + "=" + std::to_string(s(name)) + " " : "";
        if (pipeline && wanted == made)
            return;
        pipeline.reset(); // One pipeline per window.
        if (yard != (s("yard") != 0) || rooms != (s("rooms") != 0) || cloth != (s("cloth") != 0) || seeing != (s("seeing") != 0) || landed != (s("mountains") != 0) || wired != (s("wires") != 0) || card != s("card") || panes != s("panes")) {
            yard = s("yard") != 0, rooms = s("rooms") != 0, cloth = s("cloth") != 0, seeing = s("seeing") != 0, landed = s("mountains") != 0, wired = s("wires") != 0, card = s("card"), panes = s("panes");
            build();
        }
        width = unsigned(s("width", 960)), height = unsigned(s("height", 540));
        gpu::Quality q{.photometric = true};
#ifdef KIT_CHECK_OPEN_SKY
        q.openSky = !s("nosky");
#endif
        q.sceneSamples = unsigned(s("samples", 1));
        q.reversedDepth = s("reversed");
        q.lobes = s("lobes", 1) != 0;
        if (s("scale"))
            q.temporalScale = s("scale") < 60 ? gpu::TemporalScale::percent50 : s("scale") < 100 ? gpu::TemporalScale::percent67 : gpu::TemporalScale::native;
        q.fogTile = s("fog") ? 16 : 0;
        q.volumes = s("volumes") ? 1 : 0;
        q.ambientOcclusion = s("ao");
        q.contactShadows = s("contact");
        q.diffuseGrid = s("probes");
        q.rayShadows = s("rays");
        q.screenReflections = s("mirrors") || s("planes");
        if (s("planes"))
            q.reflectionPlanes = {&floor, 1};
        q.outputPass = s("output") || s("weather") || s("film");
        q.bloomPyramid = s("film") != 0;
#ifdef KIT_CHECK_OPEN_SKY
        q.weather = s("weather");
        place.reset();
        if (const int knobs = int(s("knobs")); knobs > 0) { // `knobs=24`: a knobbly ball of 16,000 triangles in rows of eight, one above the other, behind the scene.
            std::ifstream file(models / "knob.pack", std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            place = std::make_unique<stage::Stage>();
            (void)place->spawn(place->load(render::Scene(scene), "Scene"));
            const auto knob = place->load(std::as_bytes(std::span(bytes)), "Knob");
            for (int i = 0; i < knobs; ++i)
                (void)place->spawn(knob, glm::rotate(glm::translate(glm::mat4(1), {-9 + 2.6f * float(i % 8), 1 + 2.2f * float(i / 8), -5}), float(i), {0, 1, 0}));
            q.virtualGeometry = s("clusters", 1) ? 256 : 0, q.occlusionCulling = true;
            gpu::clusters::Second::skipped = 0;
        }
#endif
        if (s("cascades", 3))
            q.sunCascades = unsigned(s("cascades", 3)), q.sunDistance = landed ? 900.f : 60.f, q.pageSize = 1024;
        if (s("baked"))
            q.environment = &light;
        if (seeing)
            q.shaders = {"behind"};
        q.sampleCutouts = s("cutouts");
        q.jointFiltering = s("joint");
        q.differentialMotion = s("motion");
        q.indirectSurfaces = s("patches");
        if (s("alternate"))
            q.alternateRaster = gpu::RasterProfile{q.sceneSamples == 4 ? 1u : 4u, q.shadowResolution};
        gpu::Config config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = "#view", .debug = debug, .debugShaders = trace, .softwareAdapter = software, .repeatable = true};
        config.trackMemory = s("track") != 0;
#ifdef KIT_CHECK_OPEN_SKY
        auto& all = place ? place->scene() : scene;
#else
        auto& all = scene;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(all, config, q);
        if (s("alternate"))
            (void)pipeline->selectRaster(*q.alternateRaster);
        if (s("second")) // A second view from above, with its own tier. It shows nowhere.
            pipeline->setTargets(std::array{gpu::RenderTarget{320, 180}});
        if (s("targets"))
            pipeline->setTargets(beside = {{{.width = width / 2, .height = height}, {.width = width / 4, .height = height * 2 / 3}}});
        if (s("patches")) {
            const std::array patches{gpu::IndirectSurface{{-8.9f, 1.5f, -2}, {0, 0, 3}, {0, 1.5f, 0}, glm::vec3(.8f)},
                                     gpu::IndirectSurface{{-6, 0, -2}, {3, 0, 0}, {0, 0, -3}, glm::vec3(.18f)}};
            const std::array land{gpu::IndirectSurface{{-40, 0, -34.8f}, {3, 0, 0}, {0, 0, -3}, glm::vec3(.8f)}, // Before the window, and under the roof.
                                  gpu::IndirectSurface{{40, 0, -40}, {3, 0, 0}, {0, 0, -3}, glm::vec3(.8f)}};
            pipeline->setIndirectSurfaces(rooms ? land : patches);
        }
        made = wanted;
    }

    static glm::vec3 toward(float height, float azimuth) {
        const float up = glm::radians(height), around = glm::radians(azimuth);
        return {std::cos(up) * std::sin(around), std::sin(up), -std::cos(up) * std::cos(around)};
    }

    // One frame. `k` counts those of the shot. Settings with `-step` move by that much each frame.
    void draw(const Settings& s, int k) {
        prepare(s);
        // `turn=3 turn-at=5 turn-back=8 to-width=800 to-height=300`: the window gets another size in the fifth frame, its own again
        // three frames later, and so on, three times in all.
        const int turns = k < int(s("turn-at")) ? 0 : std::min(int(s("turn")), (k - int(s("turn-at"))) / int(s("turn-back", 8)) + 1);
        const unsigned wide = unsigned(turns & 1 ? s("to-width") : s("width", 960)), tall = unsigned(turns & 1 ? s("to-height") : s("height", 540));
        if (wide != width || tall != height)
            pipeline->resize(width = wide, height = tall);
        const auto now = [&](const char* name, float otherwise = 0) { return s(name, otherwise) + float(k) * s((std::string(name) + "-step").c_str()); };
        gpu::Lighting l;
        l.ambient = glm::vec3(s("ambient"));
        l.clear = {0, 0, 0, 1};
        l.exposure = std::exp2(now("ev", -1.5f));
        l.direction = toward(40, 30);
        gpu::Effects e;
        e.indirect = e.bounceRadius = 0;
        e.extent = 60;
        e.continuousLighting = s("smooth");
        e.environmentScale = s("env", 1);
#ifdef KIT_CHECK_OPEN_SKY
        auto& sky = e.openSky;
        if (!s("nosky")) {
            sky.tier = render::SkyTier(int(s("tier", 2)));
            sky.sun = toward(now("sun", 35), now("azimuth", 40));
            sky.moon = toward(now("moon", -30), now("moon-azimuth", 200));
            sky.sunlight = s("sunlight", 4);
            sky.moonlight = s("moonlight", 1);
            auto& low = sky.clouds;
            low.cover = now("clouds"), low.heaps = now("heaps", low.heaps), low.height = now("cloud-height", low.height);
            low.thickness = now("cloud-depth", low.thickness), low.density = now("cloud-density", low.density);
            low.size = now("cloud-size", low.size), low.groups = now("groups", low.groups), low.streets = now("streets", low.streets);
            low.rain = now("cloud-rain"), low.seed = unsigned(s("seed", 7));
            if (s("storm"))
                low.storms[0] = {.x = now("storm-x", 0), .z = now("storm-z", -20000), .radius = now("storm", 0), .age = now("storm-age", .5f), .anvil = s("storm-anvil", 40000), .rain = s("storm-rain", 40), .flashes = s("flashes")};
            if (const int from = int(s("joins")); from > 0 && k >= from) // Another storm comes in frame `joins`.
                low.storms[1] = {.x = s("joins-x", 14000), .z = s("joins-z", -24000), .radius = 4000, .age = .5f};
            auto& bolt = sky.lightning;
            bolt.bolts = s("bolts", bolt.bolts), bolt.crawlers = s("crawlers", bolt.crawlers), bolt.forks = s("forks", bolt.forks);
            bolt.strength = s("strength", bolt.strength), bolt.ground = s("flash-ground", bolt.ground);
            auto& high = sky.highClouds;
            high.cirrus = now("cirrus"), high.ripples = now("ripples"), high.veil = now("veil"), high.crystals = now("crystals", high.crystals);
            sky.air.visibility = now("visibility", sky.air.visibility / 1000) * 1000;
            sky.air.density = s("density", 1);
            if (s.has("land"))
                sky.air.ground = glm::vec3(s("land"));
            sky.air.ozone = s("ozone", 1);
            sky.air.highDust = s("dust", 1);
            sky.time = now("time");
            const auto flash = [&] { // So many seconds after lightning number `flash-number` began.
                if (const auto all = render::flashes(render::skyStorm(sky, 0), 0, 3600); s.has("flash") && !all.empty())
                    sky.time = all[std::min(all.size() - 1, std::size_t(s("flash-number")))].start + now("flash");
            };
            flash();
            sky.driftX = double(s("wind")) * sky.time + now("drift");
            sky.stars = s("stars", 1);
            sky.starTurn = now("star-turn");
            sky.pole = toward(s("pole", 45), s("pole-azimuth"));
            const auto color = [&](const std::string& name) { return glm::vec3(now((name + "-red").c_str(), 1), now((name + "-green").c_str(), 1), now((name + "-blue").c_str(), 1)); };
            sky.moonColor = color("moon");
            auto& look = sky.look;
            look.saturation = now("saturation", 1), look.dusk = now("dusk", 1), look.horizonGlow = now("horizon", 1);
            look.nightColor = color("night"), look.nightVision = now("vision"), look.nightLight = now("night-light", 1);
            look.galaxy = now("galaxy", 1), look.twinkle = now("twinkle", 1);
            look.airTint = color("air"), look.airReach = now("reach", 1);
            look.cloudColor = color("lit"), look.cloudShade = color("shade"), look.cloudContrast = now("contrast", 1), look.silver = now("silver", 1);
            look.halo = now("halo", 1), look.rainbow = now("rainbow", 1);
            if (s.has("cover-to")) { // `clouds=.4 cover-to=.7 blend=.5`: the same sky with more clouds, as a game blends them.
                auto then = sky;
                then.clouds.cover = s("cover-to");
                sky = render::blend(sky, then, std::min(1.f, now("blend")));
            }
            // `preset=2 to=7 blend=.5`: skies of the starter, counted from 1, metered and set as they ask.
            if (const auto from = std::size_t(s("preset")); from > 0) {
                auto state = skies::all.at(from - 1).make();
                if (const auto to = std::size_t(s("to")); to > 0)
                    state = skies::blend(state, skies::all.at(to - 1).make(), std::min(1.f, now("blend")));
                // `try-cover=.6`: another number for one field, to look for a better one without a build.
                const auto with = [&](const char* name, float& value) {
                    if (s.has(name))
                        value = s(name);
                };
                auto& c = state.sky.clouds;
                with("try-cover", c.cover), with("try-heaps", c.heaps), with("try-height", c.height), with("try-thickness", c.thickness), with("try-size", c.size);
                with("try-groups", c.groups), with("try-ragged", c.ragged), with("try-cloud-rain", c.rain), with("try-visibility", state.sky.air.visibility);
                with("try-contrast", state.sky.look.cloudContrast), with("try-stops", state.stops);
                with("try-silver", state.sky.look.silver), with("try-halo", state.sky.look.halo), with("try-rainbow", state.sky.look.rainbow);
                if (s.has("try-shade"))
                    state.sky.look.cloudShade = glm::vec3(s("try-shade"));
                auto& w = state.weather;
                with("try-rain", w.precipitation), with("try-dust", w.dust), with("try-fog", w.fog), with("try-far", w.visibility), with("try-humidity", w.humidity);
                if (s.has("try-sun"))
                    state.sky.sun = toward(s("try-sun"), s("try-azimuth"));
                if (s.has("try-storm"))
                    c.storms[0] = {.x = s("try-storm-x"), .z = s("try-storm-z", -14000), .radius = s("try-storm"), .age = s("try-storm-age", .5f), .anvil = s("try-anvil", 40000), .rain = s("try-storm-rain", 60), .flashes = 8};
                if (s.has("try-wind-x")) // The clouds take it from the weather, as in the starter.
                    w.wind = {s("try-wind-x"), s("try-wind-z")}, c.wind = render::SkyClouds{}.wind, state = skies::finished(state);
                e.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1};
                skies::show(state, e, sky.tier, s("time") + double(k) / 60);
                e.exposure.compensation += s("more"), e.exposure.minimum += s("darker");
                flash();
                if (s.has("pole-azimuth"))
                    e.openSky.pole = toward(s("pole", 45), s("pole-azimuth"));
                if (s("dry")) // No puddles or snow on the grey card.
                    e.groundWater = {};
            }
            // The look of stars, milky way and sun, also over a sky of the starter.
            auto& night = e.openSky.look;
            const auto over = [&](const char* name, float& value) { value = now(name, value); };
            over("stars-turn", e.openSky.starTurn), over("stars-light", e.openSky.stars), over("shooting", e.openSky.shootingStars);
            over("galaxy-light", night.galaxy), over("night-glow", night.nightLight), over("faint-stars", night.faintStars), over("star-size", night.starSize);
            over("star-glow", night.starGlow), over("star-color", night.starColor), over("galaxy-contrast", night.galaxyContrast), over("nebulae", night.nebulae);
            over("galaxy-red", night.galaxyColor.x), over("galaxy-green", night.galaxyColor.y), over("galaxy-blue", night.galaxyColor.z);
            over("haze-size", e.openSky.air.hazeSize), over("aureole", night.aureole), over("sun-edge", night.sunEdge), over("eyes", night.nightVision);
        }
#endif
        // `fog-from=3 rain-from=5`: they come in those frames, so what the camera reads of the air grows in play.
        if (s("fog") && k >= int(s("fog-from")))
            e.fog.extinction = s("fog-density", .02f), e.fog.distance = s("fog-distance", 80);
#ifdef KIT_CHECK_OPEN_SKY
        if (s("rain") && k >= int(s("rain-from"))) {
            e.weather = {.temperature = 12, .humidity = .9f, .precipitation = s("rain"), .wind = {2, 1}, .seconds = 20 + double(k) / 60};
            e.groundWater = {.wetness = s("wet", 1), .puddles = s("puddles", .4f)};
            if (s("closed", 1)) // `closed=0`: the clouds stay as the shot has them.
                e.openSky = render::weatherSky(e.openSky, e.weather, e.groundWater);
        }
#endif
        if (s("ao")) { // `ao=2`: with rays.
            e.ambientOcclusion.enabled = true;
            if (s("ao") > 1)
                e.ambientOcclusion.quality = gpu::OcclusionQuality::traced;
        }
        if (s("contact"))
            e.contactShadows.enabled = true;
        e.rayShadows.enabled = s("rays"); // Of the sun, where the card traces rays.
        if (s("probes")) // `probes=2`: the grid on surfaces instead, 3: with ray tracing where the card has it.
            e.diffuseLight = s("probes") > 2 ? gpu::DiffuseLight::enhanced : s("probes") > 1 ? gpu::DiffuseLight::shared : gpu::DiffuseLight::probes, e.indirect = 1;
        if (s("bounce")) // `bounce=8`: from the map of the sun out to 8 m, or from the land under the roof with patches=1.
            e.bounceRadius = s("bounce"), e.indirect = 1;
        if (s("mirrors") || s("planes"))
            e.reflections = 1;
        if (s("auto"))
            e.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
        e.finish.bloom = s("bloom");
        if (s("film")) // `film=1`: the finish of the starter, so that a sky looks as in a new game.
            e.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = .06f, .bloomFilter = gpu::BloomFilter::pyramid};
        e.finish.debug = int(s("debug"));
        if (s.has("channel")) {
            e.measurement = gpu::Measurement::exposed;
            e.channel = unsigned(s("channel"));
        }
        const bool elsewhere = s("show") != 0;
        const glm::vec3 stand(now("x"), now("y", 1.7f), now("z", 9)), other = stand + glm::vec3(9, 2.3f, 2), eye = elsewhere ? other : stand;
        const float yaw = elsewhere ? -35.f : now("yaw"), pitch = elsewhere ? -4.f : now("pitch");
        render::Perspective camera{eye, toward(pitch, yaw), glm::radians(s("fov", 55)), float(width) / float(height), s("near", .1f), s("far", 1e5f)};
        if (std::abs(pitch) > 80)
            camera.up = glm::normalize(toward(std::abs(pitch) - 90, yaw) * (pitch > 0 ? -1.f : 1.f));
        camera.orthoHeight = s("ortho");
        const render::ViewInput view{.camera = camera, .width = width, .height = height, .time = float(k) / 60,
                                     .sampling = s("temporal", 1) != 0 ? render::Sampling::temporal : render::Sampling::single, .cut = k == 0 || int(s("cut", -1)) == k};
        if (s("joint"))
            e.jointFiltering = true;
        if (s("patches"))
            e.indirect = 1;
        if (s("volumes")) {
            const gpu::VolumeSource fire{.radius = .35f, .soot = s("soot", .5f)};
            gpu::Volume v{.sources = {&fire, 1}};
            v.id = 1, v.reset = k == 0;
            pipeline->setVolumes({&v, 1}, 1 / 60.);
        }
#ifdef KIT_CHECK_OPEN_SKY
        if (s("second")) {
            auto above = view;
            above.camera = {{0, 30, 60}, glm::normalize(glm::vec3(0, -.3f, -1)), .9f, 16 / 9.f, .1f, 1e5f};
            above.width = 320, above.height = 180;
            auto own = e;
            own.openSky.tier = render::SkyTier(int(s("second")));
            pipeline->renderTo(0, above, l, own);
        }
#endif
        const auto paint = [&](const auto&... policy) {
            for (unsigned i = 0; i < beside.size() && s("targets"); ++i) {
                auto look = view;
                look.width = beside[i].width, look.height = beside[i].height;
                if (i == 1)
                    look.camera.eye = other, look.camera.forward = toward(-4, -35);
                look.camera.aspect = float(look.width) / float(look.height);
                pipeline->renderTo(i, look, l, e, policy...);
            }
            if (s("lost") && k == int(s("lost"))) { // `lost=24`: a pass of the game throws over that frame, which then draws once more.
                LosingPass pass;
                e.lastPass = &pass;
                bool lost = false;
                try { pipeline->draw(view, l, e, policy...); } catch (LosingPass::Lost) { lost = true; }
                e.lastPass = nullptr;
                if (!lost)
                    throw std::runtime_error("The pass of the game did not run");
            }
            if (s("targets"))
                pipeline->setHud(s("hud", 1) ? gpu::Hud().target(0, {0, 0, beside[0].width, beside[0].height}).target(1, {0, 0, beside[1].width, beside[1].height}) : gpu::Hud());
            pipeline->draw(view, l, e, policy...);
        };
#ifdef KIT_CHECK_OPEN_SKY
        if (place) {
            if (s("rests")) // From that frame on a browser looks for hidden pieces only now and then, as in an open view.
                gpu::clusters::Second::rest = 3, gpu::clusters::Second::least = k < int(s("rests")) ? -1e30f : 1e30f;
            place->update(1 / 60.f);
            (void)place->sync(*pipeline);
            paint(place->policy());
        } else {
            paint();
        }
#else
        paint();
#endif
#ifdef KIT_CHECK_OPEN_SKY
        const auto& state = pipeline->openSkyState();
        std::ostringstream text;
        auto reason = state.reason; // Messages of a compiler have lines and quotes, which JSON does not take.
        std::ranges::replace_if(reason, [](unsigned char c) { return c < 32 || c == '"' || c == '\\'; }, ' ');
        text << R"({"tier":)" << int(state.tier) << R"(,"reason":")" << reason << R"(","sun":[)" << state.light.direction.x << ',' << state.light.direction.y << ',' << state.light.direction.z
             << R"(],"light":[)" << state.light.radiance.x << ',' << state.light.radiance.y << ',' << state.light.radiance.z << R"(],"moon":)" << (state.light.moon ? "true" : "false")
             << R"(,"metered":)" << (pipeline->exposure() ? pipeline->exposure()->metered : 0.f) << R"(,"age":)" << state.lightAge << R"(,"history":)" << pipeline->temporalState().historyFrames << R"(,"bytes":)" << state.bytes << R"(,"bounce":)" << int(pipeline->diffuseLight()) << R"(,"rays":)" << (pipeline->rayShadows().drawn ? "true" : "false") << R"(,"coming":)" << (state.cloudsComing || pipeline->volumeState().waiting || pipeline->volumeState().hazeWaiting ? "true" : "false");
        const auto pieces = pipeline->virtualGeometry();
        const auto hides = pipeline->occlusionCulling();
        const auto& falls = pipeline->weatherState();
        text << R"(,"weather":)" << falls.bytes << R"(,"drops":)" << falls.drops << R"(,"sheltered":)" << (falls.sheltered ? "true" : "false") << R"(,"size":[)" << width << ',' << height
             << R"(],"clustered":)" << (pieces.technique == gpu::GeometryTechnique::clusters ? "true" : "false") << R"(,"why":")" << pieces.reason << R"(","draws":)" << pieces.draws << R"(,"clusters":)" << pieces.clusters
             << R"(,"hides":)" << (hides.technique == gpu::CullingTechnique::occlusion ? "true" : "false") << R"(,"whyNot":")" << hides.reason << R"(","skipped":)" << gpu::clusters::Second::skipped;
        if (s("track")) {
            const auto memory = pipeline->memory();
            text << R"(,"memory":)" << memory.bytes << R"(,"most":)" << memory.peak;
        }
        text << '}';
        said = text.str();
#else
        said = "{}";
#endif
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Check> check;
} // namespace
extern "C" {
// 1 when the frame was drawn. What went wrong is in skySaid().
EMSCRIPTEN_KEEPALIVE int drawSky(const char* settings, int frame) {
    try {
        if (!check)
            check = std::make_unique<Check>("/shaders", "/models");
        check->draw(Settings(settings), frame);
        return 1;
    } catch (const std::exception& e) {
        if (check)
            check->said = e.what();
        std::cerr << e.what() << '\n';
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const char* skySaid() { return check ? check->said.c_str() : ""; }
}
int main() {}
#else
int main(int argc, char** argv) try {
#ifdef _WIN32
    watchFaults();
#endif
    std::vector<std::string> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0, software = std::erase(args, "--software") > 0, trace = std::erase(args, "--trace") > 0;
    if (args.size() != 2)
        throw std::runtime_error("Usage: kit-check-open-sky <new folder> <file of shots> [--debug] [--trace] [--software]");
    const fs::path out(args[0]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    const auto here = fs::absolute(argv[0]).parent_path();
    Check check(here / "shaders", here / "models", debug, software, trace);
    std::ifstream file(args[1]);
    std::ofstream states(out / "states.txt");
    int failed = 0;
    for (std::string line; std::getline(file, line);) {
        const auto bar = line.find('|');
        if (bar == std::string::npos)
            continue;
        auto name = line.substr(0, bar);
        name.erase(name.find_last_not_of(' ') + 1);
        // One that fails does not hide what is wrong with the next.
        try {
            const Settings settings(line.substr(bar + 1));
            const int frames = int(settings("frames", 24));
            // What draws clouds is made in the background. The rays take turns from the first frame with clouds on, so
            // pictures of two computers compare however long that takes.
            const auto began = std::chrono::steady_clock::now();
            do
                check.draw(settings, 0);
            while (check.pipeline->openSkyState().cloudsComing);
            const auto ready = std::chrono::steady_clock::now();
            for (int k = 0; k < frames; ++k)
                check.draw(settings, k);
            check.pipeline->capture(out / (name + ".png"));
            states << name << ' ' << check.said << std::endl;
            const auto seconds = [](auto time) { return std::to_string(std::chrono::round<std::chrono::seconds>(time).count()); };
            std::cout << name << ": " << seconds(ready - began) << " s until its sky was there, " << seconds(std::chrono::steady_clock::now() - ready) << " s for " << frames << " frames\n";
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << name << ": " << e.what() << '\n';
            if (const auto* const lost = dynamic_cast<const gpu::DeviceLost*>(&e); lost && lost->report().memory.empty())
                std::cerr << "Windows knows of no address that a shader used wrongly.\n";
            check.forget();
        }
    }
    if (check.pipeline)
        std::cout << "open sky " << check.pipeline->adapter() << '\n';
    return failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
