// SPDX-License-Identifier: MIT
// GPU check for volumetric fog (docs/fog.md). Draws fixed shots and writes the references
// beside them. check.mjs --fog compares the two. Every limit below was fixed before the first
// run, and every check has a control shot that must fail it.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/medium.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

namespace fogcheck {
using namespace raysynapse;
constexpr unsigned width = 960, height = 540;
constexpr unsigned tile = 8, slices = 64;
constexpr float pi = std::numbers::pi_v<float>;
constexpr float alpha = .5f; // Glass opacity in the depth order shots.
constexpr unsigned settle = 60;

inline glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
// Eye of the measured shots. Cards sit at 5, 20 and 80 m along three rays from it.
constexpr glm::vec3 eye{0, 1.5f, 0};
inline render::Perspective straight() {
    return {eye, {0, 0, -1}, pi / 3, float(width) / height, .1f, 200};
}
inline const std::array<float, 3> ranges{5, 20, 80};
inline glm::vec3 cardRay(int i) {
    return glm::normalize(glm::vec3(.3f * float(i - 1), 0, -1));
}
// Orthographic view across the slit: 90 pixels per metre.
inline render::Perspective across(float x = 0) {
    render::Perspective c{{x, 2, 10}, {0, 0, -1}, pi / 3, float(width) / height, .1f, 60};
    c.orthoHeight = 6;
    return c;
}
// A player's view of the same room: obliquely across the beam.
inline render::Perspective player() {
    const glm::vec3 from(-6, 1.6f, 6);
    return {from, glm::normalize(glm::vec3(0, 1, -10) - from), pi / 3, float(width) / height, .1f, 100};
}
// Beside the beam, looking along it: rays toward the slit cross it only near the back wall.
inline render::Perspective along() {
    return {{2, 1.5f, 8}, {0, 0, -1}, pi / 3, float(width) / height, .1f, 100};
}
inline glm::vec3 overhead() {
    return glm::normalize(glm::vec3(0, 1, .05f));
}

struct Check {
    enum Config { plain, off, msaa, pages, cascades, automatic, bloomOff, bloom, configs };
    static constexpr std::array configNames{"plain", "off", "msaa", "pages", "cascades", "automatic", "bloom-off", "bloom"};
    struct Shot {
        std::string name;
        Config config;
        std::function<void(Check&)> draw;
    };
    render::Scene scene;
    std::vector<unsigned> cards, black, room, glass;
    unsigned back = 0, wall = 0, floor = 0, roofLeft = 0, roofRight = 0, haloWall = 0, nearWall = 0, volumeBack = 0;
    std::filesystem::path shaders;
    bool debug = false;
    std::string canvas;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Config current = configs;
    std::vector<Shot> shots;
    std::ostringstream checks; // One JSON object per line, read by fog.mjs.
    std::vector<std::string> refusals;
    float roofShift = 0;
    bool clear = false; // A twin shot without fog, to tell the fog's share from the scene's.
    // Games mode moves Effects::center 1 mm a frame, as a game that centres the sun map on its
    // player does, which restarts the colour history every frame. `remaining` counts the frames to
    // the end of the shot, so every shot ends with the same centre and compared shots match.
    bool games = false;
    unsigned remaining = 0;

    Check(std::filesystem::path shaderDirectory, bool debugLayer, std::string canvasId = {})
        : shaders(std::move(shaderDirectory)), debug(debugLayer), canvas(std::move(canvasId)) {
        render::MeshBuilder b;
        const auto unlit = [&](const char* name, glm::vec4 base, glm::vec3 emissive) {
            render::Material m{.name = name, .base = base, .emissive = emissive};
            m.unlit = true;
            m.blend = base.a < 1;
            m.doubleSided = true;
            return b.material(m);
        };
        const auto glow = unlit("Glow", {0, 0, 0, 1}, glm::vec3(1));
        const auto dark = unlit("Black", {0, 0, 0, 1}, glm::vec3(0));
        const auto pane = unlit("Glass", {.5f, .5f, .5f, alpha}, glm::vec3(0));
        const auto grey = b.material({.name = "Floor", .base = {.5f, .5f, .5f, 1}, .roughness = .9f});
        const auto roof = b.material({.name = "Roof", .base = {.3f, .3f, .3f, 1}, .roughness = .9f});
        for (int i = 0; i < 3; ++i) {
            const float r = ranges[size_t(i)], size = .12f * r;
            const auto p = eye + cardRay(i) * r;
            cards.push_back(unsigned(b.mesh(b.geometry(render::plane(size, size)), glow, at(p)).index()));
            black.push_back(unsigned(b.mesh(b.geometry(render::plane(size, size)), dark, at(p)).index()));
        }
        // Depth order: glass at 20 m (or 40 m) in front of a glowing card at 45 m.
        back = unsigned(b.mesh(b.geometry(render::plane(30, 30)), glow, at(eye + glm::vec3(0, 0, -45))).index());
        glass.push_back(unsigned(b.mesh(b.geometry(render::plane(4, 4)), pane, at(eye + glm::vec3(0, 0, -20))).index()));
        glass.push_back(unsigned(b.mesh(b.geometry(render::plane(8, 8)), pane, at(eye + glm::vec3(0, 0, -40))).index()));
        // The slit room: a dark back wall, a floor and a roof of two slabs with a 1 m gap over x = 0.
        wall = unsigned(b.mesh(b.geometry(render::plane(60, 14)), dark, at({0, 3, -20})).index());
        floor = unsigned(b.mesh(b.geometry(render::plane(40, 34)), grey,
                                glm::rotate(at({0, 0, -5}), -pi / 2, {1, 0, 0}))
                             .index());
        roofLeft = unsigned(b.mesh(b.geometry(render::box(19.5f, .2f, 34)), roof, at({-10.25f, 4.1f, -5})).index());
        roofRight = unsigned(b.mesh(b.geometry(render::box(19.5f, .2f, 34)), roof, at({10.25f, 4.1f, -5})).index());
        haloWall = unsigned(b.mesh(b.geometry(render::plane(80, 40)), dark, at({0, 1.5f, -30})).index());
        nearWall = unsigned(b.mesh(b.geometry(render::plane(80, 40)), dark, at({0, 1.5f, -10})).index());
        scene = b.finish();
        room = {wall, floor, roofLeft, roofRight};
        makeShots();
    }

