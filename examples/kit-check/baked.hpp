// SPDX-License-Identifier: MIT
#pragma once
// Baked light on both players: kit-check --baked (docs/baked-light.md). A wall of white patches
// carries known values in Scene::baked and DrawStyle::baked. Most shots read exposed linear
// green (Measurement::exposed). describe() lists where to read each shot and the value to
// expect, and baked.mjs compares them.
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/append.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/skinning.hpp>
#include <raysynapse/render/thin.hpp>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace bakedcheck {
using namespace raysynapse;
inline constexpr unsigned width = 960, height = 540;
inline constexpr float albedo = .5f, spacing = 1.2f, side = 1.f;
inline constexpr glm::vec3 ambient{.6f, .5f, .4f};

enum Patch : unsigned {
    neutral, closed, half, bounce, ramp, styled, both, host, lobed, metal, moved, swayed, skinned, patchCount
};
inline constexpr unsigned columns = 7;

inline glm::vec3 centre(unsigned patch) {
    return {(float(patch % columns) - 3) * spacing, 1.9f - float(patch / columns) * spacing, 0};
}
// Looks at the wall from straight ahead.
inline render::Perspective front() {
    render::Perspective c{{0, 1.3f, 6}, {0, 0, -1}, .8f, float(width) / height, .1f, 40};
    c.orthoHeight = 5;
    return c;
}
// The same wall through a long lens. The atmosphere refuses an orthographic camera.
inline render::Perspective lens() {
    return {{0, 1.3f, 20}, {0, 0, -1}, 2 * std::atan(2.5f / 20), float(width) / height, .1f, 40};
}
// Looks down at a mirror in front of the wall.
inline render::Perspective low() {
    const glm::vec3 eye(0, 1.6f, 6);
    return {eye, glm::normalize(glm::vec3(0, .2f, 0) - eye), .9f, float(width) / height, .1f, 40};
}

struct Policy : render::ScenePolicy {
    const std::vector<render::BakedLight>* styles = nullptr;
    const std::vector<render::BakedLean>* leans = nullptr;
    unsigned dimmed = ~0u; // This draw's shader takes away `dim` of its stored bounce.
    float dim = 0;
    const render::clusters::Set* clusters = nullptr;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (clusters && id < clusters->draws.size())
            style.clusters = clusters->draws[id];
        if (styles && id < styles->size())
            style.baked = (*styles)[id];
        if (leans)
            style.bakedLean = (*leans)[id];
        if (id == dimmed)
            style.parameters.x = dim;
    }
};

enum Setup { stock, plain, pages, four, occluded, sky, distant, mirrored, thin, foggy, gathered, gathered4, triangles, triangles4 };
// Whether every patch has 2,048 triangles that also come as clusters, for Quality::virtualGeometry.
inline bool tiles(Setup setup) { return setup >= gathered; }
enum Values { own, neutrals, none }; // What Scene::baked holds: the values of the patches, neutral ones or nothing.
struct Read {
    std::string shot;
    glm::vec2 at;
    float value;     // Expected linear green, or a share of `of` when that names another shot.
    float tolerance; // Relative. Absolute for an expected 0.
    std::string note;
    std::string of;
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<Read> reads;
    std::vector<std::array<std::string, 3>> equal; // Two shots and the largest difference in codes.
    std::string refusals = "[]";
    std::string states; // What Pipeline::virtualGeometry() said, in the form of `refusals`.
    std::filesystem::path shaders, models;
    bool debug;
    std::string canvas;
    render::Scene scene, grown;
    std::array<unsigned, patchCount> draws{};
    unsigned floorDraw = 0;
    std::vector<render::BakedLight> styles, stream;
    std::vector<render::BakedLean> leans;
    std::vector<render::Vertex> bar;
    std::vector<render::SkinWeights> weights;
    std::optional<render::Skinning> skinning;
    materials::Environment environment;
    std::unique_ptr<render::atmosphere::Atlas> air;
    gpu::ReflectionPlane surface{{0, 0, 2}, {0, 1, 0}, {1, 0, 0}, {6, 2}, .5f};
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup current = stock;
    Values held = own;
    bool tiled = false;
    // A browser allocation can settle only between calls into Wasm. Keep the
    // same pipeline for the next attempt and never count the temporary fallback.
    std::size_t pendingShot = 0;
    bool waiting = false;
    bool stale = false; // A shot changed the scene or the pipeline for itself. Build both again.

    // The four lamps that carry a channel and one without, all over the wall.
    std::vector<render::lights::Light> lamps(int only = -2) const {
        std::vector<render::lights::Light> out;
        for (int i = -1; i < 4; ++i) {
            if (only != -2 && only != i)
                continue;
            render::lights::Light light;
            light.position = {float(i) * .8f - 1, 1.3f, 4};
            light.intensity = glm::vec3(12.f + 6 * float(i + 1));
            light.bakedLamp = only == -2 ? i : -1;
            out.push_back(light);
        }
        return out;
    }

