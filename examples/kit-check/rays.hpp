// SPDX-License-Identifier: MIT
#pragma once
// Ray-traced shadows on both players: kit-check --rays (docs/ray-traced-shadows.md). A box, the same box turned,
// a card with square holes and a body that changes its shape throw shadows on a white floor, in a wide sun and
// under a lamp. The readings are compared with rays that the processor sends through the same triangles.
// baked.mjs reads the shots. A browser cannot trace, so there the same requests must draw the shadow maps.
#include "baked.hpp"
#include <algorithm>
#include <raysynapse/render/append.hpp>
#include <raysynapse/render/thin.hpp>
#include <utility>

namespace raycheck {
using namespace raysynapse;
using bakedcheck::Read, bakedcheck::width, bakedcheck::height;

inline render::Perspective above() {
    const glm::vec3 eye(0, 5, 5);
    return {eye, glm::normalize(glm::vec3(0, 0, .3f) - eye), .75f, float(width) / height, .1f, 60};
}
// Draws without a shadow.
struct Bare : render::ScenePolicy {
    bool bare = false;
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const { style.castsShadow = style.castsShadow && !bare; }
};

// What a game may reserve beside rays. Each pair draws with other camera programs, and all of them have to read rays.
struct Other {
    const char* name;
    void (*reserve)(gpu::Quality&);
    enum Wears { nothing, floor, panes } wears = nothing; // Who draws with the first host shader: floor and boxes, or two panes.
};
struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    struct Setup {
        bool reserved = true, four = false, lamp = false, grown = false, glass = false, cut = false, round = false;
        bool flipped = false, joined = false, shaped = false, mirror = false, wired = false, unstaged = false;
        int with = 0; // One of `others` below, or 0.
        bool operator==(const Setup&) const = default;
    };
    enum Way { bare, maps, rays };
    static constexpr Other others[]{
        {"", nullptr},
        {"grid", [](gpu::Quality& q) { q.diffuseGrid = true, q.shaders = {"plain", "cut"}; }},
        {"baked", [](gpu::Quality& q) { q.bakedLight = true, q.shaders = {"plain", "cut"}; }},
        {"occlusion", [](gpu::Quality& q) { q.ambientOcclusion = true, q.shaders = {"plain"}; }},
        {"occlusion-grid", [](gpu::Quality& q) { q.ambientOcclusion = q.diffuseGrid = true, q.shaders = {"plain"}; }},
        {"occlusion-baked", [](gpu::Quality& q) { q.ambientOcclusion = q.bakedLight = true, q.shaders = {"plain"}; }},
        {"reflections", [](gpu::Quality& q) { q.screenReflections = true, q.shaders = {"plain", "cut"}; }},
        {"skin", [](gpu::Quality& q) { q.lobes = q.scatterBlur = true; }},
        {"skin-grid", [](gpu::Quality& q) { q.lobes = q.scatterBlur = q.diffuseGrid = true; }},
        {"skin-baked", [](gpu::Quality& q) { q.lobes = q.scatterBlur = q.bakedLight = true; }},
        {"compact", [](gpu::Quality& q) { q.pageFilter = gpu::PageFilter::compact; }},
        {"hard", [](gpu::Quality& q) { q.pageFilter = gpu::PageFilter::hard; }},
        {"cutouts", [](gpu::Quality& q) { q.sampleCutouts = true, q.sceneSamples = 4; }},
        {"panels", [](gpu::Quality& q) { q.indirectSurfaces = true; }},
        {"switch", [](gpu::Quality& q) { q.alternateRaster = gpu::RasterProfile{4, 512}; }},
        {"host-lobes", [](gpu::Quality& q) { q.lobes = true, q.shaders = {"kept"}; }, Other::floor},
        {"host-lobes-grid", [](gpu::Quality& q) { q.lobes = q.diffuseGrid = true, q.shaders = {"kept"}; }, Other::floor},
        {"host-behind", [](gpu::Quality& q) { q.shaders = {"behind"}; }, Other::panes},
        {"host-behind-lobes", [](gpu::Quality& q) { q.lobes = true, q.shaders = {"kept_behind"}; }, Other::panes},
    };
    std::vector<Shot> shots;
    std::vector<Read> reads;
    std::vector<std::array<std::string, 3>> equal;
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    render::Scene scene, grown, glazed, holed, round, flipped, joined, shaped, pond, wires, worn, laid;
    render::Scene* shown = nullptr;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup current;
    unsigned turned = 0;
    static constexpr float softness = .03f, lampSize = .12f;
    static constexpr glm::vec3 lampAt{.3f, 2.4f, .4f};
    // On the floor and half a metre above it, in the shade of the card and of the body. First of the host shader, then glass.
    static constexpr glm::vec3 lowAt[]{{.645f, .01f, -.13f}, {.045f, .01f, -.13f}}, highAt[]{{2.27f, .5f, .41f}, {2.27f, .5f, .53f}};
    unsigned hostPane = 0, glassPane = 0; // Their materials.
    static constexpr glm::vec3 wireAt[]{{-2.75f, .06f, -.3f}, {.2f, .5f, 1.4f}};
    glm::vec3 lampPlace = lampAt;
    float lampRadius = lampSize, lampRange = 12;
    gpu::ReflectionPlane water{{0, 0, 2}, {0, 1, 0}, {1, 0, 0}, {6, 2}, .5f};
    static glm::vec3 sun() { return glm::normalize(glm::vec3(.45f, 1, .2f)); }