    void use(Config config) {
        if (pipeline && config == current)
            return;
        pipeline.reset();
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        if (!canvas.empty())
            c.canvas = canvas;
        c.offscreenClear = {0, 0, 0, 1};
        gpu::Quality q{.shadowResolution = 2048, .photometric = true};
        if (config != off && config != bloomOff) {
            q.fogTile = tile;
            q.fogSlices = slices;
        }
        if (config == msaa)
            q.sceneSamples = 4;
        if (config == pages || config == cascades) {
            q.shadowPages = 24;
            q.pageSize = 512;
        }
        q.bloomPyramid = config == bloomOff || config == bloom;
        q.outputPass = config == automatic || q.bloomPyramid;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
        if (config == pages) {
            render::shadows::Options options;
            options.directional = true;
            pipeline->setShadowPages(options);
        }
        if (config == cascades)
            pipeline->setSunCascades(3, 40);
        current = config;
    }
    void show(std::initializer_list<unsigned> draws) {
        for (auto& node : scene.nodes)
            node.visible = false;
        for (auto id : draws)
            scene.nodes[scene.draws[id].node].visible = true;
    }
    void showRoom() {
        for (auto& node : scene.nodes)
            node.visible = false;
        for (auto id : room)
            scene.nodes[scene.draws[id].node].visible = true;
    }
    // Move the slit sideways by moving both roof slabs.
    void slit(float x) {
        roofShift = x;
        scene.nodes[scene.draws[roofLeft].node].local = at({-10.25f + x, 4.1f, -5});
        scene.nodes[scene.draws[roofRight].node].local = at({10.25f + x, 4.1f, -5});
        scene.updateWorld();
    }

