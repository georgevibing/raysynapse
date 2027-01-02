// SPDX-License-Identifier: MIT
#pragma once
// Light layers, outlines and cutaways on both players: kit-check --marks (docs/many-lights.md,
// docs/outlines.md, docs/cutaways.md).
// Cards and balls in different layers stand under one lamp and one sun, and must take exactly the
// light of the ones that reach them. A card half behind another one shows its outline, whose place,
// width and colour follow from the camera. Shapes that a shader moves or cuts must have the outline
// of what the picture shows. A roof with a soft hole must show itself or what stands behind it at every
// pixel, in the share that the formula gives, and keep its shadow. baked.mjs compares the readings and
// pairs, marks.mjs the outlines and the holes.
#include "baked.hpp"

namespace markscheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

enum Setup { one, four, native, scale67, samples, pages, output, glossy };
enum Route { window, hdr, target };

struct Style {
    std::uint32_t layers = 1, outline = 0;
    bool cutaway = false;
};
struct Policy : render::ScenePolicy {
    std::vector<Style> styles;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.layers = styles[id].layers;
        style.outline = styles[id].outline;
        style.cutaway = styles[id].cutaway;
    }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    struct Read {
        std::string shot;
        glm::vec2 at;
        float value, tolerance;
        std::string note, of;
    };
    struct Mark {
        std::string shot, plain;
        float width;
        bool two; // The second card is there too.
    };
    struct Hole {
        std::string shot, closed, gone, mode;
        bool lens;
    };
    std::vector<Shot> shots;
    std::vector<Hole> holes;
    std::vector<Read> reads;
    std::vector<Mark> marks;
    std::vector<std::array<std::string, 2>> shapes;
    std::vector<std::array<std::string, 3>> equal;
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene;
    Policy policy;
    unsigned wall = 0, hero = 0, cover = 0, other = 0, thin = 0;
    std::array<unsigned, 5> cards{};
    enum Kind { ball, wave, cut, lobed, moved, kinds };
    std::array<unsigned, kinds> bodies{};
    enum Roof { stockRoof, hostRoof, piercedRoof, sheenRoof, paneRoof, litRoof, roofs };
    std::array<unsigned, roofs> covers{};
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<Setup> current;

    // Metres of the parallel camera, which shows 5 of them over the height.
    static constexpr float scale = float(height) / 5;
    static glm::vec2 pixel(glm::vec2 p) { return {width / 2.f + p.x * scale, height / 2.f - p.y * scale}; }
    static constexpr glm::vec4 heroPlace{-1.503f, .017f, 1.21f, 1.53f}, coverPlace{-1.6f, -.9f, 2.2f, 1.6f},
        otherPlace{1.8f, .31f, .97f, .83f};
    static constexpr float roofHeight = 2;
    static constexpr gpu::Cutaway opening{.position = {.31f, -.23f, 0}, .radius = 1.3f, .softness = .6f, .margin = .5f};
    static glm::vec2 cardAt(unsigned i) { return {(float(i) - 2) * 1.5f, 1.7f}; }

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        const auto draw = [&](render::Geometry geometry, render::Material material, glm::vec3 place) {
            return unsigned(b.mesh(b.geometry(std::move(geometry)), b.material(std::move(material)), at(place)).index());
        };
        const auto flat = [](const char* name, glm::vec3 colour) {
            return render::Material{.name = name, .base = glm::vec4(colour, 1), .unlit = true};
        };
        const render::Material matte{.name = "Card", .base = {.5f, .5f, .5f, 1}, .roughness = 1};
        auto host = matte, sheen = matte;
        host.shader = 0;
        sheen.lobes.sheenColour = {.3f, .3f, .3f};
        sheen.lobes.sheenRoughness = .5f;
        wall = draw(render::plane(12, 7), matte, {0, 0, -1});
        for (unsigned i = 0; i < cards.size(); ++i)
            cards[i] = draw(render::plane(1.2f, 1), i == 2 ? host : i == 3 ? sheen : matte, {cardAt(i), 0});
        const auto place = [&](glm::vec4 p, glm::vec3 colour, const char* name, float z, float cutoff = 0) {
            auto material = flat(name, colour);
            material.cutoff = cutoff;
            return draw(render::plane(p.z, p.w), material, {p.x, p.y, z});
        };
        hero = place(heroPlace, {.2f, .4f, .2f}, "Hero", 0);
        cover = place(coverPlace, {.1f, .1f, .3f}, "Cover", 1, .5f); // In the middle of the hole, and it must stay whole.
        other = place(otherPlace, {.3f, .1f, .1f}, "Other", 0);
        thin = place({1.8f, .31f, .4f, .4f}, {.3f, .3f, .1f}, "Sticker", .02f); // Within the margin.
        auto waving = flat("Wave", glm::vec3(1)), holes = waving, glossy = waving;
        waving.name = "Wave", waving.shader = 1, waving.displacement = .4f, waving.parameters = {.35f, 6, 0, .4f};
        holes.name = "Holes", holes.shader = 2, holes.cutoff = .5f, holes.doubleSided = true;
        glossy.lobes.sheenColour = {.3f, .3f, .3f};
        for (unsigned kind = 0; kind < kinds; ++kind)
            bodies[kind] = draw(render::sphere(1, 96, 48), kind == wave ? waving : kind == cut ? holes : kind == lobed ? glossy : flat("Ball", glm::vec3(1)),
                                {kind == moved ? 1.3f : .2f, .1f, 0});
        // Roofs over the whole picture, of every kind of program.
        const auto tiles = flat("Roof", {.6f, .3f, .1f});
        for (unsigned kind = 0; kind < roofs; ++kind) {
            auto roof = kind == litRoof ? matte : tiles;
            if (kind == hostRoof)
                roof.shader = 0;
            if (kind == piercedRoof)
                roof.shader = 2, roof.cutoff = .5f;
            if (kind == sheenRoof)
                roof.lobes.sheenColour = {.3f, .3f, .3f};
            if (kind == paneRoof)
                roof.blend = true, roof.base.a = .8f;
            covers[kind] = draw(render::plane(9, 6), roof, {0, 0, roofHeight});
        }
        scene = b.finish();
        // From the cover on they count as posed bodies. That mark shares a word with the one of a roof that opens.
        scene.deform.firstDraw = cover;
        scene.deform.firstVertex = *std::ranges::min_element(std::span(scene.indices).subspan(scene.draws[cover].firstIndex, scene.draws[cover].indexCount));
        policy.styles.resize(scene.draws.size());
        makeShots();
    }

    gpu::Quality quality(Setup setup) const {
        gpu::Quality q{.photometric = true};
        q.shaders = {"plain", "wave", "cut"};
        q.lobes = true;
        q.outlineSamples = setup == one ? 1 : 4;
        if (setup == native || setup == output)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == samples)
            q.sceneSamples = 4;
        if (setup == pages)
            q.shadowPages = 4, q.sunCascades = 2, q.sunDistance = 20;
        q.outputPass = setup == output;
        q.screenReflections = setup == glossy;
        q.fogTile = setup == four ? 16 : 0;
        return q;
    }
    void use(Setup setup) {
        if (pipeline && current == setup)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, quality(setup));
        current = setup;
    }
    void show(std::initializer_list<unsigned> ids) {
        for (unsigned id = 0; id < scene.draws.size(); ++id)
            scene.nodes[scene.draws[id].node].visible = std::ranges::find(ids, id) != ids.end();
        scene.updateWorld();
    }
    static render::Perspective flatLens() {
        render::Perspective c{{0, 0, 6}, {0, 0, -1}, .8f, float(width) / height, .1f, 40};
        c.orthoHeight = 5;
        return c;
    }

    // --- Light layers: exposed linear light at the middle of each card.
    struct Lights {
        bool lamp = false, sun = false, fog = false;
        std::uint32_t lampLayers = render::lights::EVERY_LAYER, sunLayers = render::lights::EVERY_LAYER;
    };
    void lit(Setup setup, const Lights& on) {
        use(setup);
        show({wall, cards[0], cards[1], cards[2], cards[3], cards[4]});
        constexpr std::array<std::uint32_t, 5> layers{1, 2, 3, 3, 0x8002};
        policy.styles.assign(policy.styles.size(), {});
        for (unsigned i = 0; i < cards.size(); ++i)
            policy.styles[cards[i]].layers = layers[i];
        std::vector<render::lights::Light> lamps;
        if (on.lamp)
            lamps.push_back({.position = {0, 1, 4}, .range = 30, .intensity = glm::vec3(30), .layers = on.lampLayers});
        pipeline->setLights(lamps);
        gpu::Lighting light;
        light.direction = {.3f, .4f, 1};
        light.radiance = glm::vec3(on.sun ? 1.f : 0.f);
        light.ambient = glm::vec3(0);
        light.layers = on.sunLayers;
        light.exposure = 1;
        gpu::Effects fx{.extent = 12, .indirect = 0};
        fx.reflections = 0;
        if (on.fog)
            fx.fog = {.extinction = .05f, .distance = 20};
        else
            fx.measurement = gpu::Measurement::exposed;
        pipeline->reset();
        const render::ViewInput view{.camera = flatLens(), .width = width, .height = height, .cut = true};
        for (int i = 0; i < 2; ++i)
            pipeline->draw(view, light, fx, policy);
    }

    // --- Outlines.
    struct Frame {
        Setup setup = one;
        Route route = window;
        bool marked = true, two = false;
        float width = 3;
        int frames = 1;
    };
    gpu::Effects effects() const {
        gpu::Effects fx{.extent = 12, .indirect = 0};
        fx.reflections = 0;
        fx.shadows = false;
        return fx;
    }
    void present(const Frame& f, const render::ViewInput& view, const gpu::Lighting& light, const gpu::Effects& fx, bool first) {
        if (first && f.setup == output)
            pipeline->setOutput(f.route == hdr ? gpu::Output{.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203} : gpu::Output{});
        if (f.route == target) {
            const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
            if (first)
                pipeline->setTargets(std::span(&shape, 1));
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->renderTo(0, view, light, fx, policy);
            pipeline->present(hud);
            return;
        }
        if (first)
            pipeline->setTargets({});
        pipeline->draw(view, light, fx, policy);
    }
    void outlined(const Frame& f) {
        use(f.setup);
        if (f.two)
            show({wall, hero, cover, other, thin});
        else
            show({wall, hero, cover});
        policy.styles.assign(policy.styles.size(), {});
        policy.styles[hero].outline = 1;
        policy.styles[other].outline = 7;
        pipeline->setLights({});
        gpu::Lighting light;
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(.3f);
        light.exposure = 1;
        auto fx = effects();
        if (f.marked) {
            fx.outlines[0] = {.line = {1, .5f, .1f, 1}, .hiddenLine = {.1f, .6f, 1, 1}, .hiddenFill = {.1f, .6f, 1, .5f}, .width = f.width};
            fx.outlines[6] = {.line = {.9f, .9f, .9f, 1}, .fill = {1, 1, 0, .25f}, .width = f.width};
        }
        const bool temporal = f.setup == native || f.setup == scale67 || f.setup == output;
        for (int i = 0; i < f.frames; ++i) {
            const render::ViewInput view{.camera = flatLens(), .width = width, .height = height, .time = float(i) / 60,
                                         .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0};
            present(f, view, light, fx, i == 0);
        }
        const auto state = pipeline->outlineState();
        const unsigned draws = f.marked ? 1u + f.two : 0u;
        if (state.draws != draws || (f.marked && state.samples != (f.setup == one ? 1u : 4u)) || (draws && !state.area.z))
            throw std::runtime_error("Pipeline::outlineState does not say what was drawn");
    }

    // --- Holes: a roof hides everything, but for a soft hole in front of one place.
    enum State { closed, open, gone };
    static render::Perspective steep() { return {{.4f, .5f, 6}, glm::normalize(glm::vec3(-.05f, -.1f, -1)), .8f, float(width) / height, .1f, 40}; }
    void roofed(Setup setup, Roof kind, State state, bool lens, bool sun) {
        use(setup);
        if (state == gone)
            show({wall, hero, cover, other});
        else
            show({wall, hero, cover, other, covers[kind]});
        policy.styles.assign(policy.styles.size(), {});
        policy.styles[covers[kind]].cutaway = true;
        pipeline->setLights({});
        gpu::Lighting light;
        light.direction = {.1f, .15f, 1};
        light.radiance = glm::vec3(sun ? 1.f : 0.f);
        light.ambient = glm::vec3(sun ? 0.f : .3f);
        light.exposure = 1;
        auto fx = effects();
        fx.reflections = setup == glossy ? 1.f : 0.f;
        fx.shadows = sun;
        if (sun)
            fx.measurement = gpu::Measurement::exposed;
        if (state == open)
            fx.cutaways[2] = opening;
        const bool temporal = setup == native || setup == scale67;
        if (setup == pages)
            pipeline->reset();
        const int frames = temporal ? 32 : 2;
        for (int i = 0; i < frames; ++i)
            pipeline->draw({.camera = lens ? steep() : flatLens(), .width = width, .height = height, .time = float(i) / 60,
                            .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0},
                           light, fx, policy);
    }

    // --- Shapes: what a body covers against what its fill covers, through a lens.
    void body(Kind kind, bool marked) {
        use(four);
        show({bodies[kind]});
        policy.styles.assign(policy.styles.size(), {});
        policy.styles[bodies[kind]].outline = 3;
        pipeline->setLights({});
        gpu::Lighting light;
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(40);
        light.exposure = 1;
        light.clear = {0, 0, 0, 1};
        auto fx = effects();
        if (marked)
            fx.outlines[2].fill = {1, 0, 1, 1};
        for (int i = 0; i < 2; ++i) {
            const render::Perspective lens{{.7f, .9f, 4}, glm::normalize(glm::vec3(-.12f, -.18f, -1)), .8f, float(width) / height, .1f, 40};
            pipeline->draw({.camera = lens, .width = width, .height = height, .time = .5f, .cut = i == 0}, light, fx, policy);
        }
    }

    void refuse() {
        std::string out = "[";
        const auto attempt = [&](const char* name, const char* expected, const std::function<void()>& run) {
            std::string message = "accepted";
            try {
                run();
            } catch (const std::invalid_argument& e) {
                message = e.what();
            }
            out += std::string(out.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","expected":")" + expected +
                   R"(","message":")" + message + "\"}";
        };
        pipeline.reset();
        current.reset();
        const gpu::Config small{.width = 64, .height = 64, .shaderDirectory = shaders, .canvas = canvas, .repeatable = true};
        const auto draw = [&](gpu::Quality q, const gpu::Effects& fx, Style style, const gpu::Lighting& light = {}) {
            gpu::Pipeline p(scene, small, std::move(q));
            policy.styles.assign(policy.styles.size(), style);
            p.draw({.camera = flatLens(), .width = 64, .height = 64}, light, fx, policy);
        };
        auto fx = effects();
        fx.outlines[0].line = glm::vec4(1);
        auto none = quality(one), three = none, forward = none;
        none.outlineSamples = 0;
        three.outlineSamples = 3;
        attempt("not reserved", "Quality::outlineSamples", [&] { draw(none, fx, {}); });
        attempt("three samples", "0, 1 or 4", [&] { draw(three, fx, {}); });
        attempt("eighth outline", "DrawStyle::outline", [&] { draw(forward, fx, {.outline = 8}); });
        attempt("seventeenth layer", "DrawStyle::layers", [&] { draw(forward, fx, {.layers = 1u << 16}); });
        attempt("sun layers", "lowest 16 bits", [&] { draw(forward, fx, {}, {.layers = 1u << 16}); });
        auto sharp = fx;
        sharp.cutaways[0].softness = 0;
        attempt("hard hole", "Effects::cutaways", [&] { draw(forward, sharp, {}); });
        auto wide = fx;
        wide.outlines[0].width = 300;
        attempt("wide line", "0.5 to 254", [&] { draw(forward, wide, {}); });
        policy.styles.assign(policy.styles.size(), {});
        refusals = out + "]";
    }

    void makeShots() {
        const auto shot = [&](std::string name, std::function<void()> run) { shots.push_back({std::move(name), std::move(run)}); };
        for (const auto& [name, setup] : {std::pair{"map", one}, {"pages", pages}, {"four", samples}}) {
            const std::string base = std::string(name) + "-";
            const auto add = [&](const char* what, Lights on) { shot(base + what, [this, setup, on] { lit(setup, on); }); };
            add("lamp", {.lamp = true});
            add("sun", {.sun = true});
            add("lamp-two", {.lamp = true, .lampLayers = 2});
            add("sun-two", {.sun = true, .sunLayers = 2});
            add("lamp-not-two", {.lamp = true, .lampLayers = ~2u});
            add("split", {.lamp = true, .sun = true, .lampLayers = 1, .sunLayers = 0x8000});
            add("none", {.lamp = true, .sun = true, .lampLayers = 0, .sunLayers = 0});
            // Cards are in layers 1, 2, 1 and 2, 1 and 2, 2 and 16. The wall is in the first.
            const auto read = [&](const char* what, unsigned card, const std::string& of) {
                const auto place = card < cards.size() ? pixel(cardAt(card)) : pixel({0, -1.5f});
                const std::string note = card < cards.size() ? "card " + std::to_string(card) : "wall";
                reads.push_back({base + what, place, of.empty() ? 0.f : 1.f, of.empty() ? 1e-6f : 1e-5f, note, of});
            };
            const std::string lamp = base + "lamp", sun = base + "sun";
            for (unsigned card = 0; card <= cards.size(); ++card) {
                const bool first = card != 1 && card != 4, second = card >= 1 && card <= 4;
                read("lamp-two", card, second ? lamp : "");
                read("sun-two", card, second ? sun : "");
                read("lamp-not-two", card, first || card == 4 ? lamp : "");
                read("split", card, card == 4 ? sun : first ? lamp : "");
                read("none", card, "");
            }
        }
        // The air is in the first layer: a lamp for the second leaves the fog as if it were off.
        shot("fog-lamp-two", [this] { lit(four, {.lamp = true, .fog = true, .lampLayers = 4}); });
        shot("fog-none", [this] { lit(four, {.fog = true}); });

        const auto mark = [&](const std::string& name, Frame f) {
            auto plain = f;
            plain.marked = false;
            shot(name + "-plain", [this, plain] { outlined(plain); });
            shot(name, [this, f] { outlined(f); });
            marks.push_back({name, name + "-plain", f.width, f.two});
        };
        mark("mark-one", {.setup = one});
        mark("mark-one-wide", {.setup = one, .width = 12});
        mark("mark-four", {.setup = four});
        mark("mark-two", {.setup = four, .two = true, .width = 5}); // More room than the images had.
        mark("mark-samples", {.setup = samples, .two = true});
        mark("mark-pages", {.setup = pages, .two = true});
        mark("mark-native", {.setup = native, .two = true, .frames = 24});
        mark("mark-scale67", {.setup = scale67, .two = true, .frames = 24});
        mark("mark-output", {.setup = output, .two = true, .frames = 24});
        mark("mark-hdr", {.setup = output, .route = hdr, .two = true, .frames = 24});
        mark("mark-target", {.setup = four, .route = target, .two = true});
        // A line must not shake with the samples of a still picture.
        shot("mark-native-next", [this] { outlined({.setup = native, .two = true, .frames = 25}); });
        equal.push_back({"mark-native", "mark-native-next", "3"});
        for (const auto& [name, kind] : {std::pair{"ball", ball}, {"wave", wave}, {"cut", cut}, {"lobed", lobed}, {"moved", moved}}) {
            const std::string base = std::string("shape-") + name;
            shot(base, [this, kind] { body(kind, false); });
            shot(base + "-fill", [this, kind] { body(kind, true); });
            shapes.push_back({base, base + "-fill"});
        }
        const auto hole = [&](const std::string& name, Setup setup, Roof kind, bool lens, const char* mode) {
            const std::string base = "cutaway-" + name;
            for (const auto& [state, end] : {std::pair{closed, "-closed"}, {gone, "-gone"}, {open, ""}})
                shot(base + end, [this, setup, kind, lens, state] { roofed(setup, kind, state, lens, false); });
            holes.push_back({base, base + "-closed", base + "-gone", mode, lens});
        };
        hole("map", one, stockRoof, false, "dots");
        hole("map-host", one, hostRoof, true, "dots");
        hole("map-pierced", one, piercedRoof, true, "dots");
        hole("map-sheen", one, sheenRoof, true, "dots");
        hole("map-pane", one, paneRoof, true, "even");
        hole("pages", pages, stockRoof, true, "dots");
        hole("pages-host", pages, hostRoof, false, "dots");
        hole("pages-pierced", pages, piercedRoof, true, "dots");
        hole("pages-sheen", pages, sheenRoof, true, "dots");
        hole("samples", samples, stockRoof, true, "samples");
        hole("samples-host", samples, hostRoof, true, "samples");
        hole("glossy", glossy, stockRoof, true, "dots");
        hole("glossy-host", glossy, hostRoof, true, "dots");
        hole("native", native, stockRoof, true, "temporal");
        hole("scale67-host", scale67, hostRoof, true, "temporal");
        // The hole lets the eye through and no light: the wall behind it stays in the shadow of the whole roof.
        for (const auto& [name, setup] : {std::pair{"map", one}, {"pages", pages}}) {
            const std::string base = std::string("cutaway-sun-") + name;
            shot(base, [this, setup] { roofed(setup, litRoof, open, false, true); });
            shot(base + "-closed", [this, setup] { roofed(setup, litRoof, closed, false, true); });
            shot(base + "-gone", [this, setup] { roofed(setup, litRoof, gone, false, true); });
            const auto middle = pixel({opening.position.x + .02f, opening.position.y}), aside = pixel({2.6f, -1.4f});
            reads.push_back({base, middle, 0, 1e-6f, "the wall through the hole", ""});
            reads.push_back({base, aside, 1, 1e-5f, "the roof beside the hole", base + "-closed"});
        }
        shot("refused", [this] {
            refuse();
            outlined({.setup = one, .marked = false});
        });
    }

    void draw(std::size_t shot) { shots.at(shot).draw(); }
    std::string describe() const {
        std::ostringstream text;
        const auto list = [&](const char* key, const auto& items, auto&& write) {
            text << ",\"" << key << "\":[";
            for (std::size_t i = 0; i < items.size(); ++i) {
                text << (i ? "," : "");
                write(items[i]);
            }
            text << ']';
        };
        const auto box = [](glm::vec4 p) {
            const auto low = pixel({p.x - p.z / 2, p.y + p.w / 2}), high = pixel({p.x + p.z / 2, p.y - p.w / 2});
            std::ostringstream out;
            out << '[' << low.x << ',' << low.y << ',' << high.x << ',' << high.y << ']';
            return out.str();
        };
        text << R"({"patches":[],"hero":)" << box(heroPlace) << R"(,"cover":)" << box(coverPlace) << R"(,"other":)" << box(otherPlace);
        list("shots", shots, [&](const Shot& s) { text << '"' << s.name << '"'; });
        list("equal", equal, [&](const auto& e) { text << R"([")" << e[0] << R"(",")" << e[1] << R"(",)" << e[2] << ']'; });
        list("shapes", shapes, [&](const auto& s) { text << R"([")" << s[0] << R"(",")" << s[1] << R"("])"; });
        list("reads", reads, [&](const Read& r) {
            text << R"({"shot":")" << r.shot << R"(","at":[)" << r.at.x << ',' << r.at.y << R"(],"value":)" << r.value
                 << R"(,"tolerance":)" << r.tolerance << R"(,"note":")" << r.note << R"(","of":")" << r.of << "\"}";
        });
        list("marks", marks, [&](const Mark& m) {
            text << R"({"shot":")" << m.shot << R"(","plain":")" << m.plain << R"(","width":)" << m.width << R"(,"two":)"
                 << (m.two ? "true" : "false") << '}';
        });
        const auto eye = steep().eye;
        const auto forward = steep().forward;
        text << R"(,"opening":{"position":[)" << opening.position.x << ',' << opening.position.y << ',' << opening.position.z << R"(],"radius":)"
             << opening.radius << R"(,"softness":)" << opening.softness << R"(,"margin":)" << opening.margin << R"(,"roof":)" << roofHeight
             << R"(,"eye":[)" << eye.x << ',' << eye.y << ',' << eye.z << R"(],"forward":[)" << forward.x << ',' << forward.y << ',' << forward.z
             << R"(],"fov":)" << steep().fovY << R"(,"height":5})";
        list("holes", holes, [&](const Hole& h) {
            text << R"({"shot":")" << h.shot << R"(","closed":")" << h.closed << R"(","gone":")" << h.gone << R"(","mode":")" << h.mode
                 << R"(","lens":)" << (h.lens ? "true" : "false") << '}';
        });
        // An HDR window on Direct3D 12 blends its HUD in linear light, a browser in display values.
#ifdef __EMSCRIPTEN__
        text << R"(,"linear":false)";
#else
        text << R"(,"linear":true)";
#endif
        text << R"(,"refusals":)" << refusals << '}';
        return text.str();
    }
};
} // namespace markscheck
