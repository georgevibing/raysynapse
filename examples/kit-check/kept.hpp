// SPDX-License-Identifier: MIT
#pragma once
// Host shaders whose material keeps its lobes, on both players: kit-check --kept (docs/shaders.md). A row of glass,
// cloth, lacquer, brushed metal, wax, hair and an eye draws once with the stock surface and once with a host shader
// that changes nothing. The two pictures must be equal. kept.slang and kept-behind.slang are the shaders, and
// baked.mjs compares the pairs.
#include "baked.hpp"
#include <raysynapse/device/transport.hpp>

namespace keptcheck {
using namespace raysynapse;

enum Setup { stock, four, native, scale67, paged, pagedFour, reversed, fixed, probes, baked, foggy, reflect, mirrored, rich, richFour };
enum Shader : int { none = -1, kept = 0, behind = 1, unkept = 2 }; // unkept is staged without LOBES.

// What the first frame draws instead. The rest comes with Pipeline::edit before the last frame.
enum Before : int { always, noLobes, withLobes, stockShader, packedMaps, otherImage, noRow };

inline constexpr float grown = .05f; // Metres.
struct Frame {
    Setup setup = stock;
    Shader shader = none;
    bool blended = false;  // The glass draws among the blended surfaces.
    bool apart = false;    // Lobe maps that the browser cannot pack in pairs.
    bool plain = false;    // Effects::disableLobes.
    bool bare = false;     // The materials have no lobes at all.
    bool lamp = false;     // A lamp with a shadow beside the sun.
    bool target = false;
    bool late = false;     // The lobes and their maps come after the first frame.
    bool shade = false;    // Bodies that shade the row, whose list stands before the lobes.
    bool grows = false;    // Larger by `grown`, through the host shader or as larger balls.
    bool bands = false;    // The shader paints, to look at.
    Before before = always;
    bool fresh = false;    // From a new pipeline, whatever the last one was.
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<std::array<std::string, 4>> equal; // Two shots, codes between them and channels that may stray.
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    unsigned width = bakedcheck::width, height = bakedcheck::height; // Any size of the same shape.
    bool software = false;                                           // Draws with the processor, on Windows.
    render::Scene scene;
    std::vector<render::Material> worn; // The row as the stock surface draws it.
    std::vector<unsigned> materials, balls, large;
    std::array<std::array<int, 4>, 2> maps{}; // Sheen, its roughness, specular colour, specular. The second set is apart.
    int drips = -1;
    unsigned mirror = 0; // A flat mirror on the floor before the row.
    gpu::ReflectionPlane surface{{0, -.53f, 2.1f}, {0, 1, 0}, {1, 0, 0}, {3.4f, 1}, .5f};
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<std::array<int, 4>> current; // The maps bind when a pipeline starts.