    // Measured shots: linear exposed radiance, green channel, one exposure.
    static gpu::Effects measured() {
        gpu::Effects e{.extent = 6, .indirect = 0, .reflections = 0, .samples = 1};
        e.measurement = gpu::Measurement::exposed;
        e.channel = 1;
        return e;
    }
    static gpu::Effects shaded() {
        gpu::Effects e{.center = {0, 2, -5}, .extent = 18, .indirect = 0, .reflections = 0, .samples = 1};
        return e;
    }
    static gpu::Lighting dark() {
        gpu::Lighting l;
        l.clear = {0, 0, 0, 1};
        l.ambient = glm::vec3(0);
        l.radiance = glm::vec3(0);
        l.exposure = 1;
        return l;
    }
    static gpu::Fog medium(float extinction, float albedo, float g, float distance) {
        gpu::Fog f;
        f.extinction = extinction;
        f.albedo = glm::vec3(albedo);
        f.anisotropy = g;
        f.distance = distance;
        return f;
    }
    // Draw `frames` frames of one still view, the first a cut.
    void settleView(render::ViewInput view, const gpu::Lighting& light, const gpu::Effects& fx, unsigned frames) {
        for (unsigned i = 0; i < frames; ++i) {
            view.cut = i == 0;
            remaining = frames - 1 - i;
            frame(view, light, fx);
        }
    }
    void frame(const render::ViewInput& view, const gpu::Lighting& light, gpu::Effects fx) {
        if (clear)
            fx.fog = {};
        if (games)
            fx.center.x += .001f * float(remaining);
        pipeline->draw(view, light, fx);
    }
    void frameTo(const render::ViewInput& view, const gpu::Lighting& light, gpu::Effects fx) {
        if (clear)
            fx.fog = {};
        if (games)
            fx.center.x += .001f * float(remaining);
        pipeline->renderTo(0, view, light, fx);
    }
    // A new pipeline, as the reference for what the first frame after a cut must draw.
    void renew(Config config) {
        pipeline.reset();
        current = configs;
        use(config);
    }
    static render::ViewInput single(const render::Perspective& camera) {
        return {.camera = camera, .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput temporal(const render::Perspective& camera) {
        return {.camera = camera, .width = width, .height = height, .sampling = render::Sampling::temporal, .jitter = true};
    }
    glm::vec2 pixel(const render::Perspective& camera, glm::vec3 p) const {
        const auto projected = camera.project(p);
        return projected ? projected->uv * glm::vec2(width, height) : glm::vec2(-1);
    }
    void record(const std::string& line) { checks << line << '\n'; }
    static std::string num(double v) {
        std::ostringstream s;
        s.precision(9);
        s << v;
        return s.str();
    }
    std::string px(glm::vec2 p) const { return "[" + num(p.x) + "," + num(p.y) + "]"; }
    // A measured value at a pixel. control marks a shot that must fail the check.
    void value(const std::string& check, const std::string& shot, glm::vec2 p, double expected, double tolerance,
               bool control = false) {
        record(R"({"kind":"value","check":")" + check + R"(","shot":")" + shot + R"(","px":)" + px(p) +
               R"(,"expected":)" + num(expected) + R"(,"tolerance":)" + num(tolerance) +
               R"(,"control":)" + (control ? "true" : "false") + "}");
    }

    void makeShots();
    void draw(size_t i) {
        use(shots.at(i).config);
        clear = shots[i].name.ends_with("-nofog");
        shots[i].draw(*this);
        clear = false;
    }
    std::string names() const {
        std::string s = "[";
        for (size_t i = 0; i < shots.size(); ++i)
            s += (i ? ",\"" : "\"") + shots[i].name + "\"";
        return s + "]";
    }
    std::string describe() const {
        std::string s = R"({"tile":)" + std::to_string(tile) + R"(,"slices":)" + std::to_string(slices) +
                        R"(,"games":)" + (games ? "true" : "false") +
                        R"(,"shots":)" + names() + R"(,"refusals":[)";
        for (size_t i = 0; i < refusals.size(); ++i) {
            std::string text;
            for (char c : refusals[i])
                text += c == '"' ? std::string("\\\"") : std::string(1, c);
            s += (i ? ",\"" : "\"") + text + "\"";
        }
        return s + R"(],"checks":[)" + [&] {
            std::string list, line;
            std::istringstream in(checks.str());
            for (bool first = true; std::getline(in, line); first = false)
                list += (first ? "" : ",") + line;
            return list;
        }() + "]}";
    }
};

inline void Check::makeShots() {
    const auto add = [&](std::string name, Config config, std::function<void(Check&)> f) {
        shots.push_back({std::move(name), config, std::move(f)});
    };
    const double sigma = .02;
    const auto beerFog = medium(float(sigma), 0, 0, 100);

    // 1. Beer-Lambert: glowing cards of radiance 1 at 5, 20 and 80 m keep exp(-sigma d) within 2%.
    for (Config config : {plain, msaa}) {
        const std::string suffix = config == msaa ? "-4x" : "";
        add("beer" + suffix, config, [=](Check& c) {
            c.show({c.cards[0], c.cards[1], c.cards[2]});
            auto fx = measured();
            fx.fog = beerFog;
            c.settleView(single(straight()), dark(), fx, 20);
        });
        // Control: the grid ends at 40 m, so the 80 m card keeps the transmittance at 40 m.
        add("beer-short" + suffix, config, [=](Check& c) {
            c.show({c.cards[0], c.cards[1], c.cards[2]});
            auto fx = measured();
            fx.fog = beerFog;
            fx.fog.distance = 40;
            c.settleView(single(straight()), dark(), fx, 20);
        });
        for (int i = 0; i < 3; ++i) {
            const auto p = pixel(straight(), eye + cardRay(i) * ranges[size_t(i)]);
            const auto t = std::exp(-sigma * ranges[size_t(i)]);
            value("beer" + suffix + "-" + std::to_string(int(ranges[size_t(i)])), "beer" + suffix, p, t, .02);
            if (i == 2)
                value("beer" + suffix + "-" + std::to_string(int(ranges[size_t(i)])), "beer-short" + suffix, p, t, .02,
                      true);
        }
    }

    // 2. Sun in-scatter in front of black cards: E p(cos) (1 - exp(-sigma d)) within 5%.
    const glm::vec3 toSun = glm::normalize(glm::vec3(0, .5f, 1));
    const float sun = 3, g = .3f;
    const auto inscatter = [=](float albedo) {
        return [=](Check& c) {
            c.show({c.black[0], c.black[1], c.black[2]});
            auto light = dark();
            light.direction = toSun;
            light.radiance = glm::vec3(sun);
            auto fx = measured();
            fx.fog = medium(float(sigma), albedo, g, 100);
            c.settleView(single(straight()), light, fx, settle);
        };
    };
    add("inscatter", plain, inscatter(1));
    add("inscatter-half", plain, inscatter(.5f)); // Control: half the albedo.
    for (int i = 0; i < 3; ++i) {
        const auto ray = cardRay(i);
        const auto p = pixel(straight(), eye + ray * ranges[size_t(i)]);
        const double l = sun * render::volume::henyeyGreenstein(glm::dot(ray, toSun), g) *
                         (1 - std::exp(-sigma * ranges[size_t(i)]));
        const auto name = "inscatter-" + std::to_string(int(ranges[size_t(i)]));
        value(name, "inscatter", p, l, .05);
        value(name, "inscatter-half", p, l, .05, true);
    }

    // 3. Light shaft through a 1 m slit, seen across in an orthographic view. The beam is at least
    // 5 times the shadow beside it, and its edge rises from 10% to 90% within 2 froxels.
    const auto shaftFog = medium(.05f, 1, 0, 40);
    const auto shaft = [=](bool roofed) {
        return [=](Check& c) {
            c.showRoom();
            if (!roofed) { // Control: no roof, so no shadow beside the beam.
                c.scene.nodes[c.scene.draws[c.roofLeft].node].visible = false;
                c.scene.nodes[c.scene.draws[c.roofRight].node].visible = false;
            }
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            auto fx = shaded();
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = 1;
            fx.fog = shaftFog;
            c.settleView(single(across()), light, fx, settle);
        };
    };
    add("shaft", plain, shaft(true));
    add("shaft-open", plain, shaft(false));
    add("shaft-pages", pages, shaft(true));
    add("shaft-cascades", cascades, shaft(true));
    {
        const auto row = pixel(across(), {0, 2, -20}).y;
        const auto left = pixel(across(), {-.5f, 2, -20}).x, right = pixel(across(), {.5f, 2, -20}).x;
        const auto ppm = (right - left); // Pixels per metre.
        for (const char* shot : {"shaft", "shaft-open"}) {
            const bool control = std::string(shot) == "shaft-open";
            record(R"({"kind":"ratio","check":"shaft-ratio","shot":")" + std::string(shot) + R"(","beam":)" +
                   px({(left + right) / 2, row}) + R"(,"beside":)" + px({right + 2 * ppm, row}) +
                   R"(,"minimum":5,"control":)" + (control ? "true" : "false") + "}");
        }
        // The edge: a profile along the row across x = 0.5 m. Control: the open room has no edge.
        for (const char* shot : {"shaft", "shaft-open"}) {
            const bool control = std::string(shot) == "shaft-open";
            record(R"({"kind":"edge","check":"shaft-edge","shot":")" + std::string(shot) + R"(","row":)" +
                   num(row) + R"(,"inside":)" + num((left + right) / 2) + R"(,"outside":)" +
                   num(right + 2 * ppm) + R"(,"maximum":)" + std::to_string(2 * tile) +
                   R"(,"control":)" + (control ? "true" : "false") + "}");
        }
    }
    // The beam against its closed form, E p(0) (1 - exp(-sigma 30 m)) along the 30 m from the
    // camera to the back wall, all inside the slit's light. Control: the same reference 0.5 m to
    // the side, where a beam misregistered by half a metre would be read.
    // Each sun shadow source: the sun map, its pages and the fitted cascades.
    for (const std::string source : {"", "-pages", "-cascades"}) {
        const auto row = pixel(across(), {0, 2, -20}).y;
        const double beam = 4 / (4 * pi) * (1 - std::exp(-.05 * 30));
        const auto shot = "shaft" + source;
        value("shaft-beam" + source, shot, {pixel(across(), {0, 2, -20}).x, row}, beam, .05);
        value("shaft-beam" + source, shot, {pixel(across(), {.5f, 2, -20}).x, row}, beam, .05, true);
        // The edge is where the slit's is, within one froxel: the 50% crossing on the right.
        // Control: the slit's edge half a metre further out.
        const auto edge = pixel(across(), {.5f, 2, -20}).x, inside = pixel(across(), {0, 2, -20}).x;
        const auto outside = pixel(across(), {1.5f, 2, -20}).x;
        for (const float shift : {0.f, .5f})
            record(R"({"kind":"crossing","check":"shaft-edge-position)" + source + R"(","shot":")" + shot +
                   R"(","row":)" + num(row) +
                   R"(,"inside":)" + num(inside) + R"(,"outside":)" + num(outside) + R"(,"at":)" +
                   num(pixel(across(), {.5f + shift, 2, -20}).x) + R"(,"within":)" + std::to_string(tile) +
                   R"(,"control":)" + (shift > 0 ? "true" : "false") + "}");
        // Light leaks past a shadow edge by at most one froxel: one froxel outside the slit's edge
        // the fog is under a tenth of the beam. Control: the open room.
        for (const std::string read : {shot, std::string("shaft-open")})
            if (source.empty() || read == shot)
                record(R"({"kind":"ratio","check":"shaft-leak)" + source + R"(","shot":")" + read + R"(","beam":)" +
                       px({inside, row}) + R"(,"beside":)" + px({edge + float(tile), row}) +
                       R"(,"minimum":10,"control":)" + (read == "shaft-open" ? "true" : "false") + "}");
    }
    // The same beam in perspective, for each sun shadow source. From 2 m to the side, rays toward
    // the slit cross the beam over the last few metres; rays to 4 m on the far side never do.
    for (Config config : {plain, pages, cascades}) {
        const std::string name = std::string("along-") + configNames[config];
        add(name, config, [=](Check& c) {
            c.showRoom();
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            auto fx = shaded();
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = 1;
            fx.fog = shaftFog;
            c.settleView(single(along()), light, fx, settle);
        });
        const auto beam = pixel(along(), {0, 2, -20}), beside = pixel(along(), {4, 2, -20});
        record(R"({"kind":"ratio","check":"along-ratio-)" + std::string(configNames[config]) + R"(","shot":")" + name +
               R"(","beam":)" + px(beam) + R"(,"beside":)" + px(beside) + R"(,"minimum":5,"control":false})");
    }
    // Beyond the last cascade the fog is lit: cascades out to 10 m leave the far beam unshadowed.
    add("along-short-cascades", cascades, [=](Check& c) {
        c.pipeline->setSunCascades(3, 10);
        c.showRoom();
        auto light = dark();
        light.direction = overhead();
        light.radiance = glm::vec3(4);
        auto fx = shaded();
        fx.measurement = gpu::Measurement::exposed;
        fx.channel = 1;
        fx.fog = shaftFog;
        c.settleView(single(along()), light, fx, settle);
        c.pipeline->setSunCascades(3, 40);
    });
    record(R"({"kind":"ratio","check":"along-ratio-cascades","shot":"along-short-cascades","beam":)" +
           px(pixel(along(), {0, 2, -20})) + R"(,"beside":)" + px(pixel(along(), {4, 2, -20})) +
           R"(,"minimum":5,"control":true})");

    // 4. A local light's halo within 10% of single scattering at 3 distances from it.
    const glm::vec3 lamp{0, 1.5f, -10};
    const float intensity = 20, haloSigma = .03f;
    const auto halo = [=](float scale) {
        return [=](Check& c) {
            c.show({c.haloWall});
            const render::lights::Light l{.position = lamp, .range = 40, .intensity = glm::vec3(intensity * scale)};
            c.pipeline->setLights(std::span(&l, 1));
            auto fx = measured();
            fx.fog = medium(haloSigma, 1, 0, 64);
            c.settleView(single(straight()), dark(), fx, settle);
            c.pipeline->setLights({});
        };
    };
    add("halo", plain, halo(1));
    add("halo-double", plain, halo(2)); // Control: twice the intensity.
    // The first frame after a cut has no history and must have the same mean.
    add("halo-first", plain, [=](Check& c) {
        c.show({c.haloWall});
        const render::lights::Light l{.position = lamp, .range = 40, .intensity = glm::vec3(intensity)};
        c.pipeline->setLights(std::span(&l, 1));
        auto fx = measured();
        fx.fog = medium(haloSigma, 1, 0, 64);
        c.settleView(single(straight()), dark(), fx, 1);
        c.pipeline->setLights({});
    });
    // With a shadow page on the light: unoccluded fog keeps its halo.
    add("halo-page", pages, [=](Check& c) {
        c.show({c.haloWall});
        const render::lights::Light l{.position = lamp, .range = 40, .intensity = glm::vec3(intensity)};
        c.pipeline->setLights(std::span(&l, 1));
        render::shadows::Options options;
        options.directional = true;
        options.lights = {0};
        c.pipeline->setShadowPages(options);
        auto fx = measured();
        fx.fog = medium(haloSigma, 1, 0, 64);
        c.settleView(single(straight()), dark(), fx, settle);
        options.lights.clear();
        c.pipeline->setShadowPages(options);
        c.pipeline->setLights({});
    });
    for (const float b : {.5f, 1.f, 2.f}) {
        // The pixel whose ray passes b metres beside the lamp, at its depth.
        const auto p = pixel(straight(), lamp + glm::vec3(b, 0, 0));
        const auto ray = glm::normalize(lamp + glm::vec3(b, 0, 0) - eye);
        const double end = 30 / -double(ray.z); // To the wall at z = -30.
        double sum = 0;
        const int steps = 200000;
        for (int k = 0; k < steps; ++k) {
            const double t = (k + .5) * end / steps;
            const auto q = glm::dvec3(eye) + glm::dvec3(ray) * t;
            const auto d = glm::dvec3(lamp) - q;
            const double r2 = glm::dot(d, d), w = std::pow(std::clamp(1 - (r2 / 1600) * (r2 / 1600), 0., 1.), 2);
            // Single scattering: extinction from the lamp to the point and from the point to the eye.
            sum += haloSigma * intensity * w / std::max(r2, 1e-4) / (4 * std::numbers::pi) *
                   std::exp(-haloSigma * (t + std::sqrt(r2))) * end / steps;
        }
        const auto name = "halo-" + num(b);
        value(name, "halo", p, sum, .10);
        value(name, "halo-double", p, sum, .10, true);
        value(name + "-first", "halo-first", p, sum, .10);
        value(name + "-first", "halo-first", p, 2 * sum, .10, true); // Control: the doubled light's reference.
        value(name + "-page", "halo-page", p, sum, .10);
        value(name + "-page", "halo-double", p, sum, .10, true);
    }

    // A light 2 m behind a wall that fills the view. With its shadow page the fog in front of
    // the wall is dark, except what the slice the wall cuts through gathers from behind it: at
    // most the in-scatter of one slice beyond the wall. Control: the same light without a page.
    // Once for a local light and once for Lighting::point, each with its own page.
    const glm::vec3 hidden{0, 1.5f, -12};
    const auto scatter = [=](glm::vec3 ray, double from, double to, bool windowed) {
        double sum = 0;
        const int steps = 100000;
        for (int k = 0; k < steps; ++k) {
            const double t = from + (k + .5) * (to - from) / steps;
            const auto d = glm::dvec3(hidden) - (glm::dvec3(eye) + glm::dvec3(ray) * t);
            const double r2 = glm::dot(d, d);
            const double w = windowed ? std::pow(std::clamp(1 - (r2 / 1600) * (r2 / 1600), 0., 1.), 2) : 1;
            sum += haloSigma * intensity * w / std::max(r2, windowed ? 1e-4 : 1e-3) / (4 * std::numbers::pi) *
                   std::exp(-haloSigma * (t + std::sqrt(r2))) * (to - from) / steps;
        }
        return sum;
    };
    for (const bool local : {true, false}) {
        const std::string kind = local ? "wall-light" : "wall-point";
        for (const bool paged : {true, false}) {
            add(kind + (paged ? "-page" : "-open"), pages, [=](Check& c) {
                c.show({c.nearWall});
                const render::lights::Light l{.position = hidden, .range = 40, .intensity = glm::vec3(intensity)};
                auto light = dark();
                if (local)
                    c.pipeline->setLights(std::span(&l, 1));
                else {
                    light.pointPosition = hidden;
                    light.pointIntensity = glm::vec3(intensity);
                }
                render::shadows::Options options;
                options.directional = true;
                if (paged && local)
                    options.lights = {0};
                options.point = paged && !local;
                c.pipeline->setShadowPages(options);
                auto fx = measured();
                fx.fog = medium(haloSigma, 1, 0, 64);
                c.settleView(single(straight()), light, fx, settle);
                c.pipeline->setShadowPages(render::shadows::Options{.directional = true});
                c.pipeline->setLights({});
            });
        }
        for (const float b : {.5f, 1.f}) {
            const auto target = glm::vec3(b, 1.5f, -10);
            const auto ray = glm::normalize(target - eye);
            const double wallT = glm::length(target - eye);
            const double depth = 10;
            // Axial thickness of the slice that holds the wall, along this ray.
            const double w = gpu::detail::fogSliceCoordinate(depth, 64) * slices;
            const double thickness = (gpu::detail::fogSliceDepth((std::floor(w) + 1) / slices, 64) -
                                      gpu::detail::fogSliceDepth(std::floor(w) / slices, 64)) *
                                     wallT / depth;
            const double bound = scatter(ray, wallT, wallT + thickness, local);
            const auto p = pixel(straight(), target);
            const auto name = kind + "-" + num(b);
            record(R"({"kind":"most","check":")" + name + R"(","shot":")" + kind + R"(-page","px":)" + px(p) +
                   R"(,"maximum":)" + num(bound) + R"(,"open":)" + num(scatter(ray, 0, wallT, local)) +
                   R"(,"control":false})");
            record(R"({"kind":"most","check":")" + name + R"(","shot":")" + kind + R"(-open","px":)" + px(p) +
                   R"(,"maximum":)" + num(bound) + R"(,"control":true})");
        }
    }

    // 5. Depth order. Grey glass of opacity 0.5 in front of a glowing card at 45 m. Fog in front of
    // each surface is applied to that surface alone, then blended.
    const float ambient = .5f;
    const auto orderFog = medium(float(sigma), 1, 0, 100);
    for (Config config : {plain, msaa}) {
        const std::string suffix = config == msaa ? "-4x" : "";
        add("order" + suffix, config, [=](Check& c) {
            c.show({c.back, c.glass[0]});
            auto light = dark();
            light.ambient = glm::vec3(ambient);
            auto fx = measured();
            fx.fog = orderFog;
            c.settleView(single(straight()), light, fx, 20);
        });
        const auto t20 = std::exp(-sigma * 20), t45 = std::exp(-sigma * 45);
        const auto s = [&](double t) { return ambient * (1 - t); };
        const double right = alpha * (.5 * t20 + s(t20)) + (1 - alpha) * (t45 + s(t45));
        const auto p = pixel(straight(), eye + glm::vec3(.5f, .5f, -20));
        value("order" + suffix, "order" + suffix, p, right, .02);
        // Control: the reference if fog were applied once at the glass, to the blended result.
        const double wrong = alpha * .5 * t20 + (1 - alpha) * (std::exp(-sigma * 20)) + s(t20);
        record(R"({"kind":"value","check":"order)" + suffix + R"(","shot":"order)" + suffix + R"(","px":)" + px(p) +
               R"(,"expected":)" + num(wrong) + R"(,"tolerance":0.02,"control":true})");
    }
    // Glass in front of a box of fog (25 to 35 m, 0.1 per metre) and glass behind it.
    const auto box = [] {
        gpu::Fog f;
        f.volumeCount = 1;
        f.volumes[0] = {gpu::FogShape::box, eye + glm::vec3(0, 0, -30), {20, 20, 5}, .1f, 0};
        f.albedo = glm::vec3(0);
        f.distance = 64;
        return f;
    }();
    for (int i = 0; i < 4; ++i) {
        const bool first = i >= 2; // The first frame after a cut.
        const std::string name = std::string(i % 2 == 0 ? "glass-front" : "glass-behind") + (first ? "-first" : "");
        add(name, plain, [=](Check& c) {
            c.show({c.back, c.glass[size_t(i % 2)]});
            auto fx = measured();
            fx.fog = box;
            c.settleView(single(straight()), dark(), fx, first ? 1 : settle);
        });
        const double t = std::exp(-1.);
        const bool front = i % 2 == 0;
        const double expected = alpha * .5 * (front ? 1 : t) + (1 - alpha) * t;
        const auto p = pixel(straight(), eye + glm::vec3(.5f, .5f, front ? -20 : -40));
        value(name, name, p, expected, .05);
        // Control: the glass of the other shot.
        value(name, name, p, alpha * .5 * (front ? t : 1) + (1 - alpha) * t, .05, true);
    }

    // 6. Off is off: a pipeline with the grid and an empty medium draws the bytes of one without it.
    for (Config config : {off, plain}) {
        add(std::string("empty-") + configNames[config], config, [](Check& c) {
            c.showRoom();
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            light.ambient = glm::vec3(.05f);
            c.settleView(temporal(player()), light, shaded(), 8);
        });
    }
    add("lit-plain", plain, [](Check& c) { // Control: with fog.
        c.showRoom();
        auto light = dark();
        light.direction = overhead();
        light.radiance = glm::vec3(4);
        light.ambient = glm::vec3(.05f);
        auto fx = shaded();
        fx.fog = medium(.05f, 1, .4f, 40);
        c.settleView(temporal(player()), light, fx, 8);
    });
    record(R"({"kind":"same","check":"off","shot":"empty-plain","other":"empty-off","control":false})");
    record(R"({"kind":"same","check":"off","shot":"lit-plain","other":"empty-off","control":true})");
    // With the bloom pyramid too: an empty medium draws the bytes of a pipeline without fogTile,
    // and the fogged view reaches the bloom.
    const auto bloomed = [](float extinction) {
        return [=](Check& c) {
            c.showRoom();
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            light.ambient = glm::vec3(.05f);
            auto fx = shaded();
            fx.finish.bloom = .5f;
            fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
            if (extinction > 0)
                fx.fog = medium(extinction, 1, .4f, 40);
            c.settleView(temporal(player()), light, fx, 8);
        };
    };
    add("empty-bloom-off", bloomOff, bloomed(0));
    add("empty-bloom", bloom, bloomed(0));
    add("lit-bloom", bloom, bloomed(.05f));
    record(R"({"kind":"same","check":"off-bloom","shot":"empty-bloom","other":"empty-bloom-off","control":false})");
    record(R"({"kind":"same","check":"off-bloom","shot":"lit-bloom","other":"empty-bloom-off","control":true})");

    // Fog::ambientScale. Beside the beam the fog sees only the ambient: s a (1 - exp(-sigma 30 m)).
    // Indoors a host lowers s so the sky the walls hide does not light the fog. Control: the
    // shot at scale 1 read against the reference for 0.5.
    for (const float scale : {.5f, 1.f}) {
        add("ambient-" + num(scale), plain, [=](Check& c) {
            c.showRoom();
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            light.ambient = glm::vec3(.2f);
            auto fx = shaded();
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = 1;
            fx.fog = shaftFog;
            fx.fog.ambientScale = scale;
            c.settleView(single(across()), light, fx, settle);
        });
        // The player's view of the room lit by its ambient, for people.
        add("view-ambient-" + num(scale), plain, [=](Check& c) {
            c.showRoom();
            auto light = dark();
            light.direction = overhead();
            light.radiance = glm::vec3(4);
            light.ambient = glm::vec3(.2f);
            auto fx = shaded();
            fx.fog = medium(.05f, 1, .4f, 40);
            fx.fog.ambientScale = scale;
            c.settleView(temporal(player()), light, fx, settle);
        });
    }
    {
        const auto p = pixel(across(), {3, 2, -20});
        const double reference = .5 * .2 * (1 - std::exp(-.05 * 30));
        value("ambient-scale", "ambient-0.5", p, reference, .05);
        value("ambient-scale", "ambient-1", p, reference, .05, true);
    }

    // 7. Stability in a player's view: a still camera over 120 temporal frames. After frame 30
    // the 99th percentile of each pixel's standard deviation stays within 1 SDR code.
    const auto playerLight = [] {
        auto light = dark();
        light.direction = overhead();
        light.radiance = glm::vec3(4);
        light.ambient = glm::vec3(.05f);
        return light;
    };
    const auto playerFx = [] {
        auto fx = shaded();
        fx.fog = medium(.05f, 1, .4f, 40);
        return fx;
    };
    std::string still = "[", flicker = "[", stillClear = "[";
    for (const std::string suffix : {"", "-nofog"}) {
        auto& list = suffix.empty() ? still : stillClear;
        for (unsigned frame = 30; frame <= 120; ++frame) {
            const auto name = "still-" + std::to_string(frame) + suffix;
            add(name, plain, [=](Check& c) {
                c.showRoom();
                auto view = temporal(player());
                for (unsigned i = frame == 30 ? 1 : frame; i <= frame; ++i) {
                    view.cut = i == 1;
                    c.remaining = 120 - i;
                    c.frame(view, playerLight(), playerFx());
                }
            });
            if (frame > 30)
                list += (frame > 31 ? ",\"" : "\"") + name + "\"";
        }
    }
    // Control: every frame a cut and the extinction alternating between 0.05 and 0.07 per metre,
    // a flicker of under half the fog. (A cut alone no longer flickers: the first frame after one
    // is the same every time.)
    for (unsigned frame = 1; frame <= 30; ++frame) {
        const auto name = "flicker-" + std::to_string(frame);
        add(name, plain, [=](Check& c) {
            c.showRoom();
            auto view = temporal(player());
            view.cut = true;
            auto fx = playerFx();
            fx.fog.extinction = frame % 2 ? .07f : .05f;
            c.remaining = 0;
            c.frame(view, playerLight(), fx);
        });
        flicker += (frame > 1 ? ",\"" : "\"") + name + "\"";
    }
    record(R"({"kind":"stable","check":"stability","series":)" + still + R"(],"maximum":1,"control":false})");
    record(R"({"kind":"stable","check":"stability","series":)" + flicker + R"(],"maximum":1,"control":true})");
    // Not a check: the same view without fog, and the fogged series where the scene alone is still.
    record(R"({"kind":"stable","check":"stability-nofog","series":)" + stillClear + R"(],"maximum":1,"report":true})");
    record(R"({"kind":"stable","check":"stability-fog-where-scene-still","series":)" + still + R"(],"mask":)" +
           stillClear + R"(],"maximum":1,"report":true})");

    // 8. Pan: the orthographic camera slides 1 m in 20 frames and stops. Three frames later the
    // largest 8x8 block mean differs from the settled view by at most 2 codes between floor and roof.
    const auto acrossLight = [] {
        auto light = dark();
        light.direction = overhead();
        light.radiance = glm::vec3(4);
        light.ambient = glm::vec3(.02f);
        return light;
    };
    const auto acrossFx = [] {
        auto fx = shaded();
        fx.fog = medium(.05f, 1, 0, 40);
        return fx;
    };
    add("pan", plain, [=](Check& c) {
        c.showRoom();
        auto view = temporal(across(-1));
        c.settleView(view, acrossLight(), acrossFx(), settle);
        for (unsigned i = 1; i <= 23; ++i) {
            c.remaining = 23 - i;
            view.camera = across(-1 + std::min(1.f, float(i) / 20));
            c.frame(view, acrossLight(), acrossFx());
        }
    });
    add("pan-settled", plain, [=](Check& c) {
        c.showRoom();
        c.settleView(temporal(across(0)), acrossLight(), acrossFx(), settle);
    });
    add("pan-nofog", plain, shots[shots.size() - 2].draw);
    add("pan-settled-nofog", plain, shots[shots.size() - 2].draw);
    add("pan-shifted", plain, [=](Check& c) { // Control: settled 3 cm to the side.
        c.showRoom();
        c.settleView(temporal(across(.03f)), acrossLight(), acrossFx(), settle);
    });
    const auto rows = [&](const render::Perspective& camera) {
        return "[" + num(pixel(camera, {0, 3.5f, -20}).y) + "," + num(pixel(camera, {0, .5f, -20}).y) + "]";
    };
    record(R"({"kind":"blocks","check":"pan","shot":"pan","other":"pan-settled","rows":)" + rows(across()) +
           R"(,"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"pan","shot":"pan-shifted","other":"pan-settled","rows":)" + rows(across()) +
           R"(,"maximum":2,"control":true})");
    record(R"({"kind":"report","check":"pan-nofog","shot":"pan-nofog","other":"pan-settled-nofog","rows":)" +
           rows(across()) + "}");

    // 9. Cut: the slit moves 3 m. With ViewInput::cut the first frame shows no beam where it was.
    // The control is the settled view before the move, which still shows the old beam. Without a
    // cut the history is limited to this frame's neighbours, so the trail shots are reports.
    const auto moved = [=](bool cut, unsigned after) {
        return [=](Check& c) {
            c.showRoom();
            c.slit(0);
            auto view = temporal(across());
            c.settleView(view, acrossLight(), acrossFx(), settle);
            c.slit(3);
            for (unsigned i = 0; i < after; ++i) {
                view.cut = cut && i == 0;
                c.remaining = after - 1 - i;
                c.frame(view, acrossLight(), acrossFx());
            }
            c.slit(0);
        };
    };
    add("cut", plain, moved(true, 1));
    add("cut-settled", plain, moved(true, settle));
    add("cut-trail-1", plain, moved(false, 1));
    add("cut-before", plain, [=](Check& c) {
        c.showRoom();
        c.slit(0);
        c.settleView(temporal(across()), acrossLight(), acrossFx(), settle);
    });
    for (unsigned after : {3u, 10u, 30u})
        add("cut-trail-" + std::to_string(after), plain, moved(false, after));
    {
        const auto x0 = pixel(across(), {-.4f, 2, -20}).x, x1 = pixel(across(), {.4f, 2, -20}).x;
        const auto region = "[" + num(x0) + "," + num(x1) + "]";
        record(R"({"kind":"blocks","check":"cut","shot":"cut","other":"cut-settled","rows":)" + rows(across()) +
               R"(,"columns":)" + region + R"(,"maximum":2,"control":false})");
        record(R"({"kind":"blocks","check":"cut","shot":"cut-before","other":"cut-settled","rows":)" +
               rows(across()) + R"(,"columns":)" + region + R"(,"maximum":2,"control":true})");
        for (unsigned after : {1u, 3u, 10u, 30u})
            record(R"({"kind":"report","check":"trail","shot":"cut-trail-)" + std::to_string(after) +
                   R"(","other":"cut-settled","rows":)" + rows(across()) + R"(,"columns":)" + region + "}");
    }

    // 9b. What starts the fog again (detail::fogCut). The slit moves 3 m and, on that frame, one
    // signal changes. The frame must draw the same bytes as the first frame of a new pipeline in
    // the same state. Each control changes something that must keep the history, and so draws
    // other bytes: the clamp limits the old beam to this frame's neighbours but cannot remove it.
    struct Signal {
        std::string name, check;
        bool cut = false, reset = false, disabledFrame = false;
        unsigned fromWidth = width;
        float fromX = 0, centre = 0, fromExposure = 1, exposure = 1, anisotropy = 0;
        std::string fresh;
    };
    const std::vector<Signal> signals{
        {.name = "restored", .check = "settings", .disabledFrame = true, .fresh = "fresh"},
        {.name = "host-cut", .check = "host", .cut = true, .fresh = "fresh"},
        {.name = "host-reset", .check = "host", .reset = true, .fresh = "fresh"},
        {.name = "size", .check = "size", .fromWidth = 640, .fresh = "fresh"},
        {.name = "jump", .check = "jump", .fromX = -3, .fresh = "fresh"},
        {.name = "settings", .check = "settings", .anisotropy = .01f, .fresh = "fresh-settings"},
        {.name = "exposure", .check = "exposure", .exposure = 2.5f, .fresh = "fresh-exposure"},
        {.name = "kept-host", .check = "host", .fresh = "fresh"},
        {.name = "kept-size", .check = "size", .fresh = "fresh"}, // Pipeline::resize to the size it has.
        {.name = "kept-jump", .check = "jump", .fromX = -2, .fresh = "fresh"},
        {.name = "kept-centre", .check = "settings", .centre = .01f, .fresh = "fresh-centre"},
        {.name = "kept-exposure", .check = "exposure", .exposure = 1.5f, .fresh = "fresh-exposure-small"},
    };
    const auto signalState = [=](const Signal& sig, bool before) {
        auto light = acrossLight();
        light.exposure = before ? sig.fromExposure : sig.exposure;
        auto fx = acrossFx();
        if (!before) {
            fx.center.x += sig.centre;
            fx.fog.anisotropy = sig.anisotropy;
        }
        return std::pair(light, fx);
    };
    for (const auto& sig : signals) {
        add("signal-" + sig.name, plain, [=](Check& c) {
            c.showRoom();
            c.slit(0);
            auto view = single(across(sig.fromX));
            if (sig.fromWidth != width) {
                c.pipeline->resize(sig.fromWidth, sig.fromWidth * height / width);
                view.width = sig.fromWidth;
                view.height = sig.fromWidth * height / width;
            }
            const auto [l0, f0] = signalState(sig, true);
            c.settleView(view, l0, f0, settle);
            if (sig.disabledFrame) {
                auto off = f0;
                off.fog = {};
                c.frame(view, l0, off);
            }
            c.slit(3);
            c.pipeline->resize(width, height);
            view = single(across());
            view.cut = sig.cut;
            if (sig.reset)
                c.pipeline->reset();
            const auto [l1, f1] = signalState(sig, false);
            c.remaining = 0;
            c.frame(view, l1, f1);
            c.slit(0);
        });
        record(R"({"kind":"same","check":"cut-)" + sig.check +
               R"(","shot":"signal-)" + sig.name + R"(","other":")" + sig.fresh + R"(","control":)" +
               (sig.name.starts_with("kept-") ? "true" : "false") + "}");
    }
    for (const Signal& sig : {Signal{.fresh = "fresh"}, Signal{.anisotropy = .01f, .fresh = "fresh-settings"},
                            Signal{.centre = .01f, .fresh = "fresh-centre"},
                            Signal{.exposure = 2.5f, .fresh = "fresh-exposure"},
                            Signal{.exposure = 1.5f, .fresh = "fresh-exposure-small"}})
        add(sig.fresh, plain, [=](Check& c) {
            c.renew(plain);
            c.showRoom();
            c.slit(3);
            const auto [l1, f1] = signalState(sig, false);
            c.remaining = 0;
            c.frame(single(across()), l1, f1);
            c.slit(0);
        });

    // 10. A render target keeps its own history: interleaved with the window it matches a target
    // drawn alone. Control: the window's view.
    const auto targetShot = [=](bool interleaved) {
        return [=](Check& c) {
            c.showRoom();
            const gpu::RenderTarget target{width, height};
            c.pipeline->setTargets(std::span(&target, 1));
            auto window = temporal(across());
            auto other = temporal(player());
            for (unsigned i = 0; i < settle; ++i) {
                window.cut = other.cut = i == 0;
                c.remaining = settle - 1 - i;
                if (interleaved)
                    c.frame(window, acrossLight(), acrossFx());
                c.frameTo(other, playerLight(), playerFx());
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                c.pipeline->present(hud);
            }
            c.pipeline->setTargets({});
        };
    };
    // A target that changes size and returns settles to the same image.
    const auto resizedTarget = [=](Check& c) {
        c.showRoom();
        auto other = temporal(player());
        for (const auto [w, frames] : {std::pair(width, 10u), std::pair(640u, 10u), std::pair(width, settle)}) {
            const gpu::RenderTarget target{w, w * height / width};
            c.pipeline->setTargets(std::span(&target, 1));
            auto view = other;
            view.width = target.width;
            view.height = target.height;
            for (unsigned i = 0; i < frames; ++i) {
                view.cut = i == 0;
                c.remaining = frames - 1 - i;
                c.frameTo(view, playerLight(), playerFx());
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                c.pipeline->present(hud);
            }
        }
        c.pipeline->setTargets({});
    };
    add("target-resized", plain, resizedTarget);
    add("target-resized-nofog", plain, resizedTarget);
    record(R"({"kind":"blocks","check":"target-resize","shot":"target-resized","other":"target-alone","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"target-resize","shot":"pan-settled","other":"target-alone","rows":[0,540],"maximum":2,"control":true})");
    record(R"({"kind":"report","check":"target-resize-nofog","shot":"target-resized-nofog","other":"target-alone-nofog","rows":[0,540]})");
    record(R"({"kind":"share","check":"target-resize-fog-share","shot":"target-resized","other":"target-alone","rows":[0,540]})");
    add("target", plain, targetShot(true));
    add("target-alone", plain, targetShot(false));
    add("target-nofog", plain, targetShot(true));
    add("target-alone-nofog", plain, targetShot(false));
    record(R"({"kind":"blocks","check":"target","shot":"target","other":"target-alone","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"target","shot":"pan-settled","other":"target-alone","rows":[0,540],"maximum":2,"control":true})");
    record(R"({"kind":"report","check":"target-nofog","shot":"target-nofog","other":"target-alone-nofog","rows":[0,540]})");
    record(R"({"kind":"share","check":"target-fog-share","shot":"target","other":"target-alone","rows":[0,540]})");
    record(R"({"kind":"away","check":"target-fog-away","shot":"target","other":"target-alone"})");

    // 11. Resize and back: the grid is made again and the view settles to the same image.
    // Control: the same with a fifth more extinction.
    for (const std::string suffix : {"", "-nofog", "-thick"}) add("resize" + suffix, plain, [=](Check& c) {
        c.showRoom();
        auto view = temporal(player());
        const auto resizeFx = [&] {
            auto fx = Check::shaded();
            fx.fog = medium(suffix == "-thick" ? .06f : .05f, 1, .4f, 40);
            return fx;
        };
        c.settleView(view, playerLight(), resizeFx(), 10);
        c.pipeline->resize(640, 360);
        auto small = view;
        small.width = 640;
        small.height = 360;
        small.camera.aspect = 640.f / 360;
        c.settleView(small, playerLight(), resizeFx(), 10);
        c.pipeline->resize(width, height);
        c.settleView(view, playerLight(), resizeFx(), settle);
    });
    record(R"({"kind":"blocks","check":"resize","shot":"resize","other":"still-120","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"resize","shot":"resize-thick","other":"still-120","rows":[0,540],"maximum":2,"control":true})");
    record(R"({"kind":"report","check":"resize-nofog","shot":"resize-nofog","other":"still-120-nofog","rows":[0,540]})");
    record(R"({"kind":"share","check":"resize-fog-share","shot":"resize","other":"still-120","rows":[0,540]})");
    record(R"({"kind":"away","check":"resize-fog-away","shot":"resize","other":"still-120"})");

    // 12. Automatic exposure meters the fogged scene. Drawn for inspection, no numeric check.
    add("automatic", automatic, [=](Check& c) {
        c.showRoom();
        auto fx = playerFx();
        fx.exposure.mode = gpu::ExposureMode::automatic;
        fx.exposure.seconds = 1.f / 60;
        auto light = playerLight();
        c.settleView(temporal(player()), light, fx, 120);
    });
    // Views for people: the player's view in each sun source, and at 4x.
    for (Config config : {plain, msaa, pages, cascades}) {
        add(std::string("view-") + configNames[config], config, [=](Check& c) {
            c.showRoom();
            c.settleView(temporal(player()), playerLight(), playerFx(), settle);
        });
    }

    // 13. Refused combinations name both settings.
    add("refusals", plain, [=](Check& c) {
        c.refusals.clear();
        const auto attempt = [&](auto&& f) {
            try {
                f();
                c.refusals.push_back("accepted");
            } catch (const std::invalid_argument& e) {
                c.refusals.push_back(e.what());
            }
        };
        // One pipeline at a time: the refused ones are made while none is alive.
        c.pipeline.reset();
        c.current = configs;
        gpu::Config config{.width = width, .height = height, .shaderDirectory = c.shaders, .debug = c.debug, .repeatable = true};
        if (!c.canvas.empty())
            config.canvas = c.canvas;
        static const render::atmosphere::Atlas air = render::atmosphere::bake();
        attempt([&] {
            gpu::Quality q{.photometric = true, .atmosphere = &air};
            q.fogTile = tile;
            gpu::Pipeline refused(c.scene, config, q);
        });
        attempt([&] {
            gpu::Quality q{.photometric = true};
            q.fogTile = tile;
            q.alternateRaster = gpu::RasterProfile{4, 1024};
            gpu::Pipeline refused(c.scene, config, q);
        });
        attempt([&] {
            gpu::Quality q{};
            q.fogTile = tile;
            gpu::Pipeline refused(c.scene, config, q);
        });
        attempt([&] {
            c.use(off);
            auto fx = shaded();
            fx.fog = medium(.05f, 1, 0, 40);
            c.pipeline->draw(single(across()), dark(), fx);
        });
        attempt([&] {
            c.use(plain);
            auto light = dark();
            light.fogDensity = .1f;
            auto fx = shaded();
            fx.fog = medium(.05f, 1, 0, 40);
            c.pipeline->draw(single(across()), light, fx);
        });
        c.use(plain);
        c.showRoom();
        c.settleView(single(across()), acrossLight(), acrossFx(), 1);
    });
}

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Indicative GPU cost: kit-check --fog-cost in a build with -DKIT_CHECK_COST=ON. The player's
// view of the slit room at 1672x941, lit by the sun, for each grid. The fog's compute passes
// fall inside the light phase on D3D12 and its sky draw inside the scene phase. The GPU is
// shared with the desktop, so read the medians as indicative.
inline void cost(const std::filesystem::path& shaders) {
    Check c(shaders, false);
    c.showRoom();
    struct Tier {
        const char* name;
        unsigned tile, slices;
        bool on, pages = false, cut = false;
    };
    const Tier tiers[]{{"no fogTile", 0, 64, false}, {"tile 16, fog off", 16, 64, false}, {"tile 16 x 64", 16, 64, true},
                       {"tile 8 x 64", 8, 64, true},  {"tile 8 x 128", 8, 128, true},  {"tile 4 x 64", 4, 64, true},
                       {"pages, no fog", 8, 64, false, true},       {"pages, tile 8 x 64", 8, 64, true, true},
                       {"tile 8 x 64, a cut every frame", 8, 64, true, false, true}};
    auto light = Check::dark();
    light.direction = overhead();
    light.radiance = glm::vec3(4);
    light.ambient = glm::vec3(.05f);
    std::cout << "fog cost at 1672x941, median of 300 frames after 60, ms\n" << std::fixed << std::setprecision(3);
    for (const auto& tier : tiers) {
        gpu::Quality q{.shadowResolution = 2048, .photometric = true};
        q.fogTile = tier.tile;
        q.fogSlices = tier.slices;
        q.benchmark = true;
        if (tier.pages) {
            q.shadowPages = 24;
            q.pageSize = 512;
        }
        const auto made = std::chrono::steady_clock::now();
        gpu::Pipeline pipeline(c.scene, {.width = 1672, .height = 941, .shaderDirectory = shaders, .repeatable = true}, q);
        const double setup = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - made).count();
        if (tier.pages)
            pipeline.setSunCascades(3, 40);
        auto fx = Check::shaded();
        if (tier.on)
            fx.fog = Check::medium(.05f, 1, .4f, 40);
        render::ViewInput view{.camera = player(), .width = 1672, .height = 941, .sampling = render::Sampling::temporal,
                               .jitter = true};
        view.camera.aspect = 1672.f / 941;
        std::vector<double> lightMs, sceneMs, gpuMs;
        double first = 0;
        for (int frame = 0; frame < 360; ++frame) {
            view.cut = frame == 0 || tier.cut; // A cut frame takes 8 samples per froxel.
            const auto start = std::chrono::steady_clock::now();
            pipeline.draw(view, light, fx);
            pipeline.benchmarkWait();
            if (frame == 0)
                first = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (frame < 60)
                continue;
            const auto sample = pipeline.benchmarkSample();
            lightMs.push_back(sample.lightMs);
            sceneMs.push_back(sample.sceneMs);
            gpuMs.push_back(sample.gpuMs);
        }
        const auto median = [](std::vector<double> v) {
            std::ranges::sort(v);
            return v[v.size() / 2];
        };
        const auto grid = tier.tile ? gpu::detail::fogGrid(1672, 941, tier.tile, tier.slices) : glm::uvec3(0);
        std::cout << "  " << tier.name << "  grid " << grid.x << "x" << grid.y << "x" << grid.z << "  light "
                  << median(lightMs) << "  scene " << median(sceneMs) << "  frame " << median(gpuMs) << "  (setup " << setup << ", first frame " << first
                  << " on the CPU clock)\n";
    }
}
#endif
} // namespace fogcheck
