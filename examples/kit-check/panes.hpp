// SPDX-License-Identifier: MIT
#pragma once
// Blended surfaces under temporal antialiasing on both players: kit-check --panes
// (docs/lighting-motion.md, docs/reflections.md). Slanted bars stand behind a pane that lets half of
// the light through. Drawn at twice the exposure, the picture must equal the one without the pane,
// so the edges behind glass are as smooth as in the open. baked.mjs compares the shots.
#include "baked.hpp"
#include <raysynapse/render/emitter.hpp>

namespace panescheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

enum Setup { stock, native, scale67, four, reflecting };
enum Pane { none, plain, host, lobed };

struct Policy : render::ScenePolicy {
    unsigned lamp = UINT32_MAX;
    glm::vec3 centre{0};
    float radius = 0;
    mutable const render::FrameView* view = nullptr;
    void begin(const render::FrameView& v, const render::Frustum&) const { view = &v; }
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id == lamp)
            render::filterEmissiveSphere(style, *view, centre, radius);
    }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<std::array<std::string, 3>> equal;
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene;
    std::array<unsigned, 4> panes{};
    unsigned card = 0, lamp = 0, brass = 0, post = 0, front = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup current = stock;
    Policy policy;
    static constexpr float lampRadius = .004f;

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        const auto flat = [&](const char* name, glm::vec3 colour) {
            return b.material({.name = name, .base = glm::vec4(colour, 1), .unlit = true});
        };
        const auto draw = [&](render::Geometry geometry, render::MeshBuilder::MaterialId material, const glm::mat4& to) {
            return unsigned(b.mesh(b.geometry(std::move(geometry)), material, to).index());
        };
        (void)draw(render::plane(14, 9), flat("Wall", {.12f, .14f, .18f}), at({0, 0, -3}));
        for (int i = 0; i < 9; ++i) {
            const float light = .2f + .08f * float(i);
            const auto turned = glm::rotate(at({float(i) * .8f - 3.2f, 0, -2 + .1f * float(i)}), glm::radians(4.f * float(i) - 15), {0, 0, 1});
            (void)draw(render::plane(i % 2 ? .3f : .06f, 4), flat("Bar", {light, .8f * light, .5f}), turned);
        }
        // Black panes add no light of their own: no lamp, sky or environment is on.
        const auto black = [&](const char* name) {
            return render::Material{.name = name, .base = {0, 0, 0, .5f}, .roughness = 1, .blend = true, .reflection = 0};
        };
        auto shaded = black("Host pane"), sheen = black("Lobed pane");
        shaded.shader = 0;
        sheen.lobes.sheenColour = {.4f, .4f, .4f};
        sheen.lobes.sheenRoughness = .5f;
        panes[plain] = draw(render::plane(9, 6), b.material(black("Pane")), at({0, 0, 0}));
        panes[host] = draw(render::plane(9, 6), b.material(shaded), at({0, 0, 0}));
        panes[lobed] = draw(render::plane(9, 6), b.material(sheen), at({0, 0, 0}));
        card = draw(render::plane(1, 2), b.material({.name = "Card", .base = {.7f, .6f, .5f, .4f}, .blend = true, .unlit = true}), at({0, 0, 0}));
        lamp = draw(render::sphere(lampRadius, 12, 8), b.material({.name = "Lamp", .base = {0, 0, 0, 1}, .emissive = glm::vec3(40)}), at({0, 0, .5f}));
        // A polished wall behind clear glass, and a lit post on the near side for the glass to reflect.
        brass = draw(render::plane(9, 6), b.material({.name = "Brass", .base = {.9f, .7f, .4f, 1}, .roughness = .12f, .metallic = 1}), at({0, 0, -1}));
        front = draw(render::plane(9, 6), b.material({.name = "Glass", .base = {0, 0, 0, .1f}, .roughness = .05f, .blend = true}), at({0, 0, 0}));
        post = draw(render::box(.2f, 6, 1), flat("Post", {.9f, .8f, .6f}), at({1.2f, 0, .5f}));
        scene = b.finish();
        policy.lamp = lamp;
        policy.radius = lampRadius;
        makeShots();
    }

    void use(Setup setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Quality q{.photometric = true};
        q.shaders = {"plain"};
        q.lobes = setup != reflecting;
        if (setup == native || setup == reflecting)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == four)
            q.sceneSamples = 4;
        q.screenReflections = setup == reflecting;
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
        current = setup;
    }

    struct Frame {
        Setup setup = stock;
        Pane pane = none;
        float pan = 0;           // Metres the camera moves in a frame.
        glm::vec3 card{0};       // Where the see-through card is in the last frame.
        float cardStep = 0;      // Metres it moves in a frame.
        glm::vec3 lamp{0};
        float lampStep = 0;
        bool showCard = false, showLamp = false;
        float brass = 1; // Opacity the opaque wall behind the glass reports.
    };
    void render(const Frame& f) {
        use(f.setup);
        const auto show = [&](unsigned draw, bool on) { scene.nodes[scene.draws[draw].node].visible = on; };
        const auto place = [&](unsigned draw, glm::vec3 at) { scene.nodes[scene.draws[draw].node].local = glm::translate(glm::mat4(1), at); };
        const bool polished = f.setup == reflecting;
        for (unsigned kind = plain; kind <= lobed; ++kind)
            show(panes[kind], f.pane == Pane(kind));
        show(card, f.showCard);
        show(lamp, f.showLamp);
        show(brass, polished);
        show(front, polished);
        show(post, polished);
        scene.materials[scene.draws[brass].material].base.a = f.brass;
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = light.ambient = glm::vec3(0);
        light.exposure = f.pane == none ? 1.f : 2.f;
        gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = polished ? 1.f : 0.f};
        fx.shadows = false;
        constexpr int frames = 48;
        for (int i = 0; i < frames; ++i) {
            const float left = float(frames - 1 - i);
            const glm::vec3 eye(polished ? -1.2f : f.pan * -left, .2f, 5);
            place(card, f.card - glm::vec3(f.cardStep * left, 0, 0));
            policy.centre = f.lamp - glm::vec3(f.lampStep * left, 0, 0);
            place(lamp, policy.centre);
            scene.updateWorld();
            const render::ViewInput view{.camera = {eye, {0, 0, -1}, .8f, float(width) / height, .1f, 60}, .width = width, .height = height,
                                         .time = float(i) / 60, .sampling = render::Sampling::temporal, .cut = i == 0};
            pipeline->draw(view, light, fx, policy);
        }
    }

    void compare(const std::string& name, const Frame& a, const std::string& other, const Frame& b, int limit) {
        for (const auto& [shot, frame] : {std::pair{name, a}, std::pair{other, b}})
            if (std::ranges::none_of(shots, [&](const Shot& s) { return s.name == shot; }))
                shots.push_back({shot, [this, frame] { render(frame); }});
        equal.push_back({name, other, std::to_string(limit)});
    }
    void makeShots() {
        // Half of the light through each kind of pane, still and under a panning camera.
        for (const auto& [name, setup] : {std::pair{"stock", stock}, {"native", native}, {"scale67", scale67}, {"four", four}}) {
            const std::string base = name;
            compare(base + "-pane", {.setup = setup, .pane = plain}, base + "-open", {.setup = setup}, 3);
            compare(base + "-pane-pan", {.setup = setup, .pane = plain, .pan = .006f}, base + "-open-pan", {.setup = setup, .pan = .006f}, 3);
        }
        compare("native-host", {.setup = native, .pane = host}, "native-open", {.setup = native}, 3);
        compare("native-lobed", {.setup = native, .pane = lobed}, "native-open", {.setup = native}, 3);
        // A see-through card and a filtered lamp cross the view and leave it. No trail stays, and 24
        // frames later the edges they passed have settled again.
        const glm::vec3 outside{16.6f, .1f, .5f};
        compare("card-gone", {.setup = native, .card = outside, .cardStep = .5f, .showCard = true}, "native-open", {.setup = native}, 8);
        compare("lamp-gone", {.setup = native, .lamp = outside, .lampStep = .5f, .showLamp = true}, "native-open", {.setup = native}, 8);
        // An opaque wall that stores 254 of 255 is still opaque. It must not show what the glass reflects.
        compare("brass-254", {.setup = reflecting, .brass = 254.f / 255}, "brass-255", {.setup = reflecting}, 2);
    }

    void draw(std::size_t shot) { shots.at(shot).draw(); }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"reads":[],"refusals":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ']';
        text << "]}";
        return text.str();
    }
};
} // namespace panescheck
