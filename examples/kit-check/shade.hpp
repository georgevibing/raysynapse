// SPDX-License-Identifier: MIT
#pragma once
// Body shade on both players: kit-check --shade (docs/body-shade.md). Two bodies made of capsules
// stand over a white floor and in front of a white wall. Nothing draws them, so every reading can
// be compared with the CPU formulas of raysynapse/render/body-shade.hpp. baked.mjs reads the shots.
// Last come the contact shadows of lamps (docs/contact-shadows.md): three small boxes on the three floors
// and a bracket at a lamp, all of them missing in the shadow maps.
#include "baked.hpp"
#include <raysynapse/render/body-shade.hpp>

namespace shadecheck {
using namespace raysynapse;
using bakedcheck::Read, bakedcheck::width, bakedcheck::height;
inline constexpr float albedo = .5f, wallZ = -2;
inline constexpr glm::vec3 ambient{.6f, .5f, .4f}, up{0, 1, 0}, out{0, 0, 1};

inline render::Perspective above() {
    const glm::vec3 eye(0, 4, 6);
    return {eye, glm::normalize(glm::vec3(0, .5f, -.4f) - eye), .75f, float(width) / height, .1f, 60};
}
// A mirror on the floor shows the wall.
inline render::Perspective low() {
    const glm::vec3 eye(0, 1.5f, 5);
    return {eye, glm::normalize(glm::vec3(0, 0, .3f) - eye), .9f, float(width) / height, .1f, 60};
}

enum Setup { stock, pages, four, occluded, distant, baked, mirrored, foggy, glowing, traced, contacts, contactsFour, contactsReversed };

// What no shadow map holds: every draw from the first one on.
struct NoMap : render::ScenePolicy {
    unsigned first = 0;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const { style.castsShadow = style.castsShadow && id < first; }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<Read> reads;
    std::vector<std::array<std::string, 4>> equal;
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene;
    unsigned mirrorDraw = 0, panelDraw = 0, contactDraw = 0;
    materials::Environment environment;
    gpu::ReflectionPlane surface{{0, .01f, .4f}, {0, 1, 0}, {1, 0, 0}, {3, 2}, .5f};
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup current = stock;
    std::vector<render::shade::Capsule> bodies;

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto flat = [&](glm::vec3 p) { return glm::rotate(at(p), -glm::half_pi<float>(), {1, 0, 0}); };
        render::MeshBuilder b;
        const auto white = b.material({.name = "White", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        const auto shaded = b.material({.name = "Host", .base = {albedo, albedo, albedo, 1}, .roughness = 1, .shader = 0});
        render::Material cloth{.name = "Lobes", .base = {albedo, albedo, albedo, 1}, .roughness = 1};
        cloth.lobes.specular = .5f;
        const auto lobes = b.material(cloth);
        const auto glossy = b.material({.name = "Mirror", .base = {.95f, .95f, .95f, 1}, .roughness = .05f, .metallic = 1});
        // The floor has a stock, a host shader and a lobed part side by side.
        (void)b.mesh(b.geometry(render::plane(4, 8)), white, flat({0, 0, 1}));
        (void)b.mesh(b.geometry(render::plane(4, 8)), shaded, flat({4, 0, 1}));
        (void)b.mesh(b.geometry(render::plane(4, 8)), lobes, flat({-4, 0, 1}));
        (void)b.mesh(b.geometry(render::plane(12, 5)), white, at({0, 2.5f, wallZ}));
        mirrorDraw = unsigned(b.mesh(b.geometry(render::plane(6, 4)), glossy, flat({0, .01f, .4f})).index());
        // Out of sight above the picture. Only its light shows.
        const auto glow = b.material({.name = "Panel", .base = {0, 0, 0, 1}, .emissive = glm::vec3(12)});
        panelDraw = unsigned(b.mesh(b.geometry(render::box(panelSize, .04f, panelSize)), glow, at(panelAt)).index());
        // One caster for each lamp of contactLamp(), then the bracket below the last of them.
        contactDraw = panelDraw + 1;
        // The last box stands on the other side of its lamp, or it would hide its own shadow.
        for (const float x : {-2.45f, .55f, 2.45f})
            (void)b.mesh(b.geometry(render::box(.2f, .15f, .3f)), white, at({x, .075f, 1.6f}));
        (void)b.mesh(b.geometry(render::box(.04f, .01f, .1f)), white, at(contactLamp(2).position + glm::vec3(.05f, -.12f, 0)));
        scene = b.finish();
        environment = materials::bakeEnvironment(1, 1, std::array{glm::vec3(.5f)}, 64, 64);
        // One body stands on two legs near the wall. The other lies across all three floor parts.
        bodies = {{{-.2f, .06f, -1}, .07f, {-.15f, .9f, -1}, 1}, {{.2f, .06f, -.9f}, .07f, {.15f, .9f, -1}, 1},
                  {{0, .95f, -1}, .16f, {0, 1.45f, -1}, 1},      {{0, 1.7f, -1}, .11f, {0, 1.7f, -1}, 1},
                  {{-3, .4f, .8f}, .12f, {0, .4f, .8f}, 2},      {{0, .4f, .8f}, .12f, {3, .6f, .8f}, 2}};
        makeShots();
    }

    static render::lights::Light lamp(int which) {
        render::lights::Light light;
        light.position = which ? glm::vec3(3, 3, 3) : glm::vec3(-2.5f, 2.5f, 1.5f);
        light.intensity = glm::vec3(which ? 14.f : 9.f);
        return light;
    }
    // A low lamp over the lobes, the stock floor and the host shader, each out of reach of the others.
    static render::lights::Light contactLamp(int which) {
        render::lights::Light light;
        light.position = glm::vec3(3 * float(which) - 3, .6f, 1.6f);
        light.range = 2;
        light.intensity = glm::vec3(2);
        return light;
    }
    static constexpr float panelSize = 1.2f;
    static constexpr glm::vec3 panelAt{-1.2f, 3.6f, .6f};
    // How much of the panel a place sees behind the bodies. The panel is a lamp as wide as it looks.
    static float openPanel(std::span<const render::shade::Capsule> list, glm::vec3 p) {
        const auto to = panelAt - glm::vec3(0, .02f, 0) - p;
        auto o = options();
        o.softness = std::sqrt(panelSize * panelSize * to.y / std::pow(glm::length(to), 3.f) / glm::pi<float>());
        return render::shade::openLamp(list, p, p + to, o);
    }
    static render::shade::Options options() { return {.softness = .15f, .reach = 3}; }

    void use(Setup setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Quality q{.photometric = true, .bakedLight = setup == baked};
        q.shaders = {"plain"};
        q.lobes = true;
        const bool touching = setup == contacts || setup == contactsFour || setup == contactsReversed;
        if (setup == pages || touching)
            q.shadowPages = 24;
        q.contactShadows = touching;
        q.reversedDepth = setup == contactsReversed;
        if (setup == four || setup == contactsFour)
            q.sceneSamples = 4;
        if (setup == occluded)
            q.ambientOcclusion = q.outputPass = true;
        if (setup == distant)
            q.environment = &environment;
        if (setup == foggy)
            q.fogTile = 16;
        if (setup == glowing || setup == traced) {
            q.diffuseGrid = q.outputPass = true;
            q.ambientOcclusion = setup == traced;
        }
        if (setup == mirrored) {
            q.screenReflections = true;
            q.reflectionPlanes = {&surface, 1};
        }
        scene.baked.clear();
        if (setup == baked)
            scene.baked.assign(scene.vertices.size(), render::bakeLight({0, .2f, 0}, .5f));
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
        current = setup;
    }

    struct Frame {
        Setup setup = stock;
        std::vector<render::shade::Capsule> bodies;
        glm::vec3 fill = ambient;
        std::vector<render::lights::Light> lights;
        bool measured = true;
        render::shade::Options options = Check::options();
        unsigned lamps = 0; // How many get contact shadows.
        float length = gpu::ContactShadows{}.length;
        glm::vec3 sun{0};
        glm::vec3 sunDirection = glm::normalize(glm::vec3(.1f, 1, .1f));
        bool keep = false; // Draw with the lamps and the shadows that are set.
    };
    void render(const Frame& f) {
        use(f.setup);
        scene.nodes[scene.draws[mirrorDraw].node].visible = f.setup == mirrored;
        const bool panel = f.setup == glowing || f.setup == traced;
        scene.nodes[scene.draws[panelDraw].node].visible = panel;
        const bool touching = f.setup == contacts || f.setup == contactsFour || f.setup == contactsReversed;
        for (unsigned i = 0; i < 4; ++i)
            scene.nodes[scene.draws[contactDraw + i].node].visible = touching;
        NoMap policy;
        policy.first = contactDraw;
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = f.sun;
        light.direction = f.sunDirection;
        light.ambient = f.fill;
        gpu::Effects fx{.extent = 12, .indirect = 0, .feedback = 0, .reflections = f.setup == mirrored ? 1.f : 0.f, .samples = 1};
        fx.contactShadows = {.enabled = f.lamps > 0, .length = f.length, .lamps = f.lamps};
        fx.ambientOcclusion.enabled = f.setup == occluded || f.setup == traced;
        if (panel) {
            fx.indirect = 1;
            fx.diffuseLight = gpu::DiffuseLight::probes;
            fx.ambientOcclusion.quality = f.setup == traced ? gpu::OcclusionQuality::traced : gpu::OcclusionQuality::medium;
        }
        if (f.setup == foggy) {
            fx.fog.extinction = .05f;
        }
        if (f.setup == distant)
            fx.environmentScale = 1;
        if (f.measured) {
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = 1;
        }
        if (!f.keep)
            pipeline->setLights(f.lights);
        // The first lamp casts a real shadow here, so it takes no body shade.
        if (f.setup == pages)
            pipeline->setShadowPages(f.lights.empty() ? render::shadows::Options{} : render::shadows::Options{.lights = {0}});
        if (!f.keep && touching) {
            render::shadows::Options every{.divisions = 1};
            for (unsigned i = 0; i < f.lights.size(); ++i)
                every.lights.push_back(i);
            pipeline->setShadowPages(every);
        }
        pipeline->setBodyShade(f.bodies, f.options);
        const render::ViewInput view{.camera = f.setup == mirrored ? low() : above(), .width = width, .height = height,
                                     .sampling = render::Sampling::single, .jitter = false, .cut = false};
        for (int i = 0; i < (panel ? 60 : f.setup == mirrored || f.setup == occluded ? 4 : 1); ++i)
            pipeline->draw(view, light, fx, policy);
        if (pipeline->contactShadows() != (f.lamps > 0))
            throw std::runtime_error("Contact shadows report the wrong active state");
        if (pipeline->contactLamps() != f.lamps)
            throw std::runtime_error("Contact shadows report other lamps than they were given");
        const auto stats = pipeline->bodyShadeStats();
        if (stats.capsules != f.bodies.size() || (stats.bodies == 0) != f.bodies.empty())
            throw std::runtime_error("Body shade reports other bodies than it was given");
    }

    static glm::vec2 pixel(glm::vec3 p, const render::Perspective& camera) {
        const auto projected = camera.project(p);
        if (!projected)
            throw std::logic_error("Read point outside the view");
        return projected->uv * glm::vec2(width, height);
    }
    // Points on the floor and the wall: under the legs, beside them, under the lying body, far away.
    struct Point {
        glm::vec3 at, normal;
        const char* note;
    };
    static std::vector<Point> points() {
        return {{{0, 0, -.95f}, up, "between the legs"}, {{.45f, 0, -.8f}, up, "beside a leg"}, {{0, 0, -.2f}, up, "in front"},
                {{.4f, 0, 1.1f}, up, "near the lying body"}, {{2.6f, 0, 1}, up, "host shader"}, {{-2.6f, 0, 1.1f}, up, "lobes"},
                {{.1f, 1.2f, wallZ}, out, "wall behind the trunk"}, {{1.6f, .9f, wallZ}, out, "wall beside"}, {{1.2f, 0, 2.6f}, up, "far"}};
    }
    // Every program must dim the light from all around by the same share.
    void sky(const std::string& name, Setup setup, float tolerance = .012f) {
        const auto fill = setup == distant ? glm::vec3(0) : ambient;
        shots.push_back({name + "-off", [this, setup, fill] { render({.setup = setup, .fill = fill}); }});
        shots.push_back({name, [this, setup, fill] { render({.setup = setup, .bodies = bodies, .fill = fill}); }});
        for (const auto& p : points())
            reads.push_back({name, pixel(p.at, above()), render::shade::openSky(bodies, p.at, p.normal, options()), tolerance, p.note, name + "-off"});
    }
    void lamps(const std::string& name, Setup setup) {
        for (const int which : {0, 1}) {
            const auto shot = name + "-" + std::to_string(which);
            const std::vector lights{lamp(0), lamp(1)};
            auto alone = lights;
            alone[std::size_t(1 - which)].intensity = glm::vec3(0);
            shots.push_back({shot + "-off", [this, setup, alone] { render({.setup = setup, .fill = glm::vec3(0), .lights = alone}); }});
            shots.push_back({shot, [this, setup, alone] { render({.setup = setup, .bodies = bodies, .fill = glm::vec3(0), .lights = alone}); }});
            for (const auto& p : points()) {
                const bool page = setup == pages && which == 0;
                const float open = page ? 1 : render::shade::openLamp(bodies, p.at, lamp(which).position, options());
                // A reading averages three pixels each way. Keep it off the edge of a mark.
                float low = 1, high = 0;
                for (const float x : {-.02f, .02f})
                    for (const float y : {-.02f, .02f}) {
                        const auto q = p.at + (p.normal == up ? glm::vec3(x, 0, y) : glm::vec3(x, y, 0));
                        const float v = page ? 1 : render::shade::openLamp(bodies, q, lamp(which).position, options());
                        low = std::min(low, v), high = std::max(high, v);
                    }
                reads.push_back({shot, pixel(p.at, above()), open < .005f ? 0 : open, open < .005f ? .02f : .015f + (high - low) / open,
                                 p.note, shot + "-off"});
            }
        }
    }

    void makeShots() {
        const std::vector both{lamp(0), lamp(1)};
        shots.push_back({"never", [this, both] { render({.lights = both, .measured = false}); }});
        shots.push_back({"cleared", [this, both] {
            render({.bodies = bodies, .lights = both, .measured = false});
            render({.lights = both, .measured = false});
        }});
        equal.push_back({"never", "cleared", "0", "0"});
        // A body out of reach changes nothing, and the fog still finds its lamps in front of the list.
        shots.push_back({"fog-off", [this, both] { render({.setup = foggy, .lights = both, .measured = false}); }});
        shots.push_back({"fog-behind", [this, both] {
            render({.setup = foggy, .bodies = {{{0, 1, 40}, .2f, {0, 2, 40}, 1}}, .lights = both, .measured = false});
        }});
        equal.push_back({"fog-off", "fog-behind", "0", "0"});
        sky("sky", stock);
        sky("sky-pages", pages);
        sky("sky-msaa", four);
        sky("sky-baked", baked);
        sky("environment", distant);
        sky("occlusion", occluded, .03f);
        lamps("lamp", stock);
        lamps("lamp-pages", pages);
        // A glowing panel in probe light. Each point sees part of it behind the bodies.
        for (const auto setup : {glowing, traced}) {
            const std::string name = setup == traced ? "panel-traced" : "panel";
            shots.push_back({name + "-off", [this, setup] { render({.setup = setup, .fill = glm::vec3(0)}); }});
            shots.push_back({name, [this, setup] { render({.setup = setup, .bodies = bodies, .fill = glm::vec3(0)}); }});
            auto places = points();
            places.insert(places.end(), {{{.15f, 0, .83f}, up, "shadow of the lying body"}, {{.15f, 0, 1.0f}, up, "its near edge"},
                                         {{.15f, 0, .66f}, up, "its far edge"}, {{2.5f, 0, .84f}, up, "shadow on the host shader"},
                                         {{-2.66f, 0, .83f}, up, "shadow on lobes"}});
            for (const auto& p : places) {
                // Floor and wall return some light into the core of a shadow. Allow a fifth, no more.
                const float open = openPanel(bodies, p.at);
                reads.push_back({name, pixel(p.at, above()), std::max(open, .1f), open < .1f ? 1 : .1f, p.note, name + "-off"});
            }
        }
        // Half strength, and the wall as the planar mirror shows it.
        shots.push_back({"half", [this] {
            auto o = options();
            o.ambient = .5f;
            render({.bodies = bodies, .options = o});
        }});
        auto half = options();
        half.ambient = .5f;
        reads.push_back({"half", pixel({0, 0, -.95f}, above()), render::shade::openSky(bodies, {0, 0, -.95f}, up, half), .012f, "half strength", "sky-off"});
        // A patch of floor inside a capsule counts as the body's own surface under its other limb.
        const glm::vec3 patch(1.2f, 0, 2.6f);
        const std::vector<render::shade::Capsule> dressed{{patch - glm::vec3(0, .05f, 0), .3f, patch - glm::vec3(0, .05f, 0), 7},
                                                          {patch + glm::vec3(-.3f, .4f, 0), .14f, patch + glm::vec3(.3f, .4f, 0), 7}};
        for (const float self : {.5f, 1.f}) {
            const std::string name = self < 1 ? "own" : "own-full";
            auto o = options();
            o.self = self;
            shots.push_back({name, [this, dressed, o] { render({.bodies = dressed, .options = o}); }});
            for (const glm::vec3 p : {patch, patch + glm::vec3(.6f, 0, 0)})
                reads.push_back({name, pixel(p, above()), render::shade::openSky(dressed, p, up, o), .012f, p == patch ? "own surface" : "floor beside", "sky-off"});
        }
        shots.push_back({"mirror-off", [this] { render({.setup = mirrored}); }});
        shots.push_back({"mirror", [this] { render({.setup = mirrored, .bodies = bodies}); }});
        for (const glm::vec3 p : {glm::vec3(.1f, 1.2f, wallZ), glm::vec3(-.3f, .7f, wallZ), glm::vec3(1.2f, .9f, wallZ)})
            reads.push_back({"mirror", pixel({p.x, .02f - p.y, p.z}, low()), render::shade::openSky(bodies, p, out, options()), .03f, "mirrored wall", "mirror-off"});
        // Three lamps with contact shadows, one floor each. The boxes and the bracket are in no shadow map.
        const std::vector low3{contactLamp(0), contactLamp(1), contactLamp(2)};
        for (const unsigned lamps : {0u, 1u, 3u})
            shots.push_back({"contact-" + std::to_string(lamps), [this, low3, lamps] {
                render({.setup = contacts, .fill = glm::vec3(0), .lights = low3, .lamps = lamps});
            }});
        // A length that ends before the boxes, and one that takes more depth for each line than the usual one.
        for (const float length : {.01f, .4f})
            shots.push_back({length < .1f ? "contact-short" : "contact-long", [this, low3, length] {
                render({.setup = contacts, .fill = glm::vec3(0), .lights = low3, .lamps = 3, .length = length});
            }});
        // With the sun, which writes its shade beside theirs, and with four samples for each pixel.
        auto dark = low3;
        for (auto& light : dark)
            light.intensity = glm::vec3(0);
        const glm::vec3 sun(.4f);
        shots.push_back({"contact-sun-alone", [this, dark, sun] { render({.setup = contacts, .fill = glm::vec3(0), .lights = dark, .sun = sun}); }});
        shots.push_back({"contact-sun", [this, low3, sun] { render({.setup = contacts, .fill = glm::vec3(0), .lights = low3, .lamps = 3, .sun = sun}); }});
        for (const unsigned lamps : {0u, 3u})
            shots.push_back({"contact4-" + std::to_string(lamps), [this, low3, lamps] {
                render({.setup = contactsFour, .fill = glm::vec3(0), .lights = low3, .lamps = lamps});
            }});
        const auto contact = [&](glm::vec3 at, bool lit, const std::string& note) {
            for (const std::string shot : {"contact", "contact4"})
                reads.push_back({shot + "-3", pixel(at, above()), lit ? 1 : .1f, lit ? .02f : 1, note, shot + "-0"});
            reads.push_back({"contact-sun", pixel(at, above()), 1, .03f, note + ", in the sun", lit ? "contact-0+contact-sun-alone" : "contact-sun-alone"});
        };
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 lamp = contactLamp(i).position;
            const float side = i == 2 ? -1.f : 1.f;
            const std::string floor = i == 0 ? "lobes" : i == 1 ? "stock floor" : "host shader";
            contact({lamp.x + .72f * side, 0, 1.6f}, false, "behind the box, " + floor);
            reads.push_back({"contact-short", pixel({lamp.x + .78f * side, 0, 1.6f}, above()), 1, .02f, "a shadow longer than asked for, " + floor, "contact-0"});
            reads.push_back({"contact-long", pixel({lamp.x + .72f * side, 0, 1.6f}, above()), .1f, 1, "behind the box with a long march, " + floor, "contact-0"});
            contact({lamp.x + .3f * side, 0, 1.6f}, true, "before the box, " + floor);
            contact({lamp.x + .3f * side, 0, 2.1f}, true, "beside the box, " + floor);
        }
        // The bracket is .13 m from the last lamp, so its shadow is left to the map.
        contact({contactLamp(2).position.x + .25f, 0, 1.6f}, true, "a lamp's own bracket");
        // Four spots beside the three lamps fill 22 of the 24 pages. As point lights all seven need 42, so the
        // pipeline refuses them, and the next frame shows the lamps it had.
        auto seven = low3;
        for (int i = 0; i < 4; ++i) {
            auto spot = contactLamp(i % 3);
            spot.intensity = glm::vec3(.2f); // So weak that the three keep their contact shadows.
            spot.position.y = 2;
            spot.direction = {0, -1, 0};
            spot.outer = .5f;
            spot.inner = .3f;
            seven.push_back(spot);
        }
        shots.push_back({"lamps-set", [this, seven] { render({.setup = contacts, .fill = glm::vec3(0), .lights = seven, .lamps = 3}); }});
        shots.push_back({"lamps-refused", [this, seven] {
            Frame frame{.setup = contacts, .fill = glm::vec3(0), .lights = seven, .lamps = 3};
            render(frame);
            auto round = seven;
            for (auto& light : round)
                light.outer = light.inner = 0;
            std::string message = "accepted";
            try {
                pipeline->setLights(round);
            } catch (const std::invalid_argument& e) {
                message = e.what();
            }
            if (message.find("Quality::shadowPages (24)") == std::string::npos)
                throw std::runtime_error("Lamps that need 42 shadow pages of 24: " + message);
            frame.keep = true;
            render(frame);
        }});
        equal.push_back({"lamps-set", "lamps-refused", "0", "0"});
        // Sun and one lamp with contact shadows, ordinary depth against reversed depth, everything else the same.
        const std::vector oneLamp{contactLamp(1)};
        auto darkOne = oneLamp;
        darkOne[0].intensity = glm::vec3(0);
        const glm::vec3 angledSun(3.f);
        const glm::vec3 angledDir = glm::normalize(glm::vec3(.8f, .35f, .3f));
        constexpr float reach = 60.f / height; // The sun is low, so the floors read are up to 60 pixels from their boxes.
        shots.push_back({"contact-reversed-plain", [this, oneLamp, angledSun, angledDir] {
            render({.setup = contacts, .fill = glm::vec3(0), .lights = oneLamp, .measured = false, .lamps = 1, .length = reach,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        shots.push_back({"contact-reversed-off", [this, oneLamp, angledSun, angledDir] {
            render({.setup = contacts, .fill = glm::vec3(0), .lights = oneLamp, .lamps = 0,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        shots.push_back({"contact-reversed-sun", [this, darkOne, angledSun, angledDir] {
            render({.setup = contacts, .fill = glm::vec3(0), .lights = darkOne, .lamps = 0,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        shots.push_back({"contact-reversed-lamp", [this, oneLamp] {
            render({.setup = contacts, .fill = glm::vec3(0), .lights = oneLamp, .lamps = 0});
        }});
        shots.push_back({"contact-reversed-on-plain", [this, oneLamp, angledSun, angledDir] {
            render({.setup = contacts, .fill = glm::vec3(0), .lights = oneLamp, .lamps = 1, .length = reach,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        shots.push_back({"contact-reversed", [this, oneLamp, angledSun, angledDir] {
            render({.setup = contactsReversed, .fill = glm::vec3(0), .lights = oneLamp, .measured = false, .lamps = 1, .length = reach,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        shots.push_back({"contact-reversed-on", [this, oneLamp, angledSun, angledDir] {
            render({.setup = contactsReversed, .fill = glm::vec3(0), .lights = oneLamp, .lamps = 1, .length = reach,
                    .sun = angledSun, .sunDirection = angledDir});
        }});
        // Ordinary and reversed D32F agree within 2 codes across the scene; allow up to 200 edge pixels (600 channels)
        // where depth rounding crosses a 1/7 quantization step of lamp contact shade or the caster edge test.
        equal.push_back({"contact-reversed-plain", "contact-reversed", "2", "600"});
        for (const std::string shot : {"contact-reversed-on-plain", "contact-reversed-on"}) {
            reads.push_back({shot, pixel({-2.72f, 0, 1.54f}, above()), .1f, 1, "sun contact shadow, lobes", "contact-reversed-off"});
            reads.push_back({shot, pixel({2.18f, 0, 1.54f}, above()), .1f, 1, "sun contact shadow, host shader", "contact-reversed-off"});
            reads.push_back({shot, pixel({.28f, 0, 1.54f}, above()), 1, .03f, "sun contact shadow with lamp, stock floor", "contact-reversed-lamp"});
            reads.push_back({shot, pixel({.72f, 0, 1.6f}, above()), 1, .03f, "lamp contact shadow with sun, stock floor", "contact-reversed-sun"});
            reads.push_back({shot, pixel({.3f, 0, 2.1f}, above()), 1, .03f, "lit beside the box, stock floor", "contact-reversed-off"});
            reads.push_back({shot, pixel({-2.72f, 0, 2.1f}, above()), 1, .03f, "lit beside the box, lobes", "contact-reversed-off"});
            reads.push_back({shot, pixel({0, 1.2f, wallZ}, above()), 1, .03f, "lit wall", "contact-reversed-off"});
        }
        shots.push_back({"refused", [this] { refuse(); render({}); }});
    }

    void refuse() {
        std::string text = "[";
        const auto attempt = [&](const char* name, const char* expected, const std::function<void()>& run) {
            std::string message = "accepted";
            try {
                run();
            } catch (const std::logic_error& e) {
                message = e.what();
            }
            text += std::string(text.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","expected":")" + expected +
                    R"(","message":")" + message + "\"}";
        };
        use(stock);
        const auto set = [&](std::vector<render::shade::Capsule> list, render::shade::Options o = {}) { pipeline->setBodyShade(list, o); };
        attempt("radius", "capsule 1", [&] { auto list = bodies; list[1].radius = -1; set(list); });
        attempt("end", "capsule 2", [&] { auto list = bodies; list[2].a.x = INFINITY; set(list); });
        attempt("parts", "more than 16", [&] { set(std::vector<render::shade::Capsule>(17)); });
        attempt("bodies", "at most 64", [&] {
            std::vector<render::shade::Capsule> list(65);
            for (unsigned i = 0; i < 65; ++i)
                list[i].body = i;
            set(list);
        });
        attempt("strength", "strengths from 0 to 1", [&] { set(bodies, {.ambient = 2}); });
        pipeline.reset();
        attempt("forward", "photometric", [&] {
            gpu::Config small{.width = 64, .height = 64, .shaderDirectory = shaders, .repeatable = true};
            small.canvas = canvas;
            gpu::Pipeline p(plain(), small, gpu::Quality{});
            p.setBodyShade(bodies);
        });
        refusals = text + "]";
    }
    static render::Scene& plain() {
        static render::Scene one = [] {
            render::MeshBuilder b;
            (void)b.mesh(b.geometry(render::plane(1, 1)), b.material({.name = "White"}), glm::mat4(1));
            return b.finish();
        }();
        return one;
    }

    void draw(std::size_t shot) { shots.at(shot).draw(); }
    std::string describe() const {
        std::ostringstream text;
        text << std::setprecision(9) << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ',' << equal[i][3] << ']';
        text << R"(],"reads":[)";
        for (std::size_t i = 0; i < reads.size(); ++i) {
            const auto& r = reads[i];
            text << (i ? "," : "") << R"({"shot":")" << r.shot << R"(","at":[)" << r.at.x << ',' << r.at.y << R"(],"value":)" << r.value
                 << R"(,"tolerance":)" << r.tolerance << R"(,"note":")" << r.note << R"(","of":")" << r.of << "\"}";
        }
        text << R"(],"refusals":)" << refusals << '}';
        return text.str();
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Indicative GPU cost: kit-check --shade-cost in a build with -DKIT_CHECK_COST=ON. A floor that
// fills 1920 x 1080, bare and under 32 lamps that all reach it. Bodies of 13 capsules stand out of
// view, spread over the picture, and so close together that every pixel lies in reach of them all.
inline void cost(const std::filesystem::path& shaders) {
    render::MeshBuilder b;
    (void)b.mesh(b.geometry(render::plane(60, 60, 8, 8)), b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = .8f}));
    auto scene = b.finish();
    const auto person = [](glm::vec3 at, uint32_t body, std::vector<render::shade::Capsule>& out) {
        for (int i = 0; i < 13; ++i) {
            const float side = i % 2 ? .12f : -.12f, height = .1f + .12f * float(i);
            out.push_back({at + glm::vec3(side, side, height), .08f, at + glm::vec3(side, -side, height + .3f), body});
        }
    };
    struct Case {
        const char* name;
        int bodies;
        float apart; // Metres between bodies.
        float aside; // Metres from the middle of the picture.
    };
    const Case cases[]{{"off", 0, 0, 0}, {"8 out of view", 8, 1, 200}, {"8 apart", 8, 6, 0}, {"32 apart", 32, 3, 0}, {"8 together", 8, .8f, 0}};
    for (const bool lit : {false, true}) {
        std::vector<render::lights::Light> lamps;
        for (int i = 0; lit && i < 32; ++i) {
            render::lights::Light lamp;
            lamp.position = {float(i % 8) * 2 - 7, float(i / 8) * 2 - 3, 4};
            lamp.range = 60;
            lamp.intensity = glm::vec3(1);
            lamps.push_back(lamp);
        }
        gpu::Quality quality{.photometric = true};
        quality.benchmark = true;
        gpu::Pipeline pipeline(scene, {.width = 1920, .height = 1080, .shaderDirectory = shaders, .repeatable = true}, quality);
        pipeline.setLights(lamps);
        gpu::Lighting light;
        light.radiance = glm::vec3(0);
        gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = 0, .samples = 1};
        render::ViewInput view{.camera = {{0, 0, 12}, {0, 0, -1}, .8f, 16.f / 9, .1f, 400},
                               .width = 1920, .height = 1080, .sampling = render::Sampling::temporal};
        std::vector<double> times[std::size(cases)];
        for (int round = 0; round < 8; ++round)
            for (std::size_t step = 0; step < std::size(cases); ++step) {
                const auto which = round % 2 ? std::size(cases) - 1 - step : step;
                const auto& c = cases[which];
                std::vector<render::shade::Capsule> bodies;
                const int columns = c.bodies > 8 ? 8 : 4;
                for (int i = 0; i < c.bodies; ++i)
                    person({(float(i % columns) - .5f * float(columns - 1)) * c.apart + c.aside,
                            (float(i / columns) - .5f * float(c.bodies / columns - 1)) * c.apart, 0}, uint32_t(i), bodies);
                pipeline.setBodyShade(bodies);
                for (int frame = 0; frame < 60; ++frame) {
                    view.time += 1.f / 60;
                    pipeline.draw(view, light, fx);
                    pipeline.benchmarkWait();
                    if (frame >= 20)
                        times[which].push_back(pipeline.benchmarkSample().sceneMs);
                }
            }
        std::cout << (lit ? "32 lamps" : "No lamps") << " at 1920 x 1080, camera pass, median and range of middle half, ms\n"
                  << std::fixed << std::setprecision(3);
        for (std::size_t which = 0; which < std::size(cases); ++which) {
            auto& t = times[which];
            std::ranges::sort(t);
            std::cout << "  " << cases[which].name << "  " << t[t.size() / 2] << "  " << t[t.size() / 4] << " to " << t[t.size() * 3 / 4] << '\n';
        }
    }
}
#endif
} // namespace shadecheck
