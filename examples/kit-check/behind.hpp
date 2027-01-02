// SPDX-License-Identifier: MIT
#pragma once
// What a host shader finds behind its surface, on both players: kit-check --behind (docs/shaders.md). A sheet of
// water lies over a beach and a wall. Its shader asks for the colour, the distance and the place behind each pixel,
// or works the same out from the planes. The two pictures must be equal. A sheet that shows the colour behind it
// must vanish. behind.slang has the scene again. baked.mjs compares the pairs.
#include "baked.hpp"
#include <raysynapse/device/transport.hpp>
#include <algorithm>
#include <map>

namespace behindcheck {
using namespace raysynapse;

enum Setup { stock, four, native, scale67, scale67four, paged, foggy, foggyFour, reversed, reversedFour, rich, richFour, fixed, alternate, bare, burning };
enum Look : int { clear = 0, metres = 1, place = 2, aside = 3, along = 4, nothing = 5, colour = 6, surface = 7, trap = 8, water = 9, flat = 10, soft = 11 };
enum Content : unsigned { planes = 1, things = 2, post = 4, pane = 8, second = 16, stand = 32, mirrored = 64, frosted = 128 };

struct Policy : render::ScenePolicy {
    unsigned first = 0, last = 0; // The sheets. They cast no shadow, solid or not.
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id >= first && id <= last)
            style.castsShadow = false;
    }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<std::array<std::string, 5>> equal; // Two shots, codes between them, channels that may stray and what baked.mjs must know.
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    unsigned width = bakedcheck::width, height = bakedcheck::height; // Any size of the same shape.
    bool software = false;                                           // Draws with the processor, on Windows.
    render::Scene scene;
    Policy policy;
    std::map<unsigned, std::vector<unsigned>> content;
    unsigned sheet = 0, lower = 0, standIn = 0, mirror = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto lying = [&](glm::vec3 p) { return glm::rotate(at(p), glm::radians(-90.f), {1, 0, 0}); };
        render::MeshBuilder b;
        const auto draw = [&](unsigned kind, render::Geometry geometry, render::Material material, const glm::mat4& to) {
            const auto id = unsigned(b.mesh(b.geometry(std::move(geometry)), b.material(std::move(material)), to).index());
            content[kind].push_back(id);
            return id;
        };
        const auto plain = [](const char* name, glm::vec3 base) { return render::Material{.name = name, .base = glm::vec4(base, 1), .unlit = true}; };
        const auto lit = [](const char* name, glm::vec3 base, float rough) { return render::Material{.name = name, .base = glm::vec4(base, 1), .roughness = rough}; };
        const float slope = std::atan(.35f);
        (void)draw(planes, render::plane(24, 24), plain("Beach", {.2f, .5f, .3f}), glm::rotate(at({0, -1.2f, 0}), slope, {0, 0, 1}) * glm::rotate(glm::mat4(1), glm::radians(-90.f), {1, 0, 0}));
        (void)draw(planes, render::plane(24, 12), plain("Wall", {.6f, .3f, .1f}), at({0, 0, -4}));
        // A lit scene with edges, a bright lamp and polish, for the sheet that must vanish.
        (void)draw(things, render::plane(24, 24), lit("Sand", {.6f, .5f, .35f}, .9f), glm::rotate(at({0, -1.2f, 0}), slope, {0, 0, 1}) * glm::rotate(glm::mat4(1), glm::radians(-90.f), {1, 0, 0}));
        (void)draw(things, render::plane(9, 3), lit("Quay", {.45f, .45f, .5f}, .7f), at({0, 0, -4}));
        for (int i = 0; i < 7; ++i)
            (void)draw(things, i % 2 ? render::sphere(.45f, 32, 20) : render::box(.5f, 1.6f, .5f),
                       lit("Stone", {.3f + .09f * float(i), .7f - .08f * float(i), .4f}, i % 3 ? .6f : .25f),
                       glm::rotate(at({float(i) - 3.f, -.7f + .25f * float(i % 3), -2.6f + .9f * float(i * 3 % 5)}), .5f * float(i), {.2f, 1, .1f}));
        (void)draw(things, render::sphere(.12f, 16, 12), {.name = "Lamp", .base = {0, 0, 0, 1}, .emissive = glm::vec3(20, 14, 6)}, at({-1.5f, -.3f, 1.2f}));
        (void)draw(post, render::box(.12f, 1.4f, .12f), plain("Post", {.9f, .02f, .02f}), at({.4f, .9f, 2}));
        render::Material glass{.name = "Pane", .base = {.8f, .9f, .85f, 1}, .roughness = .05f};
        glass.lobes.transmission = 1;
        (void)draw(pane, render::plane(1.8f, 1.4f), glass, at({-1, .8f, 2.2f}));
        // Three rough panes square to the camera, and white cards behind them.
        const auto eye = lens(0);
        const auto facing = [&](float right, float up, float away) {
            return glm::rotate(at(eye.eye + eye.forward * away + glm::vec3(right, 0, 0) + glm::cross(glm::vec3(1, 0, 0), eye.forward) * up), std::atan2(eye.forward.y, -eye.forward.z), {1, 0, 0});
        };
        for (int i = 0; i < 3; ++i) {
            glass.roughness = .25f + .25f * float(i);
            (void)draw(frosted, render::plane(1.4f, 2.4f), glass, facing(1.45f * float(i - 1), 0, 3));
        }
        for (int i = 0; i < 15; ++i)
            (void)draw(frosted, render::plane(.3f, .2f), plain("Card", {.9f, .9f, .9f}), facing(.8f * float(i % 5 - 2), .75f * float(i / 5 - 1), 5));
        render::Material own{.name = "Sheet", .base = {.5f, .5f, .5f, 1}, .roughness = .5f};
        own.shader = 1, own.doubleSided = true;
        lower = policy.first = draw(second, render::plane(8, 6.5f, 160, 130), own, lying({0, -.35f, -.25f}));
        sheet = policy.last = draw(0, render::plane(8, 6.5f, 160, 130), own, lying({0, 0, -.25f}));
        standIn = draw(stand, render::plane(8, 6.5f), plain("Stand-in", {.2f, .5f, .4f}), lying({0, 0, -.25f}));
        mirror = draw(mirrored, render::plane(5, 2), {.name = "Mirror", .base = {.9f, .9f, .9f, 1}, .roughness = .02f, .metallic = 1}, at({0, 1, -3.9f}));
        scene = b.finish();
        makeShots();
    }

    gpu::Quality quality(Setup setup) const {
        gpu::Quality q{.photometric = true};
        q.shaders = {"plain"};
        if (setup != bare)
            q.shaders.push_back("behind");
        q.lobes = setup == stock || setup == four || setup == native || setup == rich || setup == richFour;
        if (setup == four || setup == scale67four || setup == foggyFour || setup == reversedFour || setup == richFour)
            q.sceneSamples = 4;
        if (setup == native || setup == rich || setup == richFour)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67 || setup == scale67four)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == paged || setup == bare || setup == rich || setup == richFour)
            q.shadowPages = 4, q.sunCascades = 2, q.sunDistance = 20;
        if (setup == foggy || setup == foggyFour || setup == rich)
            q.fogTile = 8;
        if (setup == burning)
            q.volumes = 1, q.volumeCells = 1u << 15;
        q.reversedDepth = setup == reversed || setup == reversedFour;
        q.fixedMaterials = setup == fixed;
        if (setup == alternate)
            q.alternateRaster = gpu::RasterProfile{4, 512};
        if (setup == rich || setup == richFour)
            q.screenReflections = q.ambientOcclusion = q.contactShadows = q.outputPass = true;
        return q;
    }
    std::unique_ptr<gpu::Pipeline> make(const gpu::Quality& q, unsigned wide, unsigned high) {
        gpu::Config c{.width = wide, .height = high, .shaderDirectory = shaders, .debug = debug, .softwareAdapter = software, .repeatable = true};
        c.canvas = canvas;
        return std::make_unique<gpu::Pipeline>(scene, c, q);
    }

    struct Frame {
        Setup setup = stock;
        unsigned content = planes;
        std::optional<Look> look; // None hides the sheet.
        float amount = 0;
        bool worked = false;
        bool solid = false;
        std::optional<Look> under; // A second, solid sheet below the first.
        float tall = 0;            // Metres of an orthographic picture.
        float haze = 0;            // Lighting::fog, on the graphics card in one step.
        float mist = 0;            // Effects::fog.
        bool target = false;
        bool other = false; // Quality::alternateRaster.
        bool low = false;   // The camera a hand above the water.
        bool moves = false; // It moves to the side.
        bool leans = false; // It leans to the side by .3 radians.
        bool turned = false;    // The camera stands on its head.
        unsigned lines = 0;     // Of a picture of another size.
        bool shade = true; // Ambient occlusion, contact shadows and reflections where they are reserved.
    };
    render::Perspective lens(float tall) const {
        render::Perspective c{{0, 2.4f, 5}, glm::normalize(glm::vec3(0, -2.6f, -6)), .8f, float(width) / height, .1f, 60};
        c.orthoHeight = tall;
        return c;
    }
    std::optional<Setup> current;
    unsigned lines = 0; // Of the picture that the pipeline draws.
    bool waits = false; // A browser has yet to say whether it has memory for the flame.
    void render(const Frame& f) {
        const unsigned high = f.lines ? f.lines : height, wide = high * width / height;
        if (!pipeline || current != f.setup || lines != high || (f.setup == burning && !waits)) { // Every flame starts anew.
            pipeline.reset(); // One pipeline per window.
            for (const auto id : {sheet, lower})
                scene.materials[scene.draws[id].material].shader = f.setup == bare ? 0 : 1;
            pipeline = make(quality(f.setup), wide, high);
            current = f.setup;
            lines = high;
        }
        if (f.setup == alternate)
            (void)pipeline->selectRaster(f.other ? *quality(alternate).alternateRaster : gpu::RasterProfile{});
        for (const auto& [kind, draws] : content)
            for (const auto id : draws)
                scene.nodes[scene.draws[id].node].visible = (f.content & kind) != 0;
        const auto dress = [&](unsigned draw, const std::optional<Look>& look, float amount, bool solid) {
            scene.nodes[scene.draws[draw].node].visible = look.has_value();
            auto& m = scene.materials[scene.draws[draw].material];
            m.blend = !solid;
            m.parameters = {float(look.value_or(clear)), amount, f.tall, f.leans ? (f.worked ? 2.f : -2.f) : f.worked ? 1.f : 0.f};
            if (look == trap)
                m.parameters.z = 0;
        };
        dress(sheet, f.look, f.amount, f.solid);
        dress(lower, f.under, 0, true);
        scene.updateWorld();
        const bool full = f.setup == rich || f.setup == richFour, shade = full && f.shade;
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.35f, .8f, .5f));
        light.radiance = glm::vec3(2);
        light.ambient = glm::vec3(.25f, .3f, .4f);
        light.clear = {.3f, .45f, .7f, 1};
        light.exposure = 1;
        light.fogColor = {.25f, .3f, .4f};
        light.fogDensity = f.haze;
        gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = shade ? 1.f : 0.f};
        fx.shadows = (f.content & things) != 0;
        fx.fog.extinction = f.mist;
        fx.ambientOcclusion.enabled = shade;
        fx.contactShadows.enabled = shade;
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (f.target)
            pipeline->setTargets(std::span(&shape, 1));
        const bool temporal = f.setup == native || f.setup == scale67 || f.setup == scale67four || full || f.mist > 0 || f.setup == burning;
        const int frames = temporal ? 32 : 2;
        for (int i = 0; i < frames; ++i) {
            const bool jittered = temporal && f.setup != foggy && f.setup != foggyFour && f.setup != burning;
            if (f.look == water)
                scene.materials[scene.draws[sheet].material].parameters.y = 1 + float(i) / 60;
            auto camera = lens(f.tall);
            if (f.low)
                camera.eye = {.3f, .13f, 2.6f}, camera.forward = glm::normalize(glm::vec3(0, -.12f, -1));
            if (f.moves)
                camera.eye.x += .012f * float(i);
            if (f.turned)
                camera.up = -camera.up;
            if (f.leans) {
                const auto level = glm::normalize(glm::cross(camera.forward, glm::vec3(0, 1, 0)));
                camera.up = std::cos(.3f) * glm::cross(level, camera.forward) - std::sin(.3f) * level;
            }
            if (f.setup == burning) {
                const gpu::VolumeSource burner{.a = {-.6f, -.9f, -1.6f}, .b = {-.2f, -.9f, -1.6f}, .radius = .14f};
                const gpu::Volume fire{.lower = {-.9f, -1.1f, -2.1f}, .upper = {.1f, -.06f, -1.1f}, .sources = std::span(&burner, 1), .reset = i == 0};
                pipeline->setVolumes(std::span(&fire, 1), 1. / 30);
            }
            const render::ViewInput view{.camera = camera, .width = wide, .height = high, .time = 1 + float(i) / 60,
                                         .sampling = jittered ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0};
            if (f.target) {
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                pipeline->renderTo(0, view, light, fx, policy);
                pipeline->present(hud);
            } else
                pipeline->draw(view, light, fx, policy);
            const auto gas = pipeline->volumeState();
            waits = i == 0 && (gas.waiting || gas.hazeWaiting);
            if (waits)
                return;
        }
    }

    void compare(const std::string& name, const Frame& a, const std::string& other, const Frame& b, int limit, int edges = 0) {
        for (const auto& [shot, frame] : {std::pair{name, a}, std::pair{other, b}})
            if (std::ranges::none_of(shots, [&](const Shot& s) { return s.name == shot; }))
                shots.push_back({shot, [this, frame] { render(frame); }});
        const std::string size = a.lines ? "\"lines\":" + std::to_string(a.lines) : "";
        equal.push_back({name, other, std::to_string(limit), std::to_string(edges), "{" + size + (a.lines && b.turned ? "," : "") + (b.turned ? "\"turned\":true" : "") + "}"});
    }
    // Asked for against worked out.
    void ask(const std::string& name, Frame f, int limit, int edges = 0) {
        auto g = f;
        g.worked = true;
        compare(name, f, name + "-worked", g, limit, edges);
    }
    void look(const std::string& name, const Frame& f) { // To look at.
        shots.push_back({name, [this, f] { render(f); }});
    }
    void makeShots() {
        // A sheet that shows what is behind it must not be there.
        for (const auto& [name, setup] : {std::pair{"stock", stock}, {"four", four}, {"native", native}, {"scale67", scale67}, {"scale67-four", scale67four},
                                          {"paged", paged}, {"reversed", reversed}, {"reversed-four", reversedFour}, {"fixed", fixed}, {"rich", rich}, {"rich-four", richFour}}) {
            const std::string base = name;
            // The copy averages four samples, and frames, before the picture smooths its edges.
            const bool smooth = setup != stock && setup != paged && setup != reversed && setup != fixed;
            for (const bool solid : {false, true}) {
                // Solid water takes the occlusion and the reflections of what it hides.
                const Frame open{.setup = setup, .content = things, .shade = !solid};
                auto shown = open;
                shown.look = clear, shown.solid = solid;
                const bool other = solid && (setup == rich || setup == richFour);
                compare(base + (solid ? "-solid" : "-blended"), shown, base + (other ? "-open-plain" : "-open"), open, smooth ? 2 : 1, smooth ? 1500 : 0);
            }
        }
        for (const auto& [name, setup, haze, mist] : {std::tuple{"haze", stock, .12f, 0.f}, {"haze-four", four, .12f, 0.f}, {"mist", foggy, 0.f, .1f},
                                                      {"mist-four", foggyFour, 0.f, .1f}}) {
            const std::string base = name;
            const Frame open{.setup = setup, .content = things, .haze = haze, .mist = mist};
            auto shown = open;
            shown.look = clear, shown.solid = true;
            compare(base, shown, base + "-open", open, 2, setup == four || setup == foggyFour ? 1500 : 0);
        }
        // Fire below the sheet, a camera a hand above it and one that moves.
        for (const bool solid : {false, true}) {
            const std::string base = solid ? "-solid" : "-blended";
            const Frame fire{.setup = burning, .content = things}, low{.content = things, .low = true};
            auto lit = fire, near = low;
            lit.look = near.look = clear, lit.solid = near.solid = solid;
            compare("fire" + base, lit, "fire-open", fire, 2);
            compare("low" + base, near, "low-open", low, 1);
        }
        for (const auto& [name, setup] : {std::pair{"moving", native}, {"moving67", scale67}})
            compare(name, {.setup = setup, .content = things, .look = clear, .moves = true}, std::string(name) + "-open", {.setup = setup, .content = things, .moves = true}, 2, 1500);
        // Distances, places and colours, straight behind, aside and along a bent way.
        for (const auto& [name, setup, tall] : {std::tuple{"stock", stock, 0.f}, {"four", four, 0.f}, {"native", native, 0.f}, {"scale67", scale67, 0.f},
                                                {"reversed", reversed, 0.f}, {"flat", stock, 6.f}, {"flat-four", four, 6.f}}) {
            const std::string base = std::string(name) + "-";
            ask(base + "metres", {.setup = setup, .look = metres, .tall = tall}, 1);
            ask(base + "place", {.setup = setup, .look = place, .tall = tall}, 1);
            ask(base + "aside", {.setup = setup, .look = aside, .amount = 1, .tall = tall}, setup == scale67 ? 4 : 3);
            ask(base + "along", {.setup = setup, .look = along, .amount = .5f, .tall = tall}, setup == scale67 ? 8 : 5, 100); // The nearest pixel answers. A few at the edge of the water stray.
            ask(base + "bent", {.setup = setup, .look = along, .amount = 6, .tall = tall}, setup == scale67 ? 8 : 5, 100); // The nearest pixel answers. A few at the edge of the water stray.
            ask(base + "colour", {.setup = setup, .look = colour, .amount = -1, .tall = tall}, 1);
            ask(base + "surface", {.setup = setup, .look = surface, .tall = tall}, 2);
            ask(base + "soft", {.setup = setup, .look = soft, .amount = .03f, .tall = tall}, 2);
        }
        // A blur stays where it is, also where the size of the picture does not halve evenly: in a host shader, and in rough glass,
        // whose picture must be the same upside down when the camera stands on its head.
        for (const unsigned size : {360u, 540u, 810u, 1080u}) {
            const auto end = std::to_string(size);
            if (size != 540)
                ask("soft-" + end, {.look = soft, .amount = .03f, .lines = size}, 2);
            compare("frosted-" + end, {.content = planes | frosted, .lines = size}, "frosted-turned-" + end, {.content = planes | frosted, .turned = true, .lines = size}, 1, 100);
        }
        // A post covers what the bent way meets. The beach goes on behind it, as it does without the post.
        for (const auto& [name, setup, tall, leans] : {std::tuple{"cover", stock, 0.f, false}, {"cover-four", four, 0.f, false}, {"cover-scale67", scale67, 0.f, false},
                                                       {"cover-flat", stock, 6.f, false}, {"cover-leaning", stock, 0.f, true}})
            ask(name, {.setup = setup, .content = planes | post, .look = along, .amount = 6, .tall = tall, .leans = leans}, setup == scale67 ? 8 : 5, 100);
        ask("nothing", {.content = 0, .look = nothing}, 0);
        ask("nothing-flat", {.content = 0, .look = nothing, .tall = 6}, 0);
        // What stands in front of the sheet does not show in it.
        ask("trap", {.content = planes | post, .look = trap, .amount = .06f}, 0);
        ask("trap-far", {.content = planes | post, .look = trap, .amount = -.25f}, 0);
        ask("trap-four", {.setup = four, .content = planes | post, .look = trap, .amount = .06f}, 0);
        // Of two solid sheets the near one shows the solid scene without the other. A blended one shows it.
        compare("two-solid", {.content = things, .look = clear, .solid = true, .under = water}, "stock-open", {.content = things}, 1);
        compare("two", {.content = things, .look = clear, .under = water}, "one", {.content = things, .under = water}, 1);
        // Glass in front shows the sheet as it shows a stock surface.
        // One pixel may fall on the other side of the border between two bands, where cards round differently.
        compare("glass", {.content = planes | pane, .look = flat, .solid = true}, "glass-stock", {.content = planes | pane | stand}, 1, 3);
        compare("target", {.setup = native, .content = things, .look = clear, .target = true}, "target-open", {.setup = native, .content = things, .target = true}, 2, 1500);
        compare("alternate", {.setup = alternate, .content = things, .look = clear, .solid = true}, "alternate-open", {.setup = alternate, .content = things}, 1);
        compare("alternate-four", {.setup = alternate, .content = things, .look = clear, .solid = true, .other = true}, "alternate-four-open", {.setup = alternate, .content = things, .other = true}, 2, 1500);
        // A shader that nothing uses changes nothing.
        compare("unused", {.setup = paged, .content = things}, "bare", {.setup = bare, .content = things}, 0);
        look("water", {.setup = native, .content = things, .look = water, .solid = true});
        look("water-blended", {.setup = scale67, .content = things, .look = water});
        look("water-rich", {.setup = rich, .content = things | post | pane, .look = water, .solid = true});
        look("water-mirrored", {.setup = rich, .content = things | mirrored, .look = water, .solid = true});
        look("water-low", {.setup = native, .content = things | post, .look = water, .solid = true, .low = true});
        look("water-moving", {.setup = scale67, .content = things | post, .look = water, .solid = true, .moves = true});
        look("water-fire", {.setup = burning, .content = things, .look = water, .solid = true});
        look("water-mist", {.setup = foggy, .content = things | post, .look = water, .solid = true, .mist = .1f});
    }

    // Whether the page has to call it again, after a browser had time to answer. That happens before the second frame only.
    bool draw(std::size_t shot) {
        shots.at(shot).draw();
        return waits;
    }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"reads":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ',' << equal[i][3] << ',' << equal[i][4] << ']';
        text << R"(],"refusals":)" << refusals << '}';
        return text.str();
    }
};
} // namespace behindcheck
