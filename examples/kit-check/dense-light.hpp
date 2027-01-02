// SPDX-License-Identifier: MIT
#pragma once
// Live light among detailed models on both players: kit-check --dense-light (docs/indirect-light.md). Two closed
// rooms of rough slabs, one of them with a glowing ball, and a wide floor seen from high above. The slabs and the
// balls come from cluster-models.mjs. dense-light.mjs compares the light with that of plain boxes in their place.
#include "baked.hpp"

#include <chrono>
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/primitives.hpp>
#include <fstream>
#include <iostream>
#include <numeric>

namespace denselight {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;
using glm::vec3;

// Where a scene keeps the simpler versions of its meshes.
enum class Keep { levels, style, clusters, none, boxes };
enum class Place { rooms, bricks, high };
// What has DrawStyle::bounces off.
enum class Quiet { none, minor, wall, lamp };

struct Scene {
    render::Scene scene;
    std::vector<std::vector<render::MeshLevel>> levels; // Keep::style: of every draw, in Scene::indices.
    std::vector<std::uint8_t> minor;                    // Draws that a game may keep out of live light.
    unsigned wall = UINT32_MAX, lamp = UINT32_MAX;      // Between the rooms, and the ball that glows.
    render::Perspective dark, lit;                      // Two views of it.

    struct Models {
        render::Scene slab, knob;
        explicit Models(const std::filesystem::path& folder)
            : slab(assets::loadScene(folder / "slab.pack")), knob(assets::loadScene(folder / "knob.pack")) {}
    };
    bool mirrored = false; // Every object turned inside out by its transform, with its indices the other way round.
    // One more object. Its own copy of the mesh, unless `shared` names a draw that has the same.
    unsigned add(const render::Scene& model, unsigned material, const glm::mat4& at, Keep keep, unsigned shared = UINT32_MAX) {
        const auto id = unsigned(scene.draws.size());
        const auto& from = model.draws.at(0);
        // Three corners of a triangle, the last two swapped in a mirrored copy.
        const auto corner = [&](unsigned i) { return mirrored && i % 3 ? i - i % 3 + 3 - i % 3 : i; };
        render::Draw draw{unsigned(scene.nodes.size()), material, 0, 0, from.minimum, from.maximum};
        if (shared != UINT32_MAX) {
            draw.firstIndex = scene.draws[shared].firstIndex;
            draw.indexCount = scene.draws[shared].indexCount;
        } else {
            const auto base = unsigned(scene.vertices.size());
            draw.firstIndex = unsigned(scene.indices.size());
            if (keep == Keep::boxes) {
                const auto size = from.maximum - from.minimum, middle = (from.maximum + from.minimum) * .5f;
                auto solid = model.vertices.size() < 9000 && size.z > 1 ? render::sphere(size.x * .5f, 24, 12) : render::box(size.x, size.y, size.z);
                for (auto& v : solid.vertices)
                    v.position += middle, scene.vertices.push_back(v);
                for (const auto i : solid.indices)
                    scene.indices.push_back(base + i);
                draw.indexCount = unsigned(solid.indices.size());
            } else {
                scene.vertices.insert(scene.vertices.end(), model.vertices.begin(), model.vertices.end());
                for (unsigned i = 0; i < from.indexCount; ++i)
                    scene.indices.push_back(base + model.indices[from.firstIndex + corner(i)]);
                draw.indexCount = from.indexCount;
            }
        }
        const auto place = mirrored ? glm::scale(at, vec3(-1, 1, 1)) : at;
        scene.nodes.push_back({.local = place, .world = place});
        scene.draws.push_back(draw);
        levels.emplace_back();
        minor.push_back(0);
        if (keep == Keep::levels || keep == Keep::style) {
            if (shared != UINT32_MAX) {
                levels[id] = levels[shared];
                for (std::size_t i = 0, count = scene.levels.size(); i < count; ++i)
                    if (scene.levels[i].draw == shared) {
                        auto level = scene.levels[i];
                        level.draw = id;
                        scene.levels.push_back(level);
                    }
            } else {
                const auto base = unsigned(scene.vertices.size() - model.vertices.size());
                for (const auto& level : model.levels) {
                    auto& to = keep == Keep::levels ? scene.levelIndices : scene.indices;
                    const auto first = unsigned(to.size());
                    for (unsigned i = 0; i < level.indexCount; ++i)
                        to.push_back(base + model.levelIndices[level.firstIndex + corner(i)]);
                    if (keep == Keep::levels)
                        scene.levels.push_back({id, first, level.indexCount, level.error});
                    else
                        levels[id].push_back({first, level.indexCount, level.error});
                }
            }
        }
        if (keep == Keep::clusters) {
            auto& set = scene.clusters;
            if (shared == UINT32_MAX)
                set.meshes.push_back(model.clusters.meshes.at(model.clusters.draws.at(0)));
            set.draws.push_back(shared == UINT32_MAX ? unsigned(set.meshes.size()) - 1 : set.draws[shared]);
        }
        return id;
    }
    static glm::mat4 at(vec3 p, float turn = 0, vec3 axis = {0, 1, 0}, vec3 size = vec3(1)) {
        return glm::scale(glm::rotate(glm::translate(glm::mat4(1), p), turn, axis), size);
    }
    static render::Perspective look(vec3 eye, vec3 to, float fov = 1.1f) {
        return {eye, glm::normalize(to - eye), fov, float(width) / height, .05f, 200};
    }