    static render::Texture texture(const char* name, render::Format format, unsigned side, std::array<std::uint8_t, 4> a, std::array<std::uint8_t, 4> b) {
        render::Texture t{name, side, side, 1, format, std::vector<std::uint8_t>(side * side * 4)};
        for (unsigned y = 0; y < side; ++y)
            for (unsigned x = 0; x < side; ++x)
                for (unsigned c = 0; c < 4; ++c)
                    t.bytes[(y * side + x) * 4 + c] = (y * 8 / side) % 2 ? a[c] : b[c];
        return t;
    }

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        using render::Format;
        maps = {{{int(b.texture(texture("Weave", Format::srgb8, 32, {255, 255, 255, 255}, {150, 90, 60, 255})).index()),
                  int(b.texture(texture("Weave roughness", Format::rgba8, 32, {0, 0, 0, 255}, {0, 0, 0, 120})).index()),
                  int(b.texture(texture("Tint", Format::srgb8, 32, {255, 255, 255, 255}, {120, 200, 255, 255})).index()),
                  int(b.texture(texture("Strength", Format::rgba8, 32, {0, 0, 0, 255}, {0, 0, 0, 90})).index())},
                 {int(b.texture(texture("Large weave", Format::srgb8, 64, {255, 255, 255, 255}, {150, 90, 60, 255})).index()),
                  int(b.texture(texture("Small roughness", Format::rgba8, 16, {0, 0, 0, 255}, {0, 0, 0, 120})).index()),
                  int(b.texture(texture("Large tint", Format::srgb8, 64, {255, 255, 255, 255}, {120, 200, 255, 255})).index()),
                  int(b.texture(texture("Small strength", Format::rgba8, 16, {0, 0, 0, 255}, {0, 0, 0, 90})).index())}}};
        drips = int(b.texture(texture("Drips", Format::rgba8, 32, {255, 255, 0, 255}, {90, 200, 0, 255})).index());
        const auto ground = b.geometry(render::plane(14, 10));
        const auto box = b.geometry(render::box(1, 1, 1));
        (void)b.mesh(ground, b.material({.name = "Floor", .base = {.42f, .4f, .38f, 1}, .roughness = .8f}), glm::rotate(at({0, -.55f, 0}), glm::radians(-90.f), {1, 0, 0}));
        (void)b.mesh(b.geometry(render::plane(14, 6)), b.material({.name = "Wall", .base = {.3f, .36f, .45f, 1}, .roughness = .9f}), at({0, 1, -2.6f}));
        for (int i = 0; i < 9; ++i) // Bright posts, to show through the glass.
            (void)b.mesh(box, b.material({.name = "Post", .base = {.15f + .09f * float(i), .7f - .06f * float(i), .3f, 1}, .roughness = .5f}),
                         glm::scale(at({-4.4f + 1.1f * float(i), .1f, -1.6f}), glm::vec3(.16f, 1.6f, .16f)));
        mirror = unsigned(b.mesh(b.geometry(render::plane(6.8f, 2)), b.material({.name = "Mirror", .base = {.9f, .9f, .9f, 1}, .roughness = .02f, .metallic = 1}),
                                 glm::rotate(at(surface.center), glm::radians(-90.f), {1, 0, 0})).index());

        const auto wear = [&](const char* name, glm::vec3 base, float rough, float metal, auto&& dress, float coat = 0) {
            render::Material m{.name = name, .base = glm::vec4(base, 1), .roughness = rough, .metallic = metal, .coat = coat};
            dress(m.lobes);
            worn.push_back(m);
        };
        wear("Pane", {.9f, 1, .9f}, .05f, 0, [](auto& l) { l.transmission = 1; });
        wear("Bottle", {1, 1, 1}, .2f, 0, [](auto& l) {
            l.transmission = 1, l.ior = 1.45f, l.thickness = .3f, l.attenuationColour = {.9f, .5f, .3f}, l.attenuationDistance = .5f;
        });
        wear("Milk glass", {.8f, .85f, .9f}, .4f, 0, [](auto& l) { l.transmission = .4f, l.ior = 1.6f, l.thickness = .1f; });
        wear("Velvet", {.1f, .15f, .4f}, .8f, 0, [](auto& l) { l.sheenColour = {.9f, .7f, .8f}, l.sheenRoughness = .5f; });
        wear("Brushed", {.9f, .9f, .92f}, .35f, 1, [](auto& l) { l.anisotropy = .8f, l.anisotropyRotation = .4f; });
        wear("Tinted", {.05f, .05f, .05f}, .3f, 0, [](auto& l) { l.ior = 2.4f, l.specular = .9f, l.specularColour = {1, .6f, .3f}; });
        wear("Lacquer", {.5f, .04f, .03f}, .5f, 0, [](auto& l) { l.coatRoughness = .1f; }, 1);
        wear("Wax", {.8f, .55f, .4f}, .5f, 0, [](auto& l) { l.scatter = 1, l.scatterDistance = {.02f, .008f, .004f}, l.thickness = .2f; });
        wear("Hair", {.35f, .2f, .1f}, .4f, 0, [](auto& l) { l.hair = .01f, l.ior = 1.55f; });
        wear("Eye", {.7f, .7f, .68f}, .1f, 0, [](auto& l) { l.iris = .12f, l.ior = 1.336f; });
        wear("Coat alone", {.1f, .3f, .15f}, .5f, 0, [](auto&) {}, .8f); // No lobe. It draws without these programs.
        wear("Plain", {.8f, .3f, .2f}, .45f, 0, [](auto&) {});
        const auto ball = b.geometry(render::sphere(.42f, 48, 32)), larger = b.geometry(render::sphere(.42f + grown, 48, 32));
        for (std::size_t i = 0; i < worn.size(); ++i) {
            const auto m = b.material(worn[i]);
            materials.push_back(unsigned(m.index()));
            const auto to = at({-2.5f + float(i % 6), i < 6 ? -.12f : .85f, i < 6 ? .5f : -.6f});
            balls.push_back(unsigned(b.mesh(ball, m, to).index()));
            large.push_back(unsigned(b.mesh(larger, m, to).index()));
        }
        scene = b.finish();
        makeShots();
    }