    Check(const std::filesystem::path& directory, bool debugLayer, std::string selector = "#view")
        : shaders(directory), debug(debugLayer), canvas(std::move(selector)) {
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto flat = [&](glm::vec3 p) { return glm::rotate(at(p), -glm::half_pi<float>(), {1, 0, 0}); };
        for (const bool panes : {true, false}) {
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            render::Texture squares{.name = "Squares", .width = 32, .height = 32, .levels = 1, .format = render::Format::srgb8};
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 32; ++x)
                    for (const int v : {255, 255, 255, open(x / 32.f, y / 32.f) ? 0 : 255})
                        squares.bytes.push_back(std::uint8_t(v));
            const auto holes = b.material({.name = "Holes", .base = {.5f, .5f, .5f, 1}, .roughness = 1, .cutoff = .5f, .doubleSided = true},
                                          {.albedo = b.texture(std::move(squares))});
            (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
            const auto box = b.geometry(render::box(.5f, .6f, .4f));
            (void)b.mesh(box, white, at({-2.2f, .3f, -.2f}));
            turned = unsigned(b.mesh(box, white, turn(0)).index());
            (void)b.mesh(b.geometry(render::plane(1.2f, 1.2f)), holes, flat({.9f, .9f, -.1f}));
            if (panes) {
                const auto low = b.geometry(render::plane(.2f, .2f)), high = b.geometry(render::plane(.1f, .1f));
                for (int glass = 0; glass < 2; ++glass) {
                    const auto m = b.material({.name = glass ? "Glass" : "Pane", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
                    (glass ? glassPane : hostPane) = unsigned(m.index());
                    (void)b.mesh(low, m, flat(lowAt[glass]));
                    (void)b.mesh(high, m, flat(highAt[glass]));
                }
            }
            // The body is last, as the animated part of a scene has to be.
            const auto body = b.mesh(b.geometry(render::box(.3f, .9f, .3f)), white, at({2.5f, .45f, .5f}));
            scene = b.finish();
            scene.deform.firstDraw = body.index();
            scene.deform.firstVertex = *std::ranges::min_element(std::span(scene.indices).subspan(scene.draws[body.index()].firstIndex, scene.draws[body.index()].indexCount));
            rest.assign(scene.vertices.begin() + scene.deform.firstVertex, scene.vertices.end());
            (panes ? laid : worn) = scene;
        }
        {
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
            (void)b.mesh(b.geometry(render::box(.5f, .6f, .4f)), white, at({-1.2f, .3f, 0}));
            grown = shaped = b.finish();
        }
        {
            // A box behind a floor like still water.
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            const auto still = b.material({.name = "Water", .base = {.02f, .02f, .02f, 1}, .roughness = .05f, .metallic = 1});
            (void)b.mesh(b.geometry(render::plane(12, 4)), still, flat({0, 0, 2}));
            (void)b.mesh(b.geometry(render::box(2, 1.2f, .4f)), white, at({0, .6f, -1}));
            pond = b.finish();
        }
        {
            // Wires of four millimetres, one of them behind a box as the lamp sees it.
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            const auto wire = b.geometry(render::cylinder(.002f, .002f, .24f, 8, 1, true));
            (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
            (void)b.mesh(b.geometry(render::box(.5f, .6f, .4f)), white, at({-2.2f, .3f, -.2f}));
            for (const auto p : wireAt)
                (void)b.mesh(wire, white, glm::rotate(at(p), glm::half_pi<float>(), {1, 0, 0}));
            wires = b.finish();
            if (!render::deriveThinFeatures(wires))
                throw std::logic_error("The wires are not thin");
        }
        {
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            render::Material pane{.name = "Clear glass", .base = {.5f, .5f, .5f, 1}, .doubleSided = true};
            pane.lobes.transmission = .9f;
            const auto clear = b.material(pane);
            pane.name = "Milk glass", pane.lobes.transmission = .3f;
            const auto milk = b.material(pane);
            (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
            (void)b.mesh(b.geometry(render::box(.5f, .6f, .4f)), white, at({-1.2f, .3f, 0}));
            // Above the camera's view. Only their shadows could be seen.
            (void)b.mesh(b.geometry(render::plane(1.6f, 1.6f)), clear, flat({3.2f, 4.5f, .9f}));
            (void)b.mesh(b.geometry(render::plane(1, 1)), milk, flat({-1, 4.5f, 1.4f}));
            // In the view, for a lamp.
            (void)b.mesh(b.geometry(render::plane(1.4f, 1)), milk, at({1.2f, .7f, -.8f}));
            glazed = b.finish();
        }
        {
            // Holes that only a host shader knows, once through the cutoff and once with its own discard.
            render::MeshBuilder b;
            const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
            const auto alpha = b.material({.name = "Alpha", .base = {.5f, .5f, .5f, 1}, .cutoff = .5f, .doubleSided = true, .shader = 0});
            const auto own = b.material({.name = "Own", .base = {.5f, .5f, .5f, 1}, .doubleSided = true, .shader = 1});
            (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
            // Above the camera's view, as the glass.
            (void)b.mesh(b.geometry(render::box(1, .8f, .8f)), alpha, at({.6f, 4.6f, .9f}));
            (void)b.mesh(b.geometry(render::box(1, .8f, .8f)), own, at({3.2f, 4.6f, .9f}));
            holed = b.finish();
        }
        {
            // A ball, and a thick wall whose normals lean toward a sun that is behind it. Then both as copies that the game
            // mirrors while it runs. Their corners go round the other way in the mesh.
            for (const bool over : {false, true}) {
                render::MeshBuilder b;
                const auto copy = [&](render::Geometry g) {
                    for (std::size_t i = 0; over && i < g.indices.size(); i += 3)
                        std::swap(g.indices[i + 1], g.indices[i + 2]);
                    return b.geometry(std::move(g));
                };
                const auto white = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
                (void)b.mesh(b.geometry(render::plane(14, 10)), white, flat({0, 0, 0}));
                (void)b.mesh(copy(render::sphere(1.1f, 20, 12)), white, at({-1.3f, 1.3f, 0}));
                auto wall = render::box(1, 1.4f, 1.4f);
                for (auto& v : wall.vertices)
                    if (v.normal.x * (over ? -1.f : 1.f) < -.5f)
                        v.normal = glm::normalize(glm::vec3(over ? .6f : -.6f, .8f, 0));
                (void)b.mesh(copy(std::move(wall)), white, at({2.4f, .7f, 0}));
                auto& made = over ? flipped : round;
                made = b.finish();
                for (unsigned i = 1; over && i < made.draws.size(); ++i) {
                    auto& node = made.nodes[made.draws[i].node];
                    node.local = node.world = glm::scale(node.world, glm::vec3(-1, 1, 1));
                }
            }
        }
        makeShots();
    }
    // Four by four squares, every second one a hole.
    static bool open(float u, float v) { return (int(std::floor(u * 4)) + int(std::floor(v * 4))) & 1; }
    static glm::mat4 turn(int pose) {
        return glm::rotate(glm::translate(glm::mat4(1), {-.8f, .55f, pose ? .9f : .2f}), .7f + float(pose), glm::normalize(glm::vec3(.4f, 1, .2f)));
    }
    std::vector<render::Vertex> rest;
    // The body leans, and the turned box moves.
    void pose(int which) { pose(scene, which); }
    void pose(render::Scene& s, int which) {
        bend(s, which);
        ++s.deform.revision;
        (void)s.deform.record(s.deform.firstVertex, std::uint32_t(rest.size()));
    }
    void bend(render::Scene& s, int which) {
        for (std::size_t i = 0; i < rest.size(); ++i) {
            auto v = rest[i];
            v.position.x += which ? -.9f * (v.position.y + .45f) : 0.f;
            s.vertices[s.deform.firstVertex + i] = v;
        }
        auto& node = s.nodes[s.draws[turned].node];
        node.local = node.world = turn(which);
    }
    static render::Perspective low() {
        const glm::vec3 eye(0, 1.6f, 6);
        return {eye, glm::normalize(glm::vec3(0, .2f, 0) - eye), .9f, float(width) / height, .1f, 40};
    }

    // The programs of a game that has the maps and never asked for the cameras that read rays.
    std::filesystem::path withoutRays() const {
        const auto folder = shaders.parent_path() / "shaders-without-rays";
        std::filesystem::remove_all(folder);
        std::filesystem::create_directory(folder);
        for (const auto& file : std::filesystem::directory_iterator(shaders))
            if (const auto name = file.path().filename(); name.string().find("rays-") == std::string::npos)
                std::filesystem::create_hard_link(file.path(), folder / name);
        return folder;
    }
    void use(const Setup& setup) {
        if (pipeline && setup == current)
            return;
        pipeline.reset(); // One pipeline per window.
        shown = setup.grown ? &grown : setup.glass ? &glazed : setup.cut ? &holed : setup.round ? &round : setup.flipped ? &flipped : setup.joined ? &joined : setup.shaped ? &shaped : setup.mirror ? &pond : setup.wired ? &wires : others[setup.with].wears == Other::floor ? &worn : others[setup.with].wears == Other::panes ? &laid : &scene;
        gpu::Quality q{.shadowResolution = 256, .photometric = true};
        q.rayShadows = setup.reserved;
        q.lobes = setup.glass;
        if (setup.cut)
            q.shaders = {"cut", "cut_discard"};
        q.sceneSamples = setup.four ? 4 : 1;
        if (setup.mirror) {
            q.screenReflections = true;
            q.reflectionPlanes = {&water, 1};
        }
        q.shadowPages = 24;
        if (setup.with)
            others[setup.with].reserve(q);
        if (const auto wears = others[setup.with].wears) {
            auto& own = wears == Other::panes ? laid.materials[hostPane] : worn.materials[worn.draws[0].material];
            auto& glass = laid.materials[glassPane]; // Hardly clear, so that the reading is its own light. Without lobes it only blends.
            glass.lobes.transmission = q.lobes ? .01f : 0.f, glass.blend = !q.lobes;
            own.shader = 0, own.lobes = {};
            own.parameters = q.shaders[0] == "behind" ? glm::vec4(7, 0, 0, 0) : glm::vec4(1, 1, 1, 0); // Each gives back the light it got.
            if (q.lobes)
                own.lobes.sheenColour = {.3f, .3f, .3f}, own.lobes.sheenRoughness = .6f;
        }
        gpu::Config c{.width = width, .height = height, .shaderDirectory = setup.unstaged ? withoutRays() : shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(*shown, c, q);
        current = setup;
    }
    void render(const Setup& setup, Way way, int frames = 1) {
        use(setup);
        Bare policy;
        policy.bare = way == bare;
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = setup.lamp ? glm::vec3(0) : glm::vec3(2);
        light.direction = sun();
        light.ambient = glm::vec3(0);
        gpu::Effects fx{.extent = 10, .indirect = 0, .feedback = 0, .reflections = setup.mirror ? 1.f : 0.f, .samples = 1};
        fx.packedMotion = setup.mirror;
        fx.penumbra = softness * 256;
        fx.measurement = gpu::Measurement::exposed;
        fx.channel = 1;
        fx.rayShadows.enabled = way == rays;
        if (setup.lamp) {
            render::lights::Light lamp;
            lamp.position = lampPlace, lamp.range = lampRange, lamp.intensity = glm::vec3(30), lamp.radius = lampRadius;
            pipeline->setLights({&lamp, 1});
            pipeline->setShadowPages({.lights = {0}, .divisions = 1});
        }
        const render::ViewInput view{.camera = setup.mirror ? low() : above(), .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false, .cut = false};
        for (int i = 0; i < frames; ++i)
            pipeline->draw(view, light, fx, policy);
        const auto& state = pipeline->rayShadows();
#ifdef __EMSCRIPTEN__
        const bool able = false;
#else
        const bool able = setup.reserved && lampRange > 5; // A small light far away reaches nothing here.
#endif
        if (state.drawn != (way == rays && able) || state.reason.empty() != (way != rays || able) || state.lamps != unsigned(state.drawn && setup.lamp) ||
            (pipeline->shadowTechnique() == gpu::ShadowTechnique::rayTraced) != state.drawn)
            throw std::runtime_error("Pipeline::rayShadows() is wrong: " + std::string(state.reason));
        if (state.drawn && (!state.triangles || !state.bytes))
            throw std::runtime_error("Pipeline::rayShadows() has no triangles");
    }

    // How much of the light arrives at a place, from rays through every triangle.
    struct Triangle {
        glm::vec3 a, b, c;
        glm::vec2 ua, ub, uc;
        bool holes;
    };
    static std::vector<Triangle> triangles(const render::Scene& s) {
        std::vector<Triangle> all;
        for (std::size_t id = 1; id < s.draws.size(); ++id) { // Not the floor.
            const auto& d = s.draws[id];
            const auto& world = s.nodes[d.node].world;
            if (s.materials[d.material].lobes.transmission > .5f)
                continue; // Light goes through.
            for (unsigned i = 0; i < d.indexCount; i += 3) {
                const auto &x = s.vertices[s.indices[d.firstIndex + i]], &y = s.vertices[s.indices[d.firstIndex + i + 1]], &z = s.vertices[s.indices[d.firstIndex + i + 2]];
                const auto place = [&](const render::Vertex& v) { return glm::vec3(world * glm::vec4(v.position, 1)); };
                all.push_back({place(x), place(y), place(z), x.uv, y.uv, z.uv, s.materials[d.material].cutoff > 0});
            }
        }
        return all;
    }
    static bool stopped(std::span<const Triangle> all, glm::vec3 from, glm::vec3 way, float reach) {
        for (const auto& t : all) {
            const auto e1 = t.b - t.a, e2 = t.c - t.a, h = glm::cross(way, e2);
            const float det = glm::dot(e1, h);
            if (std::abs(det) < 1e-9f)
                continue;
            const auto s = from - t.a, q = glm::cross(s, e1);
            const float u = glm::dot(s, h) / det, v = glm::dot(way, q) / det, far = glm::dot(e2, q) / det;
            if (u < 0 || v < 0 || u + v > 1 || far <= 0 || far > reach)
                continue;
            if (const auto uv = (1 - u - v) * t.ua + u * t.ub + v * t.uc; !t.holes || !open(uv.x, uv.y))
                return true;
        }
        return false;
    }
    static float arrives(std::span<const Triangle> all, glm::vec3 p, bool lamp) {
        constexpr int COUNT = 100;
        const auto middle = lamp ? lampAt - p : sun();
        const auto way = glm::normalize(middle), side = glm::normalize(glm::cross(glm::vec3(0, 0, 1), way)), rise = glm::cross(way, side);
        int lit = 0;
        for (int i = 0; i < COUNT; ++i) {
            const float r = std::sqrt((float(i) + .5f) / COUNT) * (lamp ? lampSize : softness), angle = 2.3999632f * float(i);
            const auto to = middle + r * (std::cos(angle) * side + std::sin(angle) * rise);
            lit += !stopped(all, p, glm::normalize(to), lamp ? glm::length(to) : 100);
        }
        return float(lit) / COUNT;
    }
    // Places on the floor that nothing hides and where the light is sure, most of them at the edge of a shadow.
    void compare(const std::string& shot, const std::string& of, const render::Scene& s, bool lamp = false) {
        const auto all = triangles(s);
        const auto camera = above();
        unsigned edges = 0, others = 0;
        for (int y = 12; y < height - 12; y += 5)
            for (int x = 12; x < width - 12; x += 7) {
                const auto floor = [&](float dx, float dy) {
                    const auto ray = camera.ray((float(x) + .5f + dx) / width, (float(y) + .5f + dy) / height).value();
                    return ray.origin + ray.direction * (-ray.origin.y / ray.direction.y);
                };
                const auto p = floor(0, 0);
                // sample() in baked.mjs takes the mean of three by three whole pixels, and all of them have to show the floor.
                bool hidden = std::abs(p.x) > 6 || std::abs(p.z) > 4;
                for (int k = 0; k < 25 && !hidden; ++k) {
                    const auto q = floor(float(k % 5) - 2, float(k / 5) - 2);
                    hidden = stopped(all, camera.eye, glm::normalize(q - camera.eye), glm::length(q - camera.eye));
                }
                if (hidden)
                    continue;
                float value = 0, raised = 0;
                for (int k = 0; k < 36; ++k)
                    value += arrives(all, floor(float(k % 6) * .5f - 1.25f, float(k / 6) * .5f - 1.25f) + glm::vec3(0, 1e-4f, 0), lamp) / 36;
                raised = arrives(all, p + glm::vec3(0, .02f, 0), lamp);
                if (std::abs(arrives(all, p + glm::vec3(0, 1e-4f, 0), lamp) - raised) > .04f)
                    continue; // Where something stands on the floor.
                const bool edge = value > .01f && value < .99f;
                if (!edge && (++others % 40 || value > .99f && others % 200))
                    continue;
                edges += edge;
                reads.push_back({shot, {float(x) + .5f, float(y) + .5f}, value, edge ? .15f / value : value > .5f ? .06f : value > 0 ? .06f / value : .02f, edge ? "edge of a shadow" : value > .5f ? "in the light" : "in the shade", of});
            }
        if (edges < 20)
            throw std::logic_error(shot + " reads too few edges: " + std::to_string(edges));
    }

    // Triangles that are turned away from the sun while the normal between their corners is not.
    void compareFaces(const std::string& shot, const std::string& of, const render::Scene& round) {
        const auto camera = above();
        unsigned balls = 0, walls = 0;
        struct Seen {
            float far = 1e9f, face = 0, between = 0;
            unsigned draw = 0, triangle = 0;
            glm::vec3 at{0};
        };
        const auto look = [&](float x, float y) {
            const auto ray = camera.ray(x / width, y / height).value();
            Seen seen;
            for (unsigned id = 0; id < round.draws.size(); ++id) {
                const auto& d = round.draws[id];
                const auto& world = round.nodes[d.node].world;
                for (unsigned i = 0; i < d.indexCount; i += 3) {
                    std::array<glm::vec3, 3> p, n;
                    for (unsigned k = 0; k < 3; ++k) {
                        const auto& v = round.vertices[round.indices[d.firstIndex + i + k]];
                        p[k] = glm::vec3(world * glm::vec4(v.position, 1)), n[k] = glm::mat3(world) * v.normal;
                    }
                    const auto e1 = p[1] - p[0], e2 = p[2] - p[0], h = glm::cross(ray.direction, e2);
                    const float det = glm::dot(e1, h);
                    if (std::abs(det) < 1e-9f)
                        continue;
                    const auto s = ray.origin - p[0], q = glm::cross(s, e1);
                    const float u = glm::dot(s, h) / det, v = glm::dot(ray.direction, q) / det, far = glm::dot(e2, q) / det;
                    if (u < 0 || v < 0 || u + v > 1 || far <= 0 || far >= seen.far)
                        continue;
                    const auto between = glm::normalize((1 - u - v) * n[0] + u * n[1] + v * n[2]);
                    auto face = glm::normalize(glm::cross(e1, e2));
                    face *= glm::dot(face, between) < 0 ? -1.f : 1.f;
                    seen = {far, glm::dot(face, sun()), glm::dot(between, sun()), id, i, ray.origin + far * ray.direction};
                }
            }
            return seen;
        };
        for (int y = 12; y < height - 12; y += 2)
            for (int x = 12; x < width - 12; x += 2) {
                const auto seen = look(float(x) + .5f, float(y) + .5f);
                // Such places are small on the ball. A few are enough on the wall.
                if (!seen.draw || seen.face > -.01f || seen.between < .04f || (seen.draw == 2 && (y % 10 != 2 || x % 14 != 12)))
                    continue;
                bool whole = true;
                for (int k = 0; k < 9 && whole; ++k) {
                    const auto near = look(float(x) + .5f + 1.5f * float(k % 3 - 1), float(y) + .5f + 1.5f * float(k / 3 - 1));
                    whole = near.draw == seen.draw && near.triangle == seen.triangle;
                }
                if (!whole || (seen.draw == 2 && seen.at.y > 1.1f)) // The sun does reach through the upper edge of the wall.
                    continue;
                ++(seen.draw == 1 ? balls : walls);
                // A ray may run a pixel deep below a face. Some at the edge of the light run deeper and end.
                reads.push_back({shot, {float(x) + .5f, float(y) + .5f}, seen.draw == 1 ? (std::min)(1.f, 8 * seen.between) : 0.f, seen.draw == 1 ? .25f : .002f,
                                 seen.draw == 1 ? "a flat face of a ball" : "a wall before the sun", of});
            }
        if (balls < 5 || walls < 10)
            throw std::logic_error(shot + " reads too few faces: " + std::to_string(balls) + " and " + std::to_string(walls));
    }

    // Places that must look as they do in another picture.
    void alike(const std::string& shot, const std::string& of, std::initializer_list<glm::vec3> places, const render::Perspective& camera, float tolerance, const char* note) {
        for (const auto p : places)
            reads.push_back({shot, camera.project(p).value().uv * glm::vec2(width, height), 1, tolerance, note, of});
    }

    void makeShots() {
#ifdef __EMSCRIPTEN__
        const auto same = [&](const std::string& name) { equal.push_back({name, "maps", "0"}); };
#endif
        shots.push_back({"open", [this] { pose(0); render({}, bare); }});
        shots.push_back({"maps", [this] { render({}, maps); }});
        shots.push_back({"rays", [this] { render({}, rays); }});
        shots.push_back({"rays-again", [this] { render({}, rays); }});
        equal.push_back({"rays", "rays-again", "0"});
        shots.push_back({"off", [this] { render({}, maps); }});
        shots.push_back({"never", [this] { render({.reserved = false}, maps); }});
        equal.push_back({"off", "maps", "0"});
        equal.push_back({"never", "maps", "0"});
#ifdef __EMSCRIPTEN__
        same("rays");
#else
        pose(0);
        compare("rays", "open", scene);
        // One frame after the change, which has to be enough.
        shots.push_back({"moved", [this] { pose(0); render({}, rays); pose(1); render({}, rays); }});
        pose(1);
        compare("moved", "moved-open", scene);
        shots.push_back({"moved-open", [this] { pose(1); render({}, bare); pose(0); }});
        pose(0);
        // Changed while the maps drew.
        shots.push_back({"behind", [this] { pose(0); render({}, rays); pose(1); render({}, maps); render({}, rays); pose(0); }});
        equal.push_back({"behind", "moved", "0"});
        // The same change as an edit of the scene.
        shots.push_back({"rewritten", [this] {
            pose(0);
            render({}, rays);
            bend(scene, 1);
            const render::SceneEdit::Range body{scene.deform.firstVertex, std::uint32_t(rest.size())};
            (void)pipeline->edit({.vertices = {&body, 1}});
            render({}, rays);
            pose(0);
        }});
        equal.push_back({"rewritten", "moved", "0"});
        shots.push_back({"four-open", [this] { render({.four = true}, bare); }});
        shots.push_back({"four", [this] { render({.four = true}, rays); }});
        compare("four", "four-open", scene);
        shots.push_back({"lamp-open", [this] { render({.lamp = true}, bare); }});
        shots.push_back({"lamp", [this] { render({.lamp = true}, rays); }});
        compare("lamp", "lamp-open", scene, true);
        shots.push_back({"glass-open", [this] { render({.glass = true}, bare); }});
        shots.push_back({"glass", [this] { render({.glass = true}, rays); }});
        compare("glass", "glass-open", glazed);
        shots.push_back({"round-open", [this] { render({.round = true}, bare); }});
        shots.push_back({"round", [this] { render({.round = true}, rays); }});
        compareFaces("round", "round-open", round);
        shots.push_back({"flipped-open", [this] { render({.flipped = true}, bare); }});
        shots.push_back({"flipped", [this] { render({.flipped = true}, rays); }});
        compareFaces("flipped", "flipped-open", flipped);
        // Rays look from what wrote the depth. Glass, the other surface of a pixel with four samples and what a mirror
        // shows did not, so there the shadow map of the lamp has to answer.
        shots.push_back({"pane-maps", [this] { render({.lamp = true, .glass = true}, maps); }});
        shots.push_back({"pane", [this] { render({.lamp = true, .glass = true}, rays); }});
        alike("pane", "pane-maps", {{.8f, .5f, -.8f}, {1.2f, .7f, -.8f}, {1.6f, .9f, -.8f}}, above(), .06f, "glass under a lamp");
        shots.push_back({"four-lamp-maps", [this] { render({.four = true, .lamp = true}, maps); }});
        shots.push_back({"four-lamp", [this] { render({.four = true, .lamp = true}, rays); }});
        alike("four-lamp", "four-lamp-maps", {{-1.95f, .15f, -.4f}, {-1.95f, .25f, -.4f}, {-1.95f, .35f, -.4f}, {-1.95f, .45f, -.4f}}, above(), .04f, "outline of a box under a lamp");
        shots.push_back({"mirror-maps", [this] { lampPlace = {.4f, 2.4f, 2}; render({.lamp = true, .mirror = true}, maps, 4); lampPlace = lampAt; }});
        shots.push_back({"mirror", [this] { lampPlace = {.4f, 2.4f, 2}; render({.lamp = true, .mirror = true}, rays, 4); lampPlace = lampAt; }});
        alike("mirror", "mirror-maps", {{-.7f, -.4f, -.8f}, {0, -.6f, -.8f}, {.6f, -.8f, -.8f}}, low(), .04f, "a box in a mirror under a lamp");
        // Rays beside everything that has camera programs of its own. The floor behind the box, and in the sun.
        for (int with = 1; with < int(std::size(others)); ++with) {
            const std::string name = std::string("with-") + others[with].name;
            shots.push_back({name + "-open", [this, with] { render({.with = with}, bare); }});
            shots.push_back({name, [this, with] { render({.with = with}, rays); }});
            const auto at = [](glm::vec3 p) { return above().project(p).value().uv * glm::vec2(width, height); };
            reads.push_back({name, at({-2.62f, 0, -.25f}), 0, .02f, "behind a box", name + "-open"});
            reads.push_back({name, at({-1.5f, 0, 1.2f}), 1, .06f, "in the sun", name + "-open"});
            // Dark, but the maps are too coarse to know: 0.85 of the light arrives there. So this place tells who answered.
            reads.push_back({name, at({.394f, 0, -.476f}), 0, .02f, "a shade that only rays find", name + "-open"});
            if (others[with].wears == Other::panes) {
                // They write no depth that rays could start from. High above the floor they have the maps, as without rays. Close to it
                // they are within the precision of its depth and take what its rays found.
                shots.push_back({name + "-maps", [this, with] { render({.with = with}, maps); }});
                for (int glass = 0; glass < 2; ++glass) {
                    reads.push_back({name, at(lowAt[glass]), 0, .02f, glass ? "glass on the floor" : "a pane on the floor", name + "-open"});
                    alike(name, name + "-maps", {highAt[glass]}, above(), .02f, glass ? "glass above the floor" : "a pane above the floor");
                    for (const auto p : {lowAt[glass], highAt[glass]})
                        reads.push_back({name + "-maps", at(p), .85f, .2f, "a shade that the maps miss", name + "-open"});
                }
            }
        }
        // A thin wire writes no depth either.
        shots.push_back({"wired-open", [this] { render({.lamp = true, .wired = true}, bare); }});
        shots.push_back({"wired-maps", [this] { render({.lamp = true, .wired = true}, maps); }});
        shots.push_back({"wired", [this] { render({.lamp = true, .wired = true}, rays); }});
        reads.push_back({"wired", above().project(wireAt[0]).value().uv * glm::vec2(width, height), 0, .04f, "a wire in the shade of a lamp", "wired-open"});
        alike("wired", "wired-maps", {wireAt[1]}, above(), .06f, "a wire under a lamp");
        // The floor inside a lamp, where nothing stands between them.
        const auto inside = [this](Way way) {
            lampPlace = {.3f, .1f, 1.2f}, lampRadius = .25f;
            render({.lamp = true}, way);
            lampPlace = lampAt, lampRadius = lampSize;
        };
        shots.push_back({"inside-open", [=] { inside(bare); }});
        shots.push_back({"inside", [=] { inside(rays); }});
        alike("inside", "inside-open", {{.3f, 0, 1.2f}, {.2f, 0, 1.25f}, {.4f, 0, 1.15f}, {.3f, 0, 1.38f}, {.48f, 0, 1.2f}}, above(), .04f, "the floor inside a lamp");
        alike("inside", "inside-open", {{.3f, 0, 1.5f}, {.6f, 0, 1.2f}, {.05f, 0, 1.4f}, {.62f, 0, 1.24f}}, above(), .04f, "the floor beside a large lamp");
        // Nothing here to trace, and the state has to say so.
        shots.push_back({"away", [this] {
            lampPlace = {0, 2, -50}, lampRange = 2;
            render({.lamp = true}, rays);
            lampPlace = lampAt, lampRange = 12;
            render({}, rays);
        }});
        equal.push_back({"away", "rays", "0"});
        // Vertices that come in behind an animated body, which then takes another pose.
        shots.push_back({"joined", [this] {
            pose(0);
            joined = scene;
            render({.joined = true}, rays);
            const auto from = std::uint32_t(joined.vertices.size());
            joined.vertices.resize(from + 60000, joined.vertices.back());
            const render::SceneEdit::Range more{from, 60000};
            (void)pipeline->edit({.vertices = {&more, 1}});
            pose(joined, 1);
            render({.joined = true}, rays);
        }});
        equal.push_back({"joined", "moved", "0"});
        // A box that changes its shape while the maps draw, long enough that the memory of its old tree is free again.
        const auto change = [](render::Scene& s) {
            auto& d = s.draws[1];
            const auto [low, high] = std::ranges::minmax(std::span(s.indices).subspan(d.firstIndex, d.indexCount));
            // Three metres tall, for a shadow with a wide edge.
            const auto tall = [](glm::vec3& p) { p.y = (p.y + .3f) * 5 - .3f; };
            for (auto i = low; i <= high; ++i)
                tall(s.vertices[i].position);
            tall(d.minimum), tall(d.maximum);
            return render::SceneEdit::Range{low, high - low + 1};
        };
        shots.push_back({"shaped", [=, this] {
            render({.shaped = true}, rays, 12);
            const auto range = change(shaped);
            (void)pipeline->edit({.vertices = {&range, 1}});
            render({.shaped = true}, maps, 12);
            render({.shaped = true}, rays);
        }});
        shots.push_back({"shaped-open", [this] { render({.shaped = true}, bare); }});
        auto reshaped = shaped;
        (void)change(reshaped);
        compare("shaped", "shaped-open", reshaped);
        // The maps hold what a host shader cuts. A ray would see whole boxes there.
        shots.push_back({"cut-maps", [this] { render({.cut = true}, maps); }});
        shots.push_back({"cut", [this] { render({.cut = true}, rays); }});
        equal.push_back({"cut", "cut-maps", "0"});
        // A box that comes in during play, on the same mesh and with its own.
        shots.push_back({"grown", [this] {
            render({.grown = true}, rays);
            const auto vertices = std::uint32_t(grown.vertices.size()), indices = std::uint32_t(grown.indices.size());
            if (grown.draws.size() == 2)
                (void)render::appendStatic(grown, more());
            const render::SceneEdit::Range v{vertices, std::uint32_t(grown.vertices.size()) - vertices}, i{indices, std::uint32_t(grown.indices.size()) - indices};
            (void)pipeline->edit({.vertices = {&v, 1}, .indices = {&i, 1}});
            render({.grown = true}, rays);
        }});
        auto after = grown;
        (void)render::appendStatic(after, more());
        compare("grown", "grown-open", after);
        shots.push_back({"grown-open", [this] { render({.grown = true}, bare); }});
        // The pipeline refuses rays without their cameras. The game asks again without rays and plays on with the maps.
        shots.push_back({"unstaged", [this] {
            bool refused = false;
            try {
                render({.unstaged = true}, rays);
            } catch (const std::exception& e) {
                refused = std::string_view(e.what()).find("Call raysynapse_stage_ray_shadows") != std::string_view::npos;
            }
            if (!refused)
                throw std::runtime_error("Rays without their cameras were not refused by name");
            render({.reserved = false, .unstaged = true}, maps);
        }});
        equal.push_back({"unstaged", "maps", "0"});
#endif
        shots.push_back({"refused", [this] { refuse(); render({}, maps); }});
    }
    static render::Scene more() {
        render::MeshBuilder b;
        const auto white = b.material({.name = "New", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
        (void)b.mesh(b.geometry(render::box(.8f, .3f, .3f)), white, glm::translate(glm::mat4(1), glm::vec3(1, .7f, .2f)));
        return b.finish();
    }

    void refuse() {
        std::string text = "[";
        const auto attempt = [&](const char* name, const char* expected, const std::function<void()>& run) {
            std::string message = "accepted";
            try {
                run();
            } catch (const std::exception& e) {
                message = e.what();
            }
            text += std::string(text.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","expected":")" + expected + R"(","message":")" + message + "\"}";
        };
        use({});
        const render::ViewInput view{.camera = above(), .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false, .cut = false};
        const auto with = [&](gpu::RayShadows r) {
            gpu::Effects fx{.extent = 10, .indirect = 0, .feedback = 0, .samples = 1};
            fx.rayShadows = r;
            pipeline->draw(view, gpu::Lighting{}, fx, Bare{});
        };
        attempt("lamps", "at most 4", [&] { with({.enabled = true, .lamps = 5}); });
        attempt("no rays", "in [1, 256]", [&] { with({.enabled = true, .rays = 0}); });
        attempt("too many rays", "in [1, 256]", [&] { with({.enabled = true, .rays = 257}); });
        attempt("numbers of a disabled effect", "accepted", [&] { with({.enabled = false, .lamps = 9, .rays = 0}); });
        pipeline.reset();
        auto folder = shaders;
        const auto make = [&](gpu::Quality q) {
            gpu::Config small{.width = 64, .height = 64, .shaderDirectory = folder, .repeatable = true};
            small.canvas = canvas;
            gpu::Pipeline p(scene, small, q);
        };
        attempt("forward", "Quality::photometric", [&] { make({.rayShadows = true}); });
        attempt("traced frames", "Tracing::automatic", [&] { make({.tracing = gpu::Tracing::automatic, .photometric = true, .rayShadows = true}); });
#ifndef __EMSCRIPTEN__
        folder = withoutRays();
        attempt("cameras that are not staged", "raysynapse_stage_ray_shadows", [&] { make({.photometric = true, .shadowPages = 8, .rayShadows = true}); });
        std::filesystem::remove_all(folder);
#endif
        refusals = text + "]";
    }

    void draw(std::size_t shot) { shots.at(shot).draw(); }
    std::string describe() const {
        std::ostringstream text;
        text << std::setprecision(9) << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ']';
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
} // namespace raycheck