    Scene(const Models& models, Place place, Keep keep, bool turned) : mirrored(turned) {
        constexpr float quarter = 1.5707963f;
        const auto material = [&](vec3 base, vec3 glow = vec3(0)) {
            scene.materials.push_back({.name = "Finish " + std::to_string(scene.materials.size()), .base = {base, 1}, .emissive = glow});
            return unsigned(scene.materials.size() - 1);
        };
        const auto white = material(vec3(.7f)), red = material({.7f, .12f, .06f}), glow = material(vec3(0), {40, 32, 20});
        if (place == Place::high) {
            // 48 by 48 m of floor. The camera stands 18 m above it and looks 42 degrees down. Next to it hang
            // 160 small things, all nearer than any of the floor.
            unsigned first = UINT32_MAX, bead = UINT32_MAX;
            for (int i = 0; i < 160; ++i) {
                const float a = 2.39996f * float(i);
                const auto id = add(models.knob, white, at({3.f * std::cos(a), 14.f + .05f * float(i), 4.f + 2 * std::sin(a)}, a, {0, 1, 0}, vec3(.04f)), keep, bead);
                bead = std::min(bead, id);
                minor[id] = 1;
            }
            for (int z = 0; z < 32; ++z)
                for (int x = 0; x < 24; ++x) {
                    const auto id = add(models.slab, white, at({2 * float(x) - 23, -.1f, 7.25f - 1.5f * float(z)}, -quarter, {1, 0, 0}, {.5f, .5f, 1}), keep, first);
                    first = std::min(first, id);
                }
            for (int i = 0; i < 3; ++i)
                (void)add(models.slab, red, at({4 * float(i) - 4, 1.5f, -23}), keep, first);
            (void)add(models.slab, glow, at({0, 4, -20}, -quarter, {1, 0, 0}, {.5f, .5f, 1}), keep, first);
            const vec3 eye(0, 18, 0);
            dark = lit = look(eye, eye + vec3(0, -std::sin(glm::radians(42.f)), -std::cos(glm::radians(42.f))), .9f);
        } else {
            // The objects of the dark room come first, as in a scene that was filled by hand.
            for (int i = 0; i < 6; ++i)
                (void)add(models.knob, white, at({-3.2f + .62f * float(i % 3), .3f, -1.4f + 1.1f * float(i / 3)}, float(i), {0, 1, 0}, vec3(.28f)), keep);
            lamp = add(models.knob, glow, at({1.3f, 1.5f, 0}, 0, {0, 1, 0}, vec3(.35f)), keep);
            for (const float x : {-2.f, 2.f}) {
                for (const float y : {-.1f, 3.1f})
                    (void)add(models.slab, white, at({x, y, 0}, -quarter, {1, 0, 0}, {1, 4.4f / 3, 1}), keep);
                for (const float z : {-2.f, 2.f})
                    (void)add(models.slab, white, at({x, 1.5f, z}), keep);
                (void)add(models.slab, white, at({2 * x, 1.5f, 0}, quarter), keep);
            }
            if (place == Place::rooms) {
                wall = add(models.slab, white, at({0, 1.5f, 0}, quarter), keep);
            } else {
                // The same wall out of 480 bricks, and 200 small things around the camera.
                unsigned bead = UINT32_MAX;
                for (int i = 0; i < 480; ++i)
                    (void)add(models.slab, white, at({0, .05f + .1f * float(i / 16), .25f * float(i % 16) - 1.875f}, quarter, {0, 1, 0}, {.0625f, 1 / 30.f, 1}), Keep::boxes);
                for (int i = 0; i < 200; ++i) {
                    const auto id = add(models.knob, white, at({-3.7f + .12f * float(i % 10), .15f + .28f * float(i / 20), i % 20 < 10 ? 1.5f : 1.75f}, 0, {0, 1, 0}, vec3(.03f)), keep, bead);
                    bead = std::min(bead, id);
                    minor[id] = 1;
                }
                while (scene.clusters.draws.size() && scene.clusters.draws.size() < scene.draws.size())
                    scene.clusters.draws.push_back(render::clusters::NONE);
            }
            dark = look({place == Place::rooms ? -3.5f : -1.6f, 2, 1.4f}, {0, 1, -.6f});
            lit = look({3.5f, 2, 1.4f}, {0, 1, -.6f});
        }
        std::ranges::stable_sort(scene.levels, {}, &render::DrawLevel::draw);
    }
};

struct Policy : render::ScenePolicy {
    const Scene* place = nullptr;
    Quiet quiet = Quiet::none;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.levels = place->levels[id];
        if ((quiet == Quiet::minor && place->minor[id]) || (quiet == Quiet::wall && id == place->wall) || (quiet == Quiet::lamp && id == place->lamp))
            style.bounces = false;
    }
};