    static render::BakedLight value(unsigned patch) {
        switch (patch) {
        case closed: return render::bakeLight({0, 0, 0}, 0, {0, 1, 0, 0});
        case half: return render::bakeLight({0, 0, 0}, .5f, {0, 0, 1, 0});
        case bounce: return render::bakeLight({.4f, .2f, .1f}, 0, {0, 0, 0, 1});
        case styled: return {};
        case both: return render::bakeLight({.1f, .2f, .3f}, .5f, {1, 1, 0, 0});
        case host:
        case swayed:
        case lobed: return render::bakeLight({0, .1f, 0}, .5f, {.5f, .5f, .5f, .5f});
        case metal: return render::bakeLight({.4f, .4f, .4f}, 0, {0, 0, 0, 0});
        default: return {};
        }
    }
    static render::BakedLight style(unsigned patch) {
        switch (patch) {
        case styled: return render::bakeLight({0, 0, 0}, .5f, {0, 1, 0, 0});
        case both: return render::bakeLight({.4f, .4f, .4f}, .5f, {0, 1, 1, 0});
        case host:
        case swayed:
        case lobed: return render::bakeLight({0, .2f, 0}, .5f, {1, 0, 1, 0}); // A lobed draw ignores it.
        case moved: return render::bakeLight({0, .1f, 0}, .25f, {0, 0, 0, 1});
        case skinned: return render::bakeLight({0, .3f, 0}, .25f, {1, 0, 0, 0});
        default: return {};
        }
    }

    // Which side the light of style() comes from. Every patch faces +z unless a shot turns it.
    static render::BakedLean lean(unsigned patch) {
        switch (patch) {
        case neutral: return {.sky = {0, 0, -1}};
        case styled: return {.bounce = {0, 0, 1}, .sky = {0, 0, .6f}};
        case both: return {.bounce = {0, 0, -.6f}, .sky = {.9f, 0, 0}};
        case host:
        case swayed: return {.bounce = {0, 0, .9f}, .sky = {0, .9f, -.6f}};
        case lobed: return {.bounce = {0, 0, 1.5f}, .sky = {0, 0, 1.5f}}; // Ignored like its style.
        case moved: return {.bounce = {0, 0, 1.2f}, .sky = {.9f, 0, 0}};
        case skinned: return {.bounce = {0, .9f, -.3f}, .sky = {0, 0, -1.5f}};
        default: return {};
        }
    }

