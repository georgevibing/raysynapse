// SPDX-License-Identifier: MIT
#pragma once
// Focus blur on both players: kit-check --focus (Finish::defocus, docs/game-optics.md).
//
// A small lamp out of focus must turn into an even disc whose radius the lens formula gives and whose
// light is that of the sharp lamp. A sharp card in front of a blurred wall must keep every pixel and lend
// it no colour, and a blurred card in front of a sharp wall must thin out over its edge. The same picture
// must come from every resolve and output route, and a blur of zero must change nothing. focus.mjs reads
// the pictures.
#include "baked.hpp"

namespace focuscheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

enum Setup { compact, layered, native, scale67, samples };
enum Route { window, automatic, target, resized };
enum Scene { lamp, farWall, nearCard, slope, slanted, crisp, night, nightWall };

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::string lamps = "[]", equal = "[]", moving = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene;
    unsigned ball = 0, card = 0, wall = 0, stripes = 0, floor = 0;
    std::vector<unsigned> bars, lights;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<Setup> current;

    static constexpr float fov = .8f, sharpAt = 4;
    // Pixels a metre covers at this depth.
    static float scale(float depth) { return float(height) / (2 * std::tan(fov / 2) * depth); }

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        render::MeshBuilder b;
        const auto draw = [&](render::Geometry geometry, glm::vec3 glow, glm::vec3 place, const char* name) {
            const render::Material material{.name = name, .base = {0, 0, 0, 1}, .emissive = glow, .roughness = 1};
            return unsigned(b.mesh(b.geometry(std::move(geometry)), b.material(material), glm::translate(glm::mat4(1), place)).index());
        };
        ball = draw(render::sphere(1, 48, 24), glm::vec3(60), {0, 0, 0}, "Lamp");
        // A card of 1.6 by 1.2 metres, sharp or near, and walls that fill the view.
        card = draw(render::plane(1.6f, 1.2f), {.1f, .9f, .1f}, {0, 0, 0}, "Card");
        wall = draw(render::plane(60, 40), {.8f, .1f, .1f}, {0, 0, 0}, "Wall");
        stripes = draw(render::plane(30, 20), {.2f, .2f, .6f}, {0, 0, 0}, "Sharp wall");
        floor = draw(render::plane(60, 120), {.3f, .3f, .3f}, {0, 0, 0}, "Slope");
        for (int i = 0; i < 90; ++i) // As green as the wall, so green shows the card alone.
            bars.push_back(draw(render::plane(.12f, 20), {.1f, .1f, .8f}, {0, 0, 0}, "Bar"));
        for (int i = 0; i < 90; ++i)
            lights.push_back(draw(render::plane(.2f, .5f), i % 3 ? glm::vec3(5) : glm::vec3(6, 3, 1), {0, 0, 0}, "Light"));
        scene = b.finish();
        makeShots();
    }
    void place(unsigned draw, glm::vec3 at, float size = 1, bool lying = false, float lean = 0) {
        auto& node = scene.nodes[scene.draws[draw].node];
        node.local = glm::translate(glm::mat4(1), at) * glm::rotate(glm::mat4(1), lean, {0, 0, 1}) *
                     (lying ? glm::rotate(glm::mat4(1), -1.5707963f, {1, 0, 0}) : glm::mat4(1)) * glm::scale(glm::mat4(1), glm::vec3(size));
        node.visible = true;
    }
    void use(Setup setup) {
        if (pipeline && current == setup)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Quality q{.photometric = true};
        q.outputPass = true;
        q.focusBlur = setup != compact;
        if (setup == native)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == samples)
            q.sceneSamples = 4;
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
        current = setup;
    }
    struct Frame {
        Setup setup = layered;
        Scene scene = lamp;
        float defocus = 0;     // Radius in pixels at an endless distance.
        float depth = 8;       // Metres to what is out of focus.
        float side = 0;        // Pixels to the right.
        Route route = window;
    };
    void draw(const Frame& f) {
        use(f.setup);
        for (auto& node : scene.nodes)
            node.visible = false;
        if (f.scene == lamp)
            place(ball, {f.side / scale(f.depth), 0, -f.depth}, 3 / scale(f.depth)); // Three pixels in radius.
        if (f.scene == farWall)
            place(card, {0, 0, -sharpAt}), place(wall, {0, 0, -f.depth});
        if (f.scene == nearCard)
            place(card, {0, 0, -f.depth}), place(stripes, {0, 0, -sharpAt});
        if (f.scene == slanted)
            place(card, {0, 0, -f.depth}, 1, false, .2f), place(wall, {0, 0, -12});
        if (f.scene == crisp) {
            place(card, {0, 0, -sharpAt}, 1, false, .2f), place(wall, {0, 0, -12});
            for (std::size_t i = 0; i < bars.size(); ++i)
                place(bars[i], {(float(i) - 44.5f) * .24f, 0, -11.99f});
        }
        if (f.scene == night || f.scene == nightWall) {
            if (f.scene == night)
                place(card, {0, 0, -sharpAt}, 1, false, .2f);
            for (std::size_t i = 0; i < lights.size(); ++i) // Behind the left edge of the card.
                place(lights[i], {float(i % 9) * .45f - 4.4f, float(i / 9) * .9f - 4, -12});
        }
        if (f.scene == slope)
            place(floor, {0, -1, -60}, 1, true);
        scene.updateWorld();
        gpu::Lighting light;
        light.radiance = light.ambient = glm::vec3(0);
        light.clear = {0, 0, 0, 1};
        light.exposure = 1;
        gpu::Effects fx{.extent = 12, .indirect = 0};
        fx.reflections = 0;
        fx.shadows = false;
        fx.finish.focusDistance = sharpAt;
        fx.finish.defocus = f.defocus;
        fx.finish.maxBlurPixels = 128;
        if (f.route == automatic) // Limits that leave one gain: the one of a manual exposure of 1.
            fx.exposure = {.mode = gpu::ExposureMode::automatic, .minimum = -.2630344f, .maximum = -.2630344f, .seconds = 1 / 60.f};
        const render::Perspective lens{{0, 0, 0}, {0, 0, -1}, fov, float(width) / height, .1f, 200};
        const bool temporal = f.setup == native || f.setup == scale67;
        pipeline->reset();
        if (f.route == target) {
            const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
            pipeline->setTargets(std::span(&shape, 1));
        }
        for (int i = 0; i < (temporal ? 24 : 5); ++i) {
            if (f.route == resized && (i == 1 || i == 3))
                pipeline->resize(i == 1 ? 401 : width, i == 1 ? 307 : height);
            const bool small = f.route == resized && (i == 1 || i == 2);
            const render::ViewInput view{.camera = lens, .width = small ? 401 : width, .height = small ? 307 : height, .time = float(i) / 60,
                                         .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0};
            if (f.route == target) {
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                pipeline->renderTo(0, view, light, fx);
                pipeline->present(hud);
            } else {
                pipeline->draw(view, light, fx);
            }
        }
        if (f.route == target)
            pipeline->setTargets({});
        const auto want = f.defocus == 0          ? gpu::FocusTechnique::none
                          : f.setup == compact ? gpu::FocusTechnique::compact : gpu::FocusTechnique::layered;
        if (pipeline->focusBlur() != want)
            throw std::runtime_error("Pipeline::focusBlur does not say what was drawn");
    }

    void makeShots() {
        const auto shot = [&](std::string name, Frame f) { shots.push_back({std::move(name), [this, f] { draw(f); }}); };
        const auto list = [](std::string& to, const std::string& entry) {
            to.insert(to.size() - 1, (to.size() > 2 ? "," : "") + entry);
        };
        const auto pair = [&](const std::string& a, const std::string& b, int most) {
            list(equal, "[\"" + a + "\",\"" + b + "\"," + std::to_string(most) + "]");
        };
        shot("lamp-sharp", {});
        // At twice the sharp distance the radius is half of defocus. At half of it, all of it.
        for (const int radius : {6, 12, 24, 48, 64}) {
            const std::string of = std::to_string(radius);
            shot("lamp-far-" + of, {.defocus = 2.f * float(radius)});
            shot("lamp-near-" + of, {.defocus = float(radius), .depth = 2});
            for (const char* side : {"far-", "near-"})
                list(lamps, "[\"lamp-" + std::string(side) + of + "\",\"lamp-sharp\"," + of + "]");
        }
        for (int i = 0; i < 8; ++i) {
            const auto name = "lamp-move-" + std::to_string(i);
            shot(name + "-sharp", {.side = .25f * float(i)});
            shot(name, {.defocus = 32, .side = .25f * float(i)});
            list(moving, '"' + name + '"');
        }
        shot("wall-far-sharp", {.scene = farWall});
        shot("wall-far", {.scene = farWall, .defocus = 60, .depth = 12});
        shot("card-sharp", {.scene = nearCard, .depth = 2});
        shot("card-near", {.scene = nearCard, .defocus = 30, .depth = 2});
        shot("slope", {.scene = slope, .defocus = 40});
        // The same picture by every route, within the codes that each may differ.
        for (const auto& [name, route] : {std::pair{"automatic", automatic}, {"target", target}, {"resized", resized}}) {
            shot("card-" + std::string(name), {.scene = nearCard, .defocus = 30, .depth = 2, .route = route});
            pair("card-near", "card-" + std::string(name), 1);
        }
        shot("card-samples", {.setup = samples, .scene = nearCard, .defocus = 30, .depth = 2});
        for (const auto& [name, setup] : {std::pair{"native", native}, {"scale67", scale67}}) {
            shot("lamp-" + std::string(name), {.setup = setup, .defocus = 48});
            shot("lamp-" + std::string(name) + "-sharp", {.setup = setup});
            list(lamps, "[\"lamp-" + std::string(name) + "\",\"lamp-" + name + "-sharp\",24]");
            shot("wall-" + std::string(name), {.setup = setup, .scene = farWall, .defocus = 60, .depth = 12});
            shot("wall-" + std::string(name) + "-sharp", {.setup = setup, .scene = farWall, .depth = 12});
        }
        // A near edge that is only just out of focus, across the pixels and before a wall that blurs more.
        for (const auto& [name, setup] : {std::pair{"samples", samples}, {"native", native}, {"scale67", scale67}}) {
            shot("slant-" + std::string(name) + "-sharp", {.setup = setup, .scene = slanted, .depth = 3.5f});
            for (const int tenths : {10, 15, 20})
                shot("slant-" + std::string(name) + "-" + std::to_string(tenths),
                     {.setup = setup, .scene = slanted, .defocus = .7f * float(tenths), .depth = 3.5f});
        }
        // A sharp edge across the pixels, before a wall with bars that blur into one colour.
        for (const auto& [name, setup] : {std::pair{"samples", samples}, {"native", native}, {"scale67", scale67}}) {
            shot("crisp-" + std::string(name) + "-sharp", {.setup = setup, .scene = crisp});
            shot("crisp-" + std::string(name), {.setup = setup, .scene = crisp, .defocus = 40});
            // The card itself a little behind the sharp distance, by 1 and 1.5 pixels.
            shot("soft-" + std::string(name) + "-sharp", {.setup = setup, .scene = slanted, .depth = 4.5f});
            for (const int tenths : {10, 15})
                shot("soft-" + std::string(name) + "-" + std::to_string(tenths),
                     {.setup = setup, .scene = slanted, .defocus = .9f * float(tenths), .depth = 4.5f});
            shot("night-" + std::string(name) + "-wall", {.setup = setup, .scene = nightWall, .defocus = 40});
            shot("night-" + std::string(name), {.setup = setup, .scene = night, .defocus = 40});
        }
        // Without Quality::focusBlur: nothing changes at zero, and the compact filter draws the rest.
        shot("card-plain", {.setup = compact, .scene = nearCard, .depth = 2});
        pair("card-sharp", "card-plain", 0);
        shot("card-compact", {.setup = compact, .scene = nearCard, .defocus = 30, .depth = 2});
    }
    void draw(std::size_t i) { shots.at(i).draw(); }
    std::string describe() const {
        std::string names;
        for (const auto& s : shots)
            names += (names.empty() ? "\"" : ",\"") + s.name + '"';
        const auto card = [](float depth) {
            const float s = scale(depth);
            return "[" + std::to_string(width / 2.f - .8f * s) + "," + std::to_string(height / 2.f - .6f * s) + "," +
                   std::to_string(width / 2.f + .8f * s) + "," + std::to_string(height / 2.f + .6f * s) + "]";
        };
        return "{\"shots\":[" + names + "],\"lamps\":" + lamps + ",\"moving\":" + moving + ",\"equal\":" + equal +
               ",\"card\":" + card(sharpAt) + ",\"near\":" + card(2) + ",\"reads\":[]}";
    }
};
} // namespace focuscheck