struct Check {
    struct Look {
        Place place = Place::rooms;
        Keep keep = Keep::levels;
        unsigned draws = 128; // Quality::diffuseDraws.
        gpu::DiffuseLight light = gpu::DiffuseLight::probes;
        bool mirrored = false;
        Quiet quiet = Quiet::none;
        bool contact = false; // Traced contact shadows.
        bool operator==(const Look&) const = default;
    };
    struct Shot {
        std::string name;
        Look look;
        bool lit = false;    // From the room with the light.
        bool numbers = true; // Effects::measurement in place of a picture.
        int frames = 90;
        bool limited = false;
        bool traced = false; // DXR drew it, for DiffuseLight::enhanced on Windows.
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders;
    Scene::Models models;
    bool debug;
    std::string canvas;
    std::optional<Look> current;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<Scene> place;
    int drawn = 0;

    static gpu::Quality quality(const Look& look) {
        gpu::Quality q{.shadowResolution = 128, .photometric = true};
        q.diffuseGrid = true;
        q.ambientOcclusion = look.contact;
        [&](auto& to) {
            if constexpr (requires { to.diffuseDraws; })
                to.diffuseDraws = look.draws;
        }(q);
        return q;
    }
    void frame(const Shot& shot, const render::Perspective& camera, int i) {
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = vec3(0), .radiance = vec3(0)};
        gpu::Effects e;
        e.extent = 40;
        e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        e.shadows = false;
        e.diffuseLight = shot.look.light;
        e.ambientOcclusion = {.enabled = shot.look.contact, .quality = gpu::OcclusionQuality::traced};
        if (shot.numbers)
            e.measurement = gpu::Measurement::exposed, e.channel = 1;
        const render::ViewInput view{.camera = camera, .width = width, .height = height, .time = float(i) / 60, .jitter = false, .cut = i == 0};
        Policy policy;
        policy.place = place.get();
        policy.quiet = shot.look.quiet;
        pipeline->draw(view, light, e, policy);
    }
    Check(const std::filesystem::path& programs, const std::filesystem::path& folder, bool debugLayer, std::string selector = "#view")
        : shaders(programs), models(folder), debug(debugLayer), canvas(std::move(selector)) {
        const auto both = [&](const std::string& name, Look look) {
            shots.push_back({name + "-dark", look});
            shots.push_back({name + "-dark-picture", look, false, false, 2});
            if (look.place == Place::high)
                return;
            shots.push_back({name + "-lit", look, true, true, 40});
            shots.push_back({name + "-lit-picture", look, true, false, 2});
        };
        for (const auto& [kept, keep] : {std::pair{"boxes", Keep::boxes}, {"levels", Keep::levels}, {"style", Keep::style}, {"clusters", Keep::clusters}, {"full", Keep::none}})
            both(std::string("rooms-") + kept, {.keep = keep});
        both("rooms-mirrored", {.mirrored = true});
        both("rooms-mirrored-clusters", {.keep = Keep::clusters, .mirrored = true});
        for (const auto& [kind, light] : {std::pair{"", gpu::DiffuseLight::probes}, {"shared-", gpu::DiffuseLight::shared}, {"enhanced-", gpu::DiffuseLight::enhanced}}) {
            // DXR takes scenes up to a size.
            const auto keep = light == gpu::DiffuseLight::enhanced ? Keep::boxes : Keep::levels;
            if (light != gpu::DiffuseLight::probes)
                both(std::string("rooms-") + kind + "all", {.keep = keep, .light = light});
            both(std::string("rooms-") + kind + "open", {.keep = keep, .light = light, .quiet = Quiet::wall});
            both(std::string("rooms-") + kind + "out", {.keep = keep, .light = light, .quiet = Quiet::lamp});
        }
        both("rooms-contact-boxes", {.keep = Keep::boxes, .contact = true});
        both("rooms-contact", {.contact = true});
        both("rooms-contact-clusters", {.keep = Keep::clusters, .contact = true});
        both("bricks-512", {.place = Place::bricks, .draws = 512});
        both("bricks-512-quiet", {.place = Place::bricks, .draws = 512, .quiet = Quiet::minor});
        both("bricks-boxes", {.place = Place::bricks, .keep = Keep::boxes, .draws = 1024});
        for (const unsigned draws : {128u, 1024u}) {
            both("bricks-" + std::to_string(draws), {.place = Place::bricks, .draws = draws});
            both("high-" + std::to_string(draws), {.place = Place::high, .draws = draws});
        }
        both("high-boxes", {.place = Place::high, .keep = Keep::boxes, .draws = 1024});
    }
    // One frame. False when the shot is done.
    bool draw(std::size_t index) {
        auto& shot = shots.at(index);
        if (!current || *current != shot.look) {
            pipeline = nullptr;
            place = std::make_unique<Scene>(models, shot.look.place, shot.look.keep, shot.look.mirrored);
            pipeline = std::make_unique<gpu::Pipeline>(
                place->scene, gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, quality(shot.look));
            current = shot.look;
        }
        frame(shot, shot.lit ? place->lit : place->dark, drawn++);
        shot.limited = pipeline->diffuseLimited();
        shot.traced = pipeline->diffuseLight() == gpu::DiffuseTechnique::rayTraced;
        if (drawn < shot.frames)
            return true;
        drawn = 0;
        return false;
    }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"limited":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << (shots[i].limited ? "true" : "false");
        text << R"(},"traced":[)";
        const char* comma = "";
        for (const auto& shot : shots)
            if (shot.traced)
                text << std::exchange(comma, ",") << '"' << shot.name << '"';
        text << "]}";
        return text.str();
    }
};
} // namespace denselight