    gpu::Quality quality(Setup setup) const {
        gpu::Quality q{.photometric = true};
        q.shaders = {"kept", "kept_behind", "plain"};
        q.lobes = true;
        if (setup == four || setup == pagedFour || setup == richFour)
            q.sceneSamples = 4;
        const bool reflects = setup == reflect || setup == mirrored || setup == rich || setup == richFour;
        if (setup == native || reflects)
            q.temporalScale = gpu::TemporalScale::native;
        if (setup == scale67)
            q.temporalScale = gpu::TemporalScale::percent67;
        if (setup == paged || setup == pagedFour || reflects || setup == probes)
            q.shadowPages = 4, q.sunCascades = 2, q.sunDistance = 20;
        if (setup == foggy)
            q.fogTile = 8;
        q.reversedDepth = setup == reversed;
        q.fixedMaterials = setup == fixed;
        q.diffuseGrid = setup == probes;
        q.bakedLight = setup == baked;
        if (setup == rich || setup == richFour || setup == probes)
            q.ambientOcclusion = true;
        if (setup == rich || setup == richFour)
            q.contactShadows = true;
        if (reflects)
            q.screenReflections = q.outputPass = true;
        if (setup == mirrored)
            q.reflectionPlanes = {&surface, 1};
        return q;
    }

    void dress(const Frame& f) {
        for (std::size_t i = 0; i < materials.size(); ++i) {
            auto& m = scene.materials[materials[i]];
            m = worn[i];
            if (f.bare)
                m.lobes = {};
            else if (m.name == "Velvet")
                m.lobes.sheenColourMap = maps[f.apart][0], m.lobes.sheenRoughnessMap = maps[f.apart][1];
            else if (m.name == "Tinted")
                m.lobes.specularColourMap = maps[f.apart][2], m.lobes.specularMap = maps[f.apart][3];
            else if (m.name == "Lacquer") // Strength in red and roughness in green.
                m.lobes.coatMap = m.lobes.coatRoughnessMap = drips;
            m.shader = int(f.shader);
            m.blend = f.blended && m.lobes.transmission > 0;
            if (f.shader == kept || f.shader == behind) {
                // The base colour comes through the parameters, which share a place with the lobes. An iris is behind
                // the surface that the shader changes, so it keeps its own.
                const bool eye = m.lobes.iris > 0;
                m.parameters = glm::vec4(eye ? glm::vec3(1) : glm::vec3(m.base), f.bands ? 1 : 0);
                if (!eye)
                    m.base = {1, 1, 1, m.base.a};
            }
            const bool moves = f.grows && f.shader == behind;
            if (moves)
                m.parameters.w = -grown, m.displacement = grown;
            scene.nodes[scene.draws[balls[i]].node].visible = !f.grows || moves;
            scene.nodes[scene.draws[large[i]].node].visible = f.grows && !moves;
        }
    }

    // The scene as the first frame of an edited shot has it, and the edit that brings the rest.
    struct Tail {
        std::vector<render::Draw> draws;
        std::vector<render::Material> materials;
        std::vector<std::uint8_t> image;
    };
    Tail holdBack(const Frame& f) {
        Tail tail;
        if (f.before == noRow) { // The balls and their materials stand at the end of the scene.
            tail.draws.assign(scene.draws.begin() + balls.front(), scene.draws.end());
            tail.materials.assign(scene.materials.begin() + materials.front(), scene.materials.end());
            scene.draws.resize(balls.front()), scene.materials.resize(materials.front());
        } else if (f.before == otherImage) {
            tail.image = scene.textures[std::size_t(maps[0][0])].bytes;
            std::ranges::fill(scene.textures[std::size_t(maps[0][0])].bytes, std::uint8_t(60));
        }
        return tail;
    }
    void bring(const Frame& f, Tail& tail) {
        if (f.before == noRow) {
            scene.draws.insert(scene.draws.end(), tail.draws.begin(), tail.draws.end());
            scene.materials.insert(scene.materials.end(), tail.materials.begin(), tail.materials.end());
        }
        dress(f);
        scene.updateWorld();
        if (f.before == otherImage) {
            const auto id = std::uint32_t(maps[0][0]);
            scene.textures[id].bytes = std::move(tail.image);
            (void)pipeline->edit({.textures = {&id, 1}});
        }
        (void)pipeline->edit({}); // After an image too: an edit without one must keep what that one bound.
    }