    Check(const std::filesystem::path& directory, const std::filesystem::path& folder, bool debugLayer, std::string selector = "#view")
        : shaders(directory), models(folder), debug(debugLayer), canvas(std::move(selector)) {
        build(false);
        environment = materials::bakeEnvironment(1, 1, std::array{glm::vec3(.5f)}, 64, 64);
        makeShots();
    }
    void build(bool clusters) {
        tiled = clusters;
        render::Scene tile; // cluster-models.mjs makes it.
        if (clusters)
            tile = assets::loadScene(models / "tile.pack");
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        render::MeshBuilder b;
        const auto white = b.material({.name = "White", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        const auto shaded = b.material({.name = "Host", .base = {albedo, albedo, albedo, 1}, .roughness = 1, .shader = 0});
        const auto waving = b.material({.name = "Vertex host", .base = {albedo, albedo, albedo, 1}, .roughness = 1,
                                        .shader = 1, .displacement = clusters ? .01f : 0.f});
        render::Material cloth{.name = "Lobes", .base = {albedo, albedo, albedo, 1}, .roughness = 1};
        cloth.lobes.specular = .5f;
        const auto lobes = b.material(cloth);
        const auto steel = b.material({.name = "Metal", .base = {.8f, .8f, .8f, 1}, .roughness = .4f, .metallic = 1});
        const auto glossy = b.material({.name = "Mirror", .base = {.95f, .95f, .95f, 1}, .roughness = .05f, .metallic = 1});
        // Four vertices per patch, except the ramp, whose value changes along x.
        for (unsigned i = 0; i < skinned; ++i)
            draws[i] = unsigned(b.mesh(b.geometry(clusters ? render::Geometry{tile.vertices, tile.indices} : render::plane(side, side, i == ramp ? 8 : 1, 1)),
                                       i == host ? shaded : i == swayed ? waving : i == lobed ? lobes : i == metal ? steel : white,
                                       at(centre(i))).index());
        floorDraw = unsigned(b.mesh(b.geometry(render::plane(12, 4)), glossy,
                                    glm::rotate(at({0, 0, 2}), -glm::half_pi<float>(), {1, 0, 0})).index());
        scene = b.finish();
        scene.baked.resize(scene.vertices.size());
        for (unsigned i = 0; i < skinned; ++i)
            for (unsigned k = 0; k < scene.draws[draws[i]].indexCount; ++k) {
                const auto v = scene.indices[scene.draws[draws[i]].firstIndex + k];
                scene.baked[v] = i == ramp ? render::bakeLight({0, 0, 0}, glm::clamp(scene.vertices[v].position.x / side + .5f, 0.f, 1.f))
                                           : value(i);
            }
        // The animated tail lies past the end of the stream, so its vertices are neutral.
        const auto shape = render::plane(side, side);
        bar = shape.vertices;
        scene.deform.firstDraw = std::uint32_t(scene.draws.size());
        scene.deform.firstVertex = std::uint32_t(scene.vertices.size());
        const auto first = std::uint32_t(scene.indices.size());
        for (const auto index : shape.indices)
            scene.indices.push_back(scene.deform.firstVertex + index);
        scene.vertices.insert(scene.vertices.end(), bar.begin(), bar.end());
        scene.nodes.push_back({.name = "Skinned"});
        scene.nodes.back().local = at(centre(skinned));
        draws[skinned] = scene.deform.firstDraw;
        scene.draws.push_back({std::uint32_t(scene.nodes.size() - 1), scene.draws[draws[neutral]].material, first,
                               std::uint32_t(shape.indices.size()), glm::vec3(-1), glm::vec3(1)});
        scene.updateWorld();
        if (clusters) {
            scene.clusters.meshes = tile.clusters.meshes;
            scene.clusters.draws.assign(scene.draws.size(), render::clusters::NONE);
            for (unsigned i = 0; i < skinned; ++i)
                scene.clusters.draws[draws[i]] = 0;
        }
        stream = scene.baked;
        styles.resize(scene.draws.size());
        for (unsigned i = 0; i < patchCount; ++i)
            styles[draws[i]] = style(i);
        leans.resize(scene.draws.size());
        for (unsigned i = 0; i < patchCount; ++i)
            leans[draws[i]] = lean(i);
        weights.assign(bar.size(), {});
        for (auto& w : weights)
            w.weights[0] = 1;
    }

    gpu::Quality quality(Setup setup) {
        gpu::Quality q{.photometric = true, .bakedLight = setup != plain};
        q.shaders = {"plain", "wave"};
        q.lobes = true;
        q.skinning = &*skinning;
        if (setup == pages || tiles(setup))
            q.shadowPages = 24;
        if (setup == four || setup == gathered4 || setup == triangles4)
            q.sceneSamples = 4;
        q.virtualGeometry = setup == gathered || setup == gathered4 ? 64 : 0;
        if (setup == occluded) {
            q.ambientOcclusion = true;
            q.outputPass = true;
        }
        if (setup == sky) {
            if (!air)
                air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
            q.atmosphere = air.get();
            q.shaders.clear();
            q.lobes = false;
        }
        if (setup == distant)
            q.environment = &environment;
        if (setup == foggy)
            q.fogTile = 16;
        if (setup == mirrored) {
            q.screenReflections = true;
            q.reflectionPlanes = {&surface, 1};
        }
        return q;
    }
    void use(Setup setup, Values values = own) {
        if (pipeline && setup == current && values == held && !stale)
            return;
        stale = false;
        pipeline.reset(); // One pipeline per window.
        if (tiles(setup) != tiled)
            build(tiles(setup));
        // The plain pipeline must refuse the stream, so it draws the scene without one.
        scene.baked = setup == plain || values == none ? std::vector<render::BakedLight>{} : stream;
        if (values == neutrals)
            std::ranges::fill(scene.baked, render::BakedLight{});
        scene.materials[scene.draws[draws[host]].material].shader = setup == sky ? -1 : 0;
        scene.materials[scene.draws[draws[swayed]].material].shader = setup == sky ? -1 : 1;
        scene.thin.clear();
        if (setup == thin) { // One patch draws through the thin feature program, wider than any pixel.
            scene.thin.resize(scene.vertices.size());
            const auto& d = scene.draws[draws[half]];
            for (unsigned k = 0; k < d.indexCount; ++k)
                scene.thin[scene.indices[d.firstIndex + k]].across = {1, 0, 0, side};
        }
        const render::SkinActor actor{.rest = bar, .weights = weights, .joints = 1,
                                      .firstVertex = scene.deform.firstVertex};
        skinning.emplace(scene, std::span(&actor, 1));
        const glm::mat4 pose(1);
        if (!skinning->setPalette(0, std::span(&pose, 1)))
            throw std::runtime_error("Skinning rejected the palette");
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
        c.canvas = canvas;
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, quality(setup));
        if (setup == pages || tiles(setup))
            pipeline->setShadowPages(render::shadows::Options{.directional = true});
        current = setup, held = values;
    }

    struct Frame {
        Setup setup = stock;
        bool measured = true;
        glm::vec3 fill = ambient;
        std::vector<render::lights::Light> lights;
        bool styled = true;  // Pass DrawStyle::baked.
        bool leaning = false; // Pass DrawStyle::bakedLean too.
        bool mirror = false; // Show the glossy floor from a low camera.
        float dim = 0;       // Share of the host patch's bounce that plain.slang takes away.
        int channel = 1;
        Values values = own;
    };
    void render(const Frame& f) {
        use(f.setup, f.values);
        for (auto& node : scene.nodes)
            node.visible = true;
        scene.nodes[scene.draws[floorDraw].node].visible = f.mirror;
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = glm::vec3(0);
        light.ambient = f.fill;
        gpu::Effects fx{.extent = 12, .indirect = 0, .feedback = 0, .reflections = f.mirror ? 1.f : 0.f, .samples = 1};
        fx.packedMotion = true;
        fx.ambientOcclusion.enabled = f.setup == occluded;
        if (f.setup == distant)
            fx.environmentScale = 1;
        if (f.measured) {
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = f.channel;
        }
        pipeline->setLights(f.lights);
        render::ViewInput view{.camera = f.mirror ? low() : f.setup == sky ? lens() : front(), .width = width, .height = height,
                               .sampling = render::Sampling::single, .jitter = false, .cut = !f.mirror};
        Policy policy;
        policy.styles = f.styled ? &styles : nullptr;
        policy.leans = f.leaning ? &leans : nullptr;
        policy.dimmed = draws[host], policy.dim = f.dim;
        policy.clusters = &scene.clusters;
        // A reflection continues from the frame before it. Clusters come to the graphics card with a frame.
        for (int i = 0; i < (f.mirror || tiles(f.setup) ? 4 : 1); ++i)
            pipeline->draw(view, light, fx, policy);
        if (f.setup == gathered || f.setup == gathered4) {
            const auto geometry = pipeline->virtualGeometry();
            waiting = geometry.technique == gpu::GeometryTechnique::levels && geometry.waiting != 0;
        }
    }

    static glm::vec2 pixel(glm::vec3 p, const render::Perspective& camera) {
        const auto projected = camera.project(p);
        if (!projected)
            throw std::logic_error("Read point outside the view");
        return projected->uv * glm::vec2(width, height);
    }
    void read(const std::string& shot, unsigned patch, float expected, float tolerance, const std::string& note,
              const std::string& of = {}, float x = 0) {
        reads.push_back({shot, pixel(centre(patch) + glm::vec3(x, 0, 0), shot == "atmosphere" ? lens() : front()), expected, tolerance, note, of});
    }

    // Every setup must show the same patches. Green only.
    void wall(const std::string& name, Setup setup, bool complete = true) {
        shots.push_back({name, [this, setup] { render({.setup = setup}); }});
        const float a = ambient.y * albedo;
        const float gloss = 1.05f; // The bounce adds up to 5% as the specular reflection of the white patch.
        read(name, neutral, a, .01f, "neutral");
        read(name, closed, 0, .002f, "closed to the sky");
        read(name, half, a * .5f, .01f, "half the sky");
        for (const float x : {-.3f, 0.f, .3f})
            read(name, ramp, a * (x + .5f), .02f, "ramp", {}, x);
        read(name, styled, a * .5f, .01f, "half the sky by DrawStyle");
        const auto lit = [&](unsigned patch, float skyShare, float bounced, const std::string& note) {
            // Between the diffuse answer and the diffuse answer with the bounce's gloss.
            const float low = a * skyShare + bounced * albedo, high = a * skyShare + bounced * albedo * gloss;
            read(name, patch, .5f * (low + high), .5f * (high - low) / low + .01f, note);
        };
        lit(bounce, 0, .2f, "vertex bounce");
        lit(both, .25f, .2f + .4f * .5f, "vertex and draw together");
        lit(moved, .25f, .1f, "draw bounce on a still patch");
        lit(skinned, .25f, .3f, "draw bounce on a skinned patch");
        if (!complete)
            return;
        lit(host, .25f, .1f + .2f * .5f, "host shader");
        lit(swayed, .25f, .1f + .2f * .5f, "host vertex shader");
        reads.back().value /= a; // wave.slang draws stripes. Compare with the same patch without a bake.
        reads.back().of = "open";
        lit(lobed, .5f, .1f, "lobes keep their vertices' values");
    }

    void makeShots() {
        shots.push_back({"plain", [this] { render({.setup = plain, .measured = false, .lights = lamps(), .styled = false}); }});
        shots.push_back({"open", [this] { render({.setup = plain, .styled = false}); }});
        // Neutral values on a pipeline that reads them give the picture of one that does not.
        shots.push_back({"neutral", [this] {
            const auto kept = stream;
            stream.clear();
            render({.measured = false, .lights = lamps(), .styled = false});
            stream = kept;
            stale = true;
        }});
        equal.push_back({"plain", "neutral", "1"});
        wall("wall", stock);
        // Red and blue of the coloured bounce.
        for (const auto& [name, channel, expected] : {std::tuple{"wall-red", 0, .4f}, std::tuple{"wall-blue", 2, .1f}}) {
            shots.push_back({name, [this, channel] { render({.channel = channel}); }});
            read(name, bounce, expected * albedo * 1.025f, .035f, "coloured bounce");
        }
        const float shine = gpu::detail::reflectionWeight(glm::vec3(.8f), .4f, 1).y;
        read("wall", metal, .4f * shine, .02f, "bounce on metal");
        // Each lamp alone without a channel gives the sums the open shares must produce. The baked
        // bounce stays in every shot, so the sums take the shots without a lamp into account.
        shots.push_back({"dark", [this] { render({.fill = glm::vec3(0), .styled = false}); }});
        shots.push_back({"dark-styled", [this] { render({.fill = glm::vec3(0)}); }});
        for (int i = -1; i < 4; ++i)
            shots.push_back({"lamp-" + std::to_string(i + 1),
                             [this, i] { render({.fill = glm::vec3(0), .lights = lamps(i), .styled = false}); }});
        makeLamps("lamps", stock);
        wall("pages", pages);
        makeLamps("lamps-pages", pages);
        wall("msaa", four);
        makeLamps("lamps-msaa", four);
        wall("occlusion", occluded);
        wall("fog-program", foggy);
        wall("thin", thin);
        wall("atmosphere", sky, false);
        makeLean();
        makeDim();
        makeMirror();
        makeDistant();
        makeEdits();
        makeClusters();
        shots.push_back({"refused", [this] { refuse(); render({}); }});
    }
    void makeLamps(const std::string& name, Setup setup) {
        shots.push_back({name, [this, setup] { render({.setup = setup, .fill = glm::vec3(0), .lights = lamps()}); }});
        // Shares of the lamps with channels 0 to 3, from value() and style().
        const auto sum = [&](unsigned patch, glm::vec4 shares) {
            std::string of = "dark-styled+lamp-0";
            for (int i = 0; i < 4; ++i)
                of += "+" + std::to_string(shares[i]) + "*lamp-" + std::to_string(i + 1);
            of += "+" + std::to_string(-1 - shares.x - shares.y - shares.z - shares.w) + "*dark";
            read(name, patch, 1, .01f, "lamp shares", of);
        };
        sum(neutral, {1, 1, 1, 1});
        sum(closed, {0, 1, 0, 0});
        sum(half, {0, 0, 1, 0});
        sum(bounce, {0, 0, 0, 1});
        sum(styled, {0, 1, 0, 0});
        sum(both, {0, 1, 0, 0});
        sum(host, {128 / 255.f, 0, 128 / 255.f, 0});
        sum(swayed, {128 / 255.f, 0, 128 / 255.f, 0});
        sum(lobed, glm::vec4(128 / 255.f));
        sum(moved, {0, 0, 0, 1});
        sum(skinned, {1, 0, 0, 0});
    }
    // The light of a draw leans to one side: brighter where a surface faces it, darker behind.
    void makeLean() {
        const float a = ambient.y * albedo;
        const auto expect = [&](const std::string& shot, unsigned patch, float skyShare, float bounced, const char* note,
                                const std::string& of = {}) {
            const float low = a * skyShare + bounced * albedo, high = a * skyShare + bounced * albedo * 1.05f;
            const float scale = of.empty() ? 1 : a;
            read(shot, patch, low > 0 ? .5f * (low + high) / scale : 0,
                 low > 0 ? .5f * (high - low) / low + .02f : .002f, note, of);
        };
        for (const auto& [name, setup] : {std::pair{"lean", stock}, std::pair{"lean-pages", pages}, std::pair{"lean-msaa", four}}) {
            shots.push_back({name, [this, setup] { render({.setup = setup, .leaning = true}); }});
            expect(name, neutral, 0, 0, "sky from behind");
            expect(name, half, .5f, 0, "no lean of its own");
            expect(name, styled, .5f * 1.6f, 0, "sky from the front");
            expect(name, both, .25f, .2f + .4f * .5f * .4f, "bounce from behind, sky from the side");
            expect(name, host, .25f * .4f, .1f + .2f * .5f * 1.9f, "host shader");
            expect(name, swayed, .25f * .4f, .1f + .2f * .5f * 1.9f, "host vertex shader", "open");
            expect(name, lobed, .5f, .1f, "lobes keep their vertices' values");
            expect(name, moved, .25f, .1f * 2.2f, "bounce from the front");
            expect(name, skinned, 0, .3f * .7f, "sky clamped at zero on a skinned patch");
        }
        // The lean is a direction in the world. Turn the patch 45 degrees to the right under it.
        shots.push_back({"lean-turned", [this] {
            auto& node = scene.nodes[scene.draws[draws[moved]].node];
            const auto kept = node.local;
            node.local = glm::rotate(kept, glm::quarter_pi<float>(), {0, 1, 0});
            scene.updateWorld();
            render({.leaning = true});
            node.local = kept;
            scene.updateWorld();
        }});
        const float across = glm::one_over_root_two<float>();
        expect("lean-turned", moved, .25f * (1 + .9f * across), .1f * (1 + 1.2f * across), "turned towards the sky's side");
    }
    // A surface shader takes stored bounce away, as when the lamp behind it goes out. The sky stays.
    void makeDim() {
        const float a = ambient.y * albedo;
        for (const auto& [name, setup] : {std::pair{"dim", stock}, std::pair{"dim-pages", pages}, std::pair{"dim-msaa", four}})
            for (const float left : {.25f, 0.f}) {
                const auto shot = std::string(name) + (left > 0 ? "" : "-out");
                shots.push_back({shot, [this, setup, left] { render({.setup = setup, .dim = 1 - left}); }});
                const float bounced = (.1f + .2f * .5f) * left, low = a * .25f + bounced * albedo;
                read(shot, host, low + bounced * albedo * .025f, .015f, "bounce scaled by the host shader");
                read(shot, half, a * .5f, .01f, "another draw");
            }
    }
    // The planar mirror draws the wall a second time through the camera programs.
    void makeMirror() {
        const auto shot = [this] { render({.setup = mirrored, .mirror = true}); };
        shots.push_back({"mirror", shot});
        const auto image = [&](unsigned patch) {
            auto p = centre(patch);
            p.y = -p.y;
            return pixel(p, low());
        };
        const auto share = [&](unsigned patch, float expected, float tolerance, const char* note) {
            reads.push_back({"mirror", image(patch), expected, tolerance, note, "mirror@" + std::to_string(neutral)});
        };
        reads.push_back({"mirror", image(neutral), ambient.y * albedo * .93f, .06f, "mirrored neutral patch", {}});
        // Patches of the lower row stand nearer to the floor. Read the upper row like the reference.
        share(closed, 0, .01f, "mirrored closed patch");
        share(half, .5f, .02f, "mirrored half patch");
        share(styled, .5f, .02f, "mirrored DrawStyle");
        share(bounce, .2f / ambient.y * 1.025f, .035f, "mirrored bounce");
    }
    void makeDistant() {
        // The environment follows the share of the sky, its gloss included.
        shots.push_back({"environment", [this] { render({.setup = distant, .fill = glm::vec3(0)}); }});
        shots.push_back({"environment-open",
                         [this] { render({.setup = distant, .fill = glm::vec3(0), .styled = false}); }});
        read("environment", closed, 0, .002f, "environment on a closed patch");
        read("environment", half, .5f, .01f, "environment on a half patch", "environment-open@" + std::to_string(neutral));
        read("environment", styled, .5f, .01f, "environment by DrawStyle", "environment-open");
        read("environment", moved, 1, .015f, "environment and bounce", "0.25*environment-open+dark-styled");
    }
    void makeEdits() {
        // A live edit rewrites the values of listed vertices.
        shots.push_back({"edited", [this] {
            render({});
            const auto& d = scene.draws[draws[closed]];
            const auto [low, high] = std::ranges::minmax(std::span(scene.indices).subspan(d.firstIndex, d.indexCount));
            for (auto v = low; v <= high; ++v)
                scene.baked[v] = render::bakeLight({0, 0, 0}, .75f);
            const render::SceneEdit::Range range{low, high - low + 1};
            (void)pipeline->edit({.vertices = {&range, 1}});
            render({});
            stale = true;
        }});
        read("edited", closed, ambient.y * albedo * .75f, .01f, "edited patch");
        read("edited", half, ambient.y * albedo * .5f, .01f, "its neighbour");
        read("edited", styled, ambient.y * albedo * .5f, .01f, "a DrawStyle beside it");
        // Appended meshes grow the stream. The first of three arrives without values.
        shots.push_back({"grown", [this] {
            stale = true;
            pipeline.reset();
            grown = part(closed, true);
            gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .debug = debug, .repeatable = true};
            c.canvas = canvas;
            pipeline = std::make_unique<gpu::Pipeline>(grown, c, gpu::Quality{.photometric = true, .bakedLight = true});
            const auto show = [&] {
                gpu::Lighting light;
                light.radiance = glm::vec3(0);
                light.ambient = ambient;
                gpu::Effects fx{.extent = 12, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
                fx.measurement = gpu::Measurement::exposed;
                fx.channel = 1;
                pipeline->draw({.camera = front(), .width = width, .height = height, .cut = true}, light, fx);
            };
            show();
            for (const auto& [patch, valued] : {std::pair{neutral, false}, std::pair{half, true}}) {
                const auto vertices = std::uint32_t(grown.vertices.size()), indices = std::uint32_t(grown.indices.size());
                render::appendStatic(grown, part(patch, valued));
                const render::SceneEdit::Range v{vertices, std::uint32_t(grown.vertices.size()) - vertices},
                    n{indices, std::uint32_t(grown.indices.size()) - indices};
                (void)pipeline->edit({.vertices = {&v, 1}, .indices = {&n, 1}});
                show();
            }
        }});
        read("grown", closed, 0, .002f, "first mesh");
        read("grown", neutral, ambient.y * albedo, .01f, "appended without values");
        read("grown", half, ambient.y * albedo * .5f, .01f, "appended with values");
    }
    // The same wall with Quality::virtualGeometry. Clusters have no values of their own.
    void makeClusters() {
        const auto says = [this](const std::string& name, unsigned count, const char* reason) {
            if (waiting)
                return;
            const auto s = pipeline->virtualGeometry();
            states += (states.empty() ? "" : ",") + std::string(R"({"case":")") + name + R"( by virtual geometry","expected":")" + std::to_string(count) + " draws from clusters. " + reason +
                      R"(","message":")" + std::to_string(s.technique == gpu::GeometryTechnique::clusters ? s.draws : 0) + " draws from clusters. " + s.reason + R"("})";
        };
        static constexpr auto NINE = "9 draws from triangles: Scene::baked has values for its vertices", ONE = "1 draw from triangles: Scene::baked has values for its vertices";
        const auto shot = [&, says](const std::string& name, const Frame& f, unsigned count, const char* reason) {
            shots.push_back({name, [this, says, name, f, count, reason] { render(f), says(name, count, reason); }});
        };
        // Three patches have neutral vertices. The others keep their triangles and show the same as ever.
        wall("clusters", gathered);
        shots.back().draw = [this, says] { render({.setup = gathered}), says("clusters", 3, NINE); };
        makeLamps("lamps-clusters", gathered);
        // Without values for the vertices all of them come from clusters, with one value for each draw.
        const float a = ambient.y * albedo;
        const auto expect = [&](const std::string& name, unsigned patch, float skyShare, float bounced, const char* note) {
            const float scale = patch == swayed ? a : 1; // Stripes, as in wall().
            const float low = a * skyShare + bounced * albedo, high = a * skyShare + bounced * albedo * 1.05f;
            read(name, patch, .5f * (low + high) / scale, low > 0 ? .5f * (high - low) / low + .02f : .002f, note, patch == swayed ? "open" : "");
        };
        for (const auto& [name, setup, values] : {std::tuple{"clusters-draws", gathered, neutrals}, std::tuple{"clusters-none", gathered, none}, std::tuple{"clusters-msaa", gathered4, neutrals}}) {
            shot(name, {.setup = setup, .values = values}, 12, "");
            for (const unsigned patch : {neutral, closed, half, bounce, ramp, lobed})
                expect(name, patch, 1, 0, "open from clusters");
            expect(name, styled, .5f, 0, "half the sky by DrawStyle from clusters");
            expect(name, both, .5f, .4f, "draw bounce from clusters");
            expect(name, host, .5f, .2f, "host shader from clusters");
            expect(name, swayed, .5f, .2f, "host vertex shader from clusters");
            expect(name, moved, .25f, .1f, "another draw bounce from clusters");
        }
        shot("clusters-lean", {.setup = gathered, .leaning = true, .values = neutrals}, 12, "");
        expect("clusters-lean", neutral, 0, 0, "sky from behind on clusters");
        expect("clusters-lean", styled, .5f * 1.6f, 0, "sky from the front on clusters");
        expect("clusters-lean", both, .5f, .4f * .4f, "bounce from behind on clusters");
        expect("clusters-lean", host, .5f * .4f, .2f * 1.9f, "host shader on clusters");
        expect("clusters-lean", swayed, .5f * .4f, .2f * 1.9f, "host vertex shader on clusters");
        expect("clusters-lean", moved, .25f, .1f * 2.2f, "bounce from the front on clusters");
        expect("clusters-lean", lobed, 1, 0, "lobes ignore the draw on clusters");
        shot("clusters-dim", {.setup = gathered, .dim = .75f, .values = neutrals}, 12, "");
        expect("clusters-dim", host, .5f, .2f * .25f, "bounce scaled by the host shader on clusters");
        // The picture of every triangle.
        for (const auto& [name, setup, full, values, count, reason] : {std::tuple{"clusters-lit", gathered, triangles, neutrals, 12u, ""}, std::tuple{"clusters-lit-msaa", gathered4, triangles4, neutrals, 12u, ""},
                                                                       std::tuple{"clusters-lit-own", gathered, triangles, own, 3u, NINE}}) {
            shot(name, {.setup = setup, .measured = false, .lights = lamps(), .values = values}, count, reason);
            shots.push_back({std::string(name) + "-full", [this, full, values] { render({.setup = full, .measured = false, .lights = lamps(), .values = values}); }});
            equal.push_back({name, std::string(name) + "-full", "1"});
        }
        // One patch gets values while the game runs, and loses them again.
        for (const bool back : {false, true}) {
            const std::string name = back ? "clusters-cleared" : "clusters-edited";
            shots.push_back({name, [this, says, name, back] {
                if (!waiting)
                    stale = true;
                render({.setup = gathered, .values = none});
                if (waiting)
                    return; // Finish allocation before either edit, without recreating the pipeline.
                const auto& d = scene.draws[draws[closed]];
                const auto [low, high] = std::ranges::minmax(std::span(scene.indices).subspan(d.firstIndex, d.indexCount));
                const render::SceneEdit::Range range{low, high - low + 1};
                for (int step = 0; step <= int(back); ++step) {
                    scene.baked.resize(high + 1);
                    std::fill(scene.baked.begin() + low, scene.baked.end(), step ? render::BakedLight{} : render::bakeLight({0, 0, 0}, .75f));
                    (void)pipeline->edit({.vertices = {&range, 1}});
                    render({.setup = gathered, .values = none});
                    if (waiting)
                        throw std::runtime_error("Cluster storage changed during " + name);
                }
                says(name, back ? 12 : 11, back ? "" : ONE);
                stale = true;
            }});
            expect(name, closed, back ? 1 : .75f, 0, "a patch whose values change");
            expect(name, neutral, 1, 0, "its neighbour");
            expect(name, styled, .5f, 0, "a DrawStyle beside it");
        }
    }
    static render::Scene part(unsigned patch, bool valued) {
        render::MeshBuilder b;
        (void)b.mesh(b.geometry(render::plane(side, side)),
                     b.material({.name = "White", .base = {albedo, albedo, albedo, 1}, .roughness = 1}),
                     glm::translate(glm::mat4(1), centre(patch)));
        auto out = b.finish();
        if (valued)
            out.baked.assign(out.vertices.size(), value(patch));
        return out;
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
        const gpu::Config small{.width = 64, .height = 64, .shaderDirectory = shaders, .canvas = canvas, .repeatable = true};
        const auto make = [&](gpu::Quality q) { gpu::Pipeline p(scene, small, std::move(q)); };
        const auto with = [&](auto change) {
            auto q = quality(stock);
            change(q);
            return q;
        };
        use(stock);
        pipeline.reset();
        attempt("missing setting", "Quality::bakedLight", [&] { make(with([](auto& q) { q.bakedLight = false; })); });
        attempt("not photometric", "photometric", [&] { make({.bakedLight = true}); });
        attempt("diffuse grid", "diffuseGrid", [&] { make(with([](auto& q) { q.diffuseGrid = true; })); });
        attempt("sky share", "sky must lie in", [&] {
            scene.baked[3].sky = 1.5f;
            make(quality(stock));
        });
        scene.baked = stream;
        attempt("too long", "entries for", [&] {
            scene.baked.resize(scene.vertices.size() + 1);
            make(quality(stock));
        });
        scene.baked = stream;
        attempt("lamp channel", "bakedLamp", [&] {
            gpu::Pipeline p(scene, small, quality(stock));
            render::lights::Light light;
            light.intensity = glm::vec3(1);
            light.bakedLamp = 4;
            p.setLights(std::span(&light, 1));
        });
        refusals = out + "]";
        pipeline.reset();
    }

    bool draw(std::size_t shot) {
        if (waiting && shot != pendingShot)
            throw std::logic_error("Finish the pending baked shot first");
        pendingShot = shot;
        shots.at(shot).draw();
        return !waiting;
    }
    std::string describe() const {
        std::ostringstream out;
        out << std::setprecision(9) << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            out << (i ? "," : "") << '"' << shots[i].name << '"';
        out << R"(],"patches":[)";
        for (unsigned i = 0; i < patchCount; ++i) {
            const auto p = pixel(centre(i), front());
            out << (i ? "," : "") << '[' << p.x << ',' << p.y << ']';
        }
        out << R"(],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            out << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ']';
        out << R"(],"reads":[)";
        for (std::size_t i = 0; i < reads.size(); ++i) {
            const auto& r = reads[i];
            out << (i ? "," : "") << R"({"shot":")" << r.shot << R"(","at":[)" << r.at.x << ',' << r.at.y
                << R"(],"value":)" << r.value << R"(,"tolerance":)" << r.tolerance << R"(,"note":")" << r.note
                << R"(","of":")" << r.of << "\"}";
        }
        const bool any = refusals != "[]" && !states.empty(); // Both are lists.
        out << R"(],"refusals":)" << refusals.substr(0, refusals.size() - 1) << (any ? "," : "") << states << "]}";
        return out.str();
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Indicative GPU cost: kit-check --baked-cost in a build with -DKIT_CHECK_COST=ON. Ten meshes of
// 100,489 vertices, small on screen, show the cost of the vertices. A wall that fills 1920 x 1080
// under 32 lamps that all reach it shows the cost of the pixels, with every share open and closed.
// The last two rows give the open value per draw, without and with the sides it comes from.
inline void cost(const std::filesystem::path& shaders) {
    for (const bool wallCase : {false, true}) {
        render::MeshBuilder b;
        const auto material = b.material({.name = "White", .base = {.5f, .5f, .5f, 1}, .roughness = .8f});
        const auto shape = wallCase ? b.geometry(render::plane(20, 12, 64, 64)) : b.geometry(render::plane(1, 1, 316, 316));
        for (int copy = 0; copy < (wallCase ? 1 : 10); ++copy)
            (void)b.mesh(shape, material, glm::translate(glm::mat4(1), wallCase ? glm::vec3(0) : glm::vec3(float(copy % 5) - 2, float(copy / 5), 0)));
        auto scene = b.finish();
        std::vector<render::lights::Light> lamps;
        for (int i = 0; wallCase && i < 32; ++i) {
            render::lights::Light lamp;
            lamp.position = {float(i % 8) - 3.5f, float(i / 8) - 1.5f, 3};
            lamp.intensity = glm::vec3(1);
            lamp.bakedLamp = i % 4;
            lamps.push_back(lamp);
        }
        const char* names[] = {"stock", "open", "closed", "per draw", "leaning"};
        std::vector<double> times[5];
        for (int round = 0; round < 6; ++round)
            for (int step = 0; step < 5; ++step) {
                const int which = round % 2 ? 4 - step : step;
                scene.baked.clear();
                if (which == 1 || which == 2)
                    scene.baked.assign(scene.vertices.size(), render::bakeLight({.1f, .1f, .1f}, .5f, glm::vec4(which == 1 ? 1.f : 0.f)));
                gpu::Quality quality{.photometric = true, .bakedLight = which != 0};
                quality.benchmark = true;
                gpu::Pipeline pipeline(scene, {.width = 1920, .height = 1080, .shaderDirectory = shaders, .repeatable = true}, quality);
                pipeline.setLights(lamps);
                gpu::Lighting light;
                light.radiance = glm::vec3(0);
                gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = 0, .samples = 1};
                render::ViewInput view{.camera = {{0, 0, wallCase ? 6.f : 30.f}, {0, 0, -1}, .8f, 16.f / 9, .1f, 100},
                                       .width = 1920, .height = 1080, .sampling = render::Sampling::temporal};
                const std::vector<render::BakedLight> styles(scene.draws.size(), render::bakeLight({.1f, .1f, .1f}, .5f, glm::vec4(1)));
                const std::vector<render::BakedLean> leans(scene.draws.size(), {.bounce = {.8f, 0, .8f}, .sky = {0, 1, .5f}});
                Policy policy;
                policy.styles = which > 2 ? &styles : nullptr;
                policy.leans = which > 3 ? &leans : nullptr;
                for (int frame = 0; frame < 120; ++frame) {
                    view.time += 1.f / 60;
                    pipeline.draw(view, light, fx, policy);
                    pipeline.benchmarkWait();
                    if (frame >= 40)
                        times[which].push_back(pipeline.benchmarkSample().sceneMs);
                }
            }
        std::cout << (wallCase ? "32 lamps at 1920 x 1080" : "10 x 100,489 vertices") << ", camera pass, median and range of middle half, ms\n"
                  << std::fixed << std::setprecision(3);
        for (int which = 0; which < 5; ++which) {
            auto& t = times[which];
            std::ranges::sort(t);
            std::cout << "  " << names[which] << "  " << t[t.size() / 2] << "  " << t[t.size() / 4] << " to " << t[t.size() * 3 / 4] << '\n';
        }
    }
}
#endif
} // namespace bakedcheck