    void render(const Frame& f) {
        Frame first = f;
        if (f.late || f.before == noLobes)
            first.bare = true, first.apart = false;
        if (f.before == withLobes)
            first.bare = false;
        if (f.before == stockShader)
            first.shader = none;
        if (f.before == packedMaps)
            first.apart = false;
        dress(first);
        scene.nodes[scene.draws[mirror].node].visible = f.setup == mirrored;
        scene.updateWorld();
        auto tail = holdBack(f);
        const std::array wanted{int(f.setup), int(f.apart), int(f.bare), int(f.late)};
        if (!pipeline || current != wanted || f.before != always || f.fresh) {
            pipeline.reset(); // One pipeline per window.
            gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .softwareAdapter = software, .repeatable = true};
            c.canvas = canvas;
            pipeline = std::make_unique<gpu::Pipeline>(scene, c, quality(f.setup));
            current = wanted;
        }
        const bool full = f.setup == rich || f.setup == richFour, reflects = full || f.setup == reflect || f.setup == mirrored;
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.45f, .7f, .6f));
        light.radiance = glm::vec3(2.2f);
        light.ambient = glm::vec3(.28f, .32f, .4f);
        light.clear = {.3f, .45f, .7f, 1};
        light.exposure = 1;
        gpu::Effects fx{.extent = 9, .indirect = 0, .reflections = reflects ? 1.f : 0.f};
        fx.disableLobes = f.plain;
        fx.ambientOcclusion.enabled = full || f.setup == probes;
        fx.contactShadows.enabled = full;
        if (f.setup == foggy)
            fx.fog.extinction = .08f;
        if (f.setup == probes)
            fx.diffuseLight = gpu::DiffuseLight::probes;
        const render::lights::Light lamp{.position = {-1.5f, 2.6f, 2.2f}, .range = 12, .intensity = {9, 7, 4}, .radius = .05f};
        pipeline->setLights(f.lamp ? std::span(&lamp, 1) : std::span<const render::lights::Light>{});
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (f.target)
            pipeline->setTargets(std::span(&shape, 1));
        const bool temporal = f.setup == native || f.setup == scale67 || reflects;
        const int frames = f.setup == probes ? 90 : temporal || f.setup == foggy ? 32 : 2;
        const auto camera = render::Perspective{{0, 1.1f, 5.6f}, glm::normalize(glm::vec3(0, -.8f, -5.6f)), .7f, float(width) / height, .1f, 60};
        const std::array bodies{render::shade::Capsule{{-1.6f, -.4f, 1.2f}, .16f, {.4f, -.4f, 1.2f}}, render::shade::Capsule{{1.4f, .4f, .9f}, .12f, {1.4f, -.5f, .9f}, 1}};
        pipeline->setBodyShade(f.shade ? std::span(bodies) : std::span<const render::shade::Capsule>{});
        for (int i = 0; i < frames; ++i) {
            if (i == 1 && f.late)
                dress(f);
            if (i == 1 && f.before != always)
                bring(f, tail);
            const render::ViewInput view{.camera = camera, .width = width, .height = height, .time = 1 + float(i) / 60,
                                         .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .cut = i == 0};
            if (f.target) {
                gpu::Hud hud;
                hud.target(0, {0, 0, float(width), float(height)});
                pipeline->renderTo(0, view, light, fx);
                pipeline->present(hud);
            } else
                pipeline->draw(view, light, fx);
        }
        // The processor of Windows cannot draw lobes with shadow pages. The renderer leaves them out by itself there, and nowhere else.
        if (pipeline->plainLobes() != (software && quality(f.setup).shadowPages != 0))
            throw std::runtime_error("Pipeline::plainLobes() is wrong for this picture");
        if (f.before != always)
            current.reset();
    }

    void shot(const std::string& name, const Frame& f) {
        if (std::ranges::none_of(shots, [&](const Shot& s) { return s.name == name; }))
            shots.push_back({name, [this, f] { render(f); }});
    }
    // Both host shaders against the stock surface. One that looks behind itself draws after the shade of the scene
    // is made, so it has none and gives none.
    void same(const std::string& name, Frame f, int limit = 1, int edges = 0) {
        f.shader = none;
        shot(name + "-stock", f);
        for (const auto& [end, shader] : {std::pair{"-kept", kept}, {"-behind", behind}}) {
            if (shader == behind && (f.setup == rich || f.setup == richFour || f.setup == probes))
                continue;
            f.shader = shader;
            shot(name + end, f);
            equal.push_back({name + end, name + "-stock", std::to_string(limit), std::to_string(edges)});
        }
    }
    void makeShots() {
        for (const auto& [name, setup] : {std::pair{"one", stock}, {"four", four}, {"native", native}, {"scale67", scale67}, {"paged", paged}, {"paged-four", pagedFour},
                                          {"reversed", reversed}, {"fixed", fixed}, {"foggy", foggy}, {"reflect", reflect}, {"mirrored", mirrored}, {"rich", rich}, {"rich-four", richFour}, {"probes", probes}, {"baked", baked}})
            same(name, {.setup = setup, .lamp = setup == paged || setup == pagedFour || setup == rich});
        same("apart", {.apart = true});
        same("apart-paged", {.setup = paged, .apart = true, .lamp = true});
        same("late", {.setup = paged, .lamp = true, .late = true});
        same("late-apart", {.apart = true, .late = true});
        same("shade", {.setup = paged, .lamp = true, .shade = true});
        same("blended", {.blended = true});
        same("blended-rich", {.setup = rich, .blended = true});
        same("blended-reflect", {.setup = reflect, .blended = true});
        same("target", {.setup = native, .target = true});
        same("off", {.plain = true});
        same("off-paged", {.setup = paged, .plain = true, .lamp = true});
        same("bare", {.bare = true});
        // The balls grow by a vertex function, or as larger balls. Their triangles are the same.
        for (const Setup setup : {stock, paged}) {
            const std::string name = setup == stock ? "grown" : "grown-paged";
            shot(name + "-stock", {.setup = setup, .grows = true});
            shot(name + "-behind", {.setup = setup, .shader = behind, .grows = true});
            equal.push_back({name + "-behind", name + "-stock", "1", "0"});
        }
        // What an edit brings during play against a new pipeline that saw only the result. The same byte for byte.
        const auto edited = [&](const char* name, Before before, Frame f) {
            const std::string end = f.shader == none ? "-stock" : f.shader == kept ? "-kept" : "-behind";
            const auto fresh = "new" + std::string(f.apart ? "-apart" : f.bare ? "-bare" : "") + (f.target ? "-target" : "") + end;
            f.setup = f.target ? stock : paged, f.lamp = !f.target;
            f.before = before;
            shot(name + end, f);
            f.before = always, f.fresh = true;
            shot(fresh, f);
            equal.push_back({name + end, fresh, "0", "0"});
        };
        for (const Shader shader : {none, kept, behind}) {
            edited("arrived", noLobes, {.shader = shader});
            edited("gone", withLobes, {.shader = shader, .bare = true});
            edited("repacked", packedMaps, {.shader = shader, .apart = true});
            edited("rewoven", otherImage, {.shader = shader});
            edited("added", noRow, {.shader = shader});
            if (shader != none)
                edited("changed", stockShader, {.shader = shader});
        }
        edited("arrived-target", noLobes, {.shader = kept, .target = true});
        // Without LOBES a shader draws as if the lobes were off.
        shot("unkept", {.shader = unkept});
        shot("unkept-off", {.shader = unkept, .plain = true});
        equal.push_back({"unkept", "unkept-off", "0", "0"});
        shot("look", {.setup = rich, .shader = kept, .lamp = true, .bands = true});
        shot("look-blended", {.setup = scale67, .shader = kept, .blended = true, .bands = true});
    }

    void draw(std::size_t index) { shots.at(index).draw(); }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"reads":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ',' << equal[i][3] << ']';
        text << R"(],"refusals":[]})";
        return text.str();
    }
};
} // namespace keptcheck
