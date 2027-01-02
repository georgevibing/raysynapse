// SPDX-License-Identifier: MIT
// GPU check for screen-space reflections (docs/reflections.md). Draws fixed shots and writes the
// references beside them. check.mjs --reflections compares the two. Every limit below was fixed
// before the first run, and every check has a control shot or reference that must fail it.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/materials/probes.hpp>
#include <raysynapse/render/emitter.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <functional>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

namespace reflectcheck {
using namespace raysynapse;
constexpr unsigned width = 960, height = 540;
constexpr unsigned settle = 60;
constexpr float pi = std::numbers::pi_v<float>;

inline glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
// Looking slightly down at the post across the floor.
inline render::Perspective view() {
    const glm::vec3 eye{0, 1.2f, 6};
    return {eye, glm::normalize(glm::vec3(0, .5f, 0) - eye), pi / 3, float(width) / height, .1f, 100};
}
// A parallel view of the post and its reflection: 5 m of height across the image. Frozen with the
// first run (5c31ddd). Its lower rows start below the floor plane (see docs/reflections.md).
inline render::Perspective parallel() {
    render::Perspective c{{0, .6f, 10}, glm::normalize(glm::vec3(0, -.06f, -1)), pi / 3, float(width) / height, .1f,
                          100};
    c.orthoHeight = 5;
    return c;
}
// Added after the first run: a steeper parallel view whose every row above the reflection's tip
// starts above the floor.
inline render::Perspective parallelSteep() {
    render::Perspective c{{0, 3.5f, 10}, glm::normalize(glm::vec3(0, -.3f, -1)), pi / 3, float(width) / height, .1f,
                          100};
    c.orthoHeight = 5;
    return c;
}
// The frozen parallel camera as a perspective view, grazing the floor.
inline render::Perspective grazing() {
    return {{0, .6f, 10}, glm::normalize(glm::vec3(0, -.06f, -1)), pi / 3, float(width) / height, .1f, 100};
}
// Low over the floor toward a tall wall whose top leaves the image.
inline render::Perspective low() {
    const glm::vec3 eye{0, .6f, 6};
    return {eye, glm::normalize(glm::vec3(0, .45f, 0) - eye), pi / 3, float(width) / height, .1f, 100};
}
// Added after the first run: low over the floor, 12 degrees down, so that the rays of the lower
// floor rows leave through the top of the image.
inline render::Perspective lowDown() {
    const glm::vec3 eye{0, .6f, 6};
    return {eye, glm::normalize(glm::vec3(0, .6f - 6 * std::tan(12 * pi / 180), 0) - eye), pi / 3,
            float(width) / height, .1f, 100};
}
// The cut's other view: the same floor and post, turned 90 degrees.
inline render::Perspective aside() {
    const glm::vec3 eye{6, 1.2f, 0};
    return {eye, glm::normalize(glm::vec3(0, .5f, -6) - eye), pi / 3, float(width) / height, .1f, 100};
}

constexpr glm::vec3 postColour{.9f, .6f, .3f}; // Unlit radiance of the post.
constexpr float postHeight = 1.6f, postHalf = .2f;
constexpr glm::vec3 floorBase{.95f};           // Metal: F0.
constexpr float ballRadius = .3f, ballStep = .04f; // Metres per frame: 2.4 m/s at 60 frames a second.
constexpr unsigned ballFrames = 40;

struct Check {
    enum Config { plain, env, msaa, fogged, off, room, lamp, cutout, integrated, motion, compact, hard, refine, plane, plane4, planePages, planeEnv, planeSide, partial, clipped, forced, through, configs };
    struct Shot {
        std::string name;
        Config config;
        std::function<void(Check&)> draw;
    };
    render::Scene scene;
    unsigned mirror = 0, rough = 0, post = 0, mirrored = 0, shifted = 0, wall = 0, wallMirrored = 0, thin = 0,
             thinMirrored = 0, ball = 0, ballMirrored = 0, side = 0, sideWall = 0, sideWallMirrored = 0, block = 0,
             blockMirrored = 0, panel = 0, panelMirrored = 0, twin = 0, interior = 0, mapped = 0, pane = 0, haze = 0, soot = 0;
    std::filesystem::path shaders;
    bool debug = false;
    std::string canvas;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Config current = configs;
    std::vector<Shot> shots;
    std::ostringstream checks;
    std::vector<std::string> refusals;
    materials::Environment sky, indoor, baked, distantSky;
    materials::Probes roomLight, lampLight;
    std::string crossing;
    static constexpr glm::vec3 lampEnd{0, 3.25f, ballRadius};
    static constexpr glm::vec3 wallColour{.0005f};
    static constexpr glm::vec3 lampColour{.2f, 1, .3f};

    // The existing rolling ball rises out of sight. A separate static bake puts it at its final stop.
    static render::Perspective tilted(float degrees) {
        auto camera = view();
        const float angle = degrees * pi / 180;
        camera.forward = {0, -std::sin(angle), -std::cos(angle)};
        return camera;
    }
    void bake(bool withBall) {
        const materials::ProbeVolume box{.lower = {-7, 0, 0}, .upper = {7, 4, 9}, .center = {0, 1.5f, 4.5f}};
        const auto arriving = [=](glm::vec3 eye, glm::vec3 d) {
            const auto v = lampEnd - eye;
            const float t = glm::dot(v, d);
            if (withBall && t > 0 && glm::dot(v, v) - t * t <= ballRadius * ballRadius)
                return lampColour;
            if (d.z < 0) {
                const auto p = eye - eye.z / d.z * d;
                if (std::abs(p.x) < 7 && p.y >= 0 && p.y < 4)
                    return wallColour;
            }
            return glm::vec3(.3f);
        };
        (withBall ? baked : indoor) = materials::captureEnvironment(box.center, arriving, 256, 128, 64, 64);
        (withBall ? lampLight : roomLight) = materials::bakeProbes(box, arriving);
    }

    Check(std::filesystem::path shaderDirectory, bool debugLayer, std::string canvasId = {})
        : shaders(std::move(shaderDirectory)), debug(debugLayer), canvas(std::move(canvasId)) {
        render::MeshBuilder b;
        const auto unlit = [&](const char* name, glm::vec3 emissive) {
            render::Material m{.name = name, .base = {0, 0, 0, 1}, .emissive = emissive};
            m.unlit = true;
            m.doubleSided = true;
            return b.material(m);
        };
        const auto glow = unlit("Post", postColour);
        const auto blue = unlit("Wall", {.15f, .25f, .6f});
        const auto red = unlit("Thin", {1, .1f, .05f});
        const auto green = unlit("Ball", {.2f, 1, .3f});
        const auto metal = [&](const char* name, float roughness) {
            return b.material({.name = name, .base = glm::vec4(floorBase, 1), .roughness = roughness, .metallic = 1});
        };
        const auto flat = glm::rotate(at({0, 0, -5}), -pi / 2, {1, 0, 0});
        mirror = unsigned(b.mesh(b.geometry(render::plane(40, 40)), metal("Mirror", .05f), flat).index());
        rough = unsigned(b.mesh(b.geometry(render::plane(40, 40)), metal("Rough", .4f), flat).index());
        const auto postShape = b.geometry(render::box(2 * postHalf, postHeight, 2 * postHalf));
        post = unsigned(b.mesh(postShape, glow, at({0, postHeight / 2, 0})).index());
        // The analytic mirror image: the post reflected in y = 0, seen with the floor hidden.
        mirrored = unsigned(b.mesh(postShape, glow, at({0, -postHeight / 2, 0})).index());
        // Control reference: the same image moved 2 pixels to the right.
        shifted = unsigned(b.mesh(postShape, glow, at({.03f, -postHeight / 2, 0})).index());
        const auto wallShape = b.geometry(render::plane(40, 40));
        wall = unsigned(b.mesh(wallShape, blue, at({0, 20, -4})).index());
        wallMirrored = unsigned(b.mesh(wallShape, blue, at({0, -20, -4})).index());
        // A thin post in front of the wall: 8 cm wide, 1.2 m tall.
        const auto thinShape = b.geometry(render::box(.08f, 1.2f, .08f));
        thin = unsigned(b.mesh(thinShape, red, at({.6f, .6f, -1})).index());
        thinMirrored = unsigned(b.mesh(thinShape, red, at({.6f, -.6f, -1})).index());
        // A mirror wall on the left at x = -1.5 facing +x, and a blue wall on the right at x = 3.
        const auto turn = [](glm::vec3 p, float angle) { return glm::rotate(at(p), angle, {0, 1, 0}); };
        side = unsigned(b.mesh(b.geometry(render::plane(30, 6)), metal("Side", .05f), turn({-1.5f, 3, -5}, pi / 2))
                            .index());
        const auto sideShape = b.geometry(render::plane(30, 6));
        sideWall = unsigned(b.mesh(sideShape, blue, turn({3, 3, -5}, -pi / 2)).index());
        sideWallMirrored = unsigned(b.mesh(sideShape, blue, turn({-6, 3, -5}, pi / 2)).index());
        // A block 1 m deep, 0.4 m wide and 1.2 m tall beside the mirror wall, and its
        // mirror image; and a second post for the single-maximum control.
        const auto blockShape = b.geometry(render::box(.4f, 1.2f, 1));
        block = unsigned(b.mesh(blockShape, red, at({-.6f, .6f, -3})).index());
        blockMirrored = unsigned(b.mesh(blockShape, red, at({-2.4f, .6f, -3})).index());
        // A panel 0.9 m wide and 8 cm deep at the place of the block, and its mirror image.
        const auto panelShape = b.geometry(render::box(.9f, 1.2f, .08f));
        panel = unsigned(b.mesh(panelShape, red, at({-.6f, .6f, -3})).index());
        panelMirrored = unsigned(b.mesh(panelShape, red, at({-2.4f, .6f, -3})).index());
        twin = unsigned(b.mesh(postShape, glow, at({.7f, postHeight / 2, 0})).index());
        const auto ballShape = b.geometry(render::sphere(ballRadius));
        ball = unsigned(b.mesh(ballShape, green, at({0, ballRadius, 1})).index());
        ballMirrored = unsigned(b.mesh(ballShape, green, at({0, -ballRadius, 1})).index());
        interior = unsigned(b.mesh(b.geometry(render::plane(14, 4)), unlit("Interior", wallColour),
                                   at({0, 2, 0})).index());
        render::Material clear{.name = "Window", .roughness = .05f};
        clear.lobes.transmission = 1;
        clear.lobes.ior = 1;
        clear.lobes.specular = 0;
        pane = unsigned(b.mesh(b.geometry(render::plane(3, 3)), b.material(clear), at({0, 1, 4})).index());
        // A flat tangent-space map selects the mapped integral, even though
        // its analytic reflected colour is the same as the plain mirror.
        const auto normal = b.texture({"Flat normal", 1, 1, 1, render::Format::rgba8, {128, 128, 255, 255}});
        const auto material = b.material({.name = "Mapped", .base = glm::vec4(floorBase, 1),
                                          .roughness = .05f, .metallic = 1, .normalScale = .01f},
                                         {.normal = normal});
        mapped = unsigned(b.mesh(b.geometry(render::plane(40, 40)), material, flat).index());
        // Rough black sheets that blend: smoke before the floor, then between the floor and the post.
        for (float opacity : {.3f, .7f}) {
            render::Material smoke{.name = opacity < .5f ? "Smoke" : "Soot", .base = {0, 0, 0, opacity}, .roughness = .9f};
            smoke.blend = smoke.doubleSided = true;
            (opacity < .5f ? haze : soot) =
                unsigned(b.mesh(b.geometry(render::plane(3, 3)), b.material(smoke), at({0, 1, 4})).index());
        }
        scene = b.finish();
        // A uniform sky for the fallback: 0.3 in every direction.
        std::vector<glm::vec3> texels(64 * 32, glm::vec3(.3f));
        sky = materials::bakeEnvironment(64, 32, texels, 32, 64);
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
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.screenReflections = config != off;
        if (config == env)
            q.environment = &sky;
        if (config == room || config == lamp) {
            auto& atlas = config == lamp ? baked : indoor;
            if (atlas.rgba16f.empty())
                bake(config == lamp);
            if (distantSky.rgba16f.empty())
                distantSky = materials::bakeEnvironment(1, 1, std::array{glm::vec3(.3f)}, 64, 64);
            q.environment = &distantSky;
            q.probeEnvironment = &atlas;
        }
        if (config == msaa || config == cutout)
            q.sceneSamples = 4;
        if (config == compact || config == hard || config == refine || config == planePages)
            q.shadowPages = 4;
        q.pageFilter = config == compact ? gpu::PageFilter::compact :
                       config == hard ? gpu::PageFilter::hard : gpu::PageFilter::soft;
        q.directionalRefinement = config == refine;
        q.sampleCutouts = config == cutout;
        q.jointFiltering = config == integrated;
        q.differentialMotion = config == motion;
        if (config == fogged)
            q.fogTile = 8;
        gpu::ReflectionPlane surface{.center = {0, 0, -5}, .halfExtent = {20, 20}, .maxRoughness = .5f};
        q.lobes = config == through;
        if (config == planeSide)
            surface = {.center = {-1.5f, 3, -5}, .normal = {1, 0, 0}, .tangent = {0, 0, 1},
                       .halfExtent = {15, 3}};
        if (config == partial) {
            surface.center.x = -10;
            surface.halfExtent.x = 10;
        }
        if (config == clipped)
            surface.center = {0, 0, 100};
        if (config == plane4)
            q.sceneSamples = 4;
        if (config == planeEnv)
            q.environment = &sky;
        if (config == forced)
            q.reflectionTechnique = gpu::ReflectionTechnique::screen;
        if (config >= plane)
            q.reflectionPlanes = {&surface, 1};
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
#ifndef __EMSCRIPTEN__
        std::cout << "reflection adapter " << pipeline->adapter() << std::endl;
#endif
        current = config;
    }
    void show(std::initializer_list<unsigned> draws) {
        for (auto& node : scene.nodes)
            node.visible = false;
        for (auto id : draws)
            scene.nodes[scene.draws[id].node].visible = true;
    }
    void place(unsigned draw, glm::vec3 p) {
        scene.nodes[scene.draws[draw].node].local = at(p);
        scene.updateWorld();
    }

    static gpu::Lighting dark() {
        gpu::Lighting l;
        l.clear = {0, 0, 0, 1};
        l.ambient = glm::vec3(0);
        l.radiance = glm::vec3(0);
        l.exposure = 1;
        return l;
    }
    static gpu::Effects effects(bool measured = false) {
        gpu::Effects e{.indirect = 0, .reflections = 1, .shadows = false, .samples = 1};
        if (measured) {
            e.measurement = gpu::Measurement::exposed;
            e.channel = 1;
        }
        return e;
    }
    // Measured shots: Effects::measurement needs single-sample frames.
    static render::ViewInput single(const render::Perspective& camera) {
        return {.camera = camera, .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput temporal(const render::Perspective& camera) {
        return {.camera = camera, .width = width, .height = height, .sampling = render::Sampling::temporal, .jitter = true};
    }
    // Draw `frames` frames of one still view, the first a cut.
    void settleView(render::ViewInput v, const gpu::Effects& fx, unsigned frames = settle,
                    const gpu::Lighting& light = dark()) {
        for (unsigned i = 0; i < frames; ++i) {
            v.cut = i == 0;
            pipeline->draw(v, light, fx);
        }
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
    static const char* flag(bool control) { return control ? "true" : "false"; }

    void makeShots();
    void draw(size_t i) {
        use(shots.at(i).config);
        shots[i].draw(*this);
        if (shots[i].config >= plane && shots[i].config != configs) {
            const auto state = pipeline->reflectionState();
            const auto& name = shots[i].name;
            const bool fallback = current == clipped || current == forced ||
                                  name == "plane-low" || name == "plane-matte";
            if (state.technique != (fallback ? gpu::ReflectionTechnique::screen : gpu::ReflectionTechnique::planar) ||
                state.plane != (fallback ? UINT32_MAX : 0u))
                throw std::runtime_error(name + ": wrong plane or technique");
            if ((name == "plane-ball" && !state.movingMirror) ||
                ((fallback || name == "plane-mirror" || name == "plane-mirror-4x") && state.movingMirror))
                throw std::runtime_error(name + ": wrong moving reflection route");
            if (name == "plane-mirror") {
                auto invalid = effects(true);
                invalid.screenReflections.maxDistance = 0;
                try {
                    pipeline->draw(single(view()), dark(), invalid);
                    throw std::runtime_error("Accepted invalid reflection distance");
                } catch (const std::invalid_argument&) {
                    const auto kept = pipeline->reflectionState();
                    if (kept.technique != state.technique || kept.plane != state.plane ||
                        kept.target != state.target || kept.probe != state.probe || kept.movingMirror != state.movingMirror)
                        throw std::runtime_error("Rejected draw changed the last reflection state");
                }
            }
        }
    }
    std::string describe() const {
        std::string s = R"({"width":)" + std::to_string(width) + R"(,"height":)" + std::to_string(height) +
                        R"(,"shots":[)";
        for (size_t i = 0; i < shots.size(); ++i)
            s += (i ? ",\"" : "\"") + shots[i].name + "\"";
        s += R"(],"refusals":[)";
        for (size_t i = 0; i < refusals.size(); ++i) {
            std::string text;
            for (char c : refusals[i])
                text += c == '"' ? std::string("\\\"") : std::string(1, c);
            s += (i ? ",\"" : "\"") + text + "\"";
        }
        std::string list, line;
        std::istringstream in(checks.str());
        for (bool first = true; std::getline(in, line); first = false)
            list += (first ? "" : ",") + line;
        return s + R"(],"roomPx":)" + px(pixel(tilted(48), {0, -2.4f, 0})) + R"(,"crossing":[)" +
               crossing + R"(],"checks":[)" + list + "]}";
    }
};

inline void Check::makeShots() {
    const auto add = [&](std::string name, Config config, std::function<void(Check&)> f) {
        shots.push_back({std::move(name), config, std::move(f)});
    };
    // The floor pixels that reflect post heights 25, 50 and 75%: where the eye's ray to the mirrored
    // point crosses y = 0. Fresnel there from the view's cosine.
    const auto floorPoint = [](const render::Perspective& camera, float y) {
        const glm::vec3 image{0, -y, postHalf};
        if (camera.orthographic()) // Along the parallel ray through the image.
            return image + camera.forward * (-image.y / camera.forward.y);
        const auto d = image - camera.eye;
        const float t = camera.eye.y / (camera.eye.y - image.y);
        return camera.eye + d * t;
    };
    const auto cosine = [](const render::Perspective& camera, glm::vec3 p) {
        return camera.orthographic() ? -camera.forward.y : glm::normalize(camera.eye - p).y;
    };
    const auto mirrorShots = [&](const std::string& suffix, Config config, const render::Perspective& camera,
                                 bool hasEnv) {
        const auto measuredMirror = [=](float strength) {
            return [=](Check& c) {
                c.show({c.mirror, c.post});
                auto fx = effects(true);
                fx.reflections = strength;
                c.settleView(single(camera), fx);
            };
        };
        add("mirror" + suffix, config, measuredMirror(1));
        add("mirror-half" + suffix, config, measuredMirror(.5f)); // Control: half strength.
        // The analytic image: the post reflected in the floor plane, floor hidden.
        add("mirror-reference" + suffix, config, [=](Check& c) {
            c.show({c.post, c.mirrored});
            c.settleView(single(camera), effects(true));
        });
        add("mirror-shifted" + suffix, config, [=](Check& c) { // Control: 2 pixels to the side.
            c.show({c.post, c.shifted});
            c.settleView(single(camera), effects(true));
        });
        // Edges of the reflection, row by row from contact to tip, against the analytic image.
        const auto contact = pixel(camera, {0, 0, postHalf}).y, tip = pixel(camera, {0, -postHeight, postHalf}).y;
        for (const auto* other : {"mirror-reference", "mirror-shifted"})
            record(R"({"kind":"edges","check":"mirror-edges)" + suffix + R"(","shot":"mirror)" + suffix +
                   R"(","other":")" + other + suffix + R"(","rows":[)" + num(contact + 2) + "," + num(tip - 2) +
                   R"(],"maximum":1,"control":)" + flag(std::string(other) == "mirror-shifted") + "}");
        // Colour: post radiance times the split-sum Fresnel weight, within 3%. Energy: never
        // above post times Schlick's Fresnel. Controls: half strength, and 0.9 of Schlick.
        for (const float share : {.25f, .5f, .75f}) {
            const auto p = floorPoint(camera, share * postHeight);
            const float nv = cosine(camera, p);
            const double weight = hasEnv ? -1 : gpu::detail::reflectionWeight(floorBase, .072f, nv).y;
            const double schlick = floorBase.y + (1 - floorBase.y) * std::pow(1 - nv, 5);
            const auto name = "mirror-colour" + suffix + "-" + std::to_string(int(share * 100));
            const auto q = pixel(camera, p);
            for (const auto* shot : {"mirror", "mirror-half"}) {
                const bool control = std::string(shot) == "mirror-half";
                if (weight > 0)
                    record(R"({"kind":"value","check":")" + name + R"(","shot":")" + shot + suffix + R"(","px":)" +
                           px(q) + R"(,"expected":)" + num(postColour.y * weight) +
                           R"(,"tolerance":0.03,"control":)" + flag(control) + "}");
            }
            for (const double bound : {1., .9}) {
                record(R"({"kind":"most","check":"mirror-energy)" + suffix + "-" + std::to_string(int(share * 100)) +
                       R"(","shot":"mirror)" + suffix + R"(","px":)" + px(q) + R"(,"maximum":)" +
                       num(bound * postColour.y * schlick) + R"(,"control":)" + flag(bound < 1) + "}");
            }
        }
    };
    mirrorShots("", plain, view(), false);
    mirrorShots("-4x", msaa, view(), false);
    mirrorShots("-ortho", plain, parallel(), false);
    mirrorShots("-env", env, view(), true);
    mirrorShots("-ortho-steep", plain, parallelSteep(), false); // Added after the first run.
    // The frozen parallel view's rows from contact to where its eye plane meets the
    // floor (y = 0). Below that row the parallel rays meet the floor behind the camera, so no floor
    // is drawn there and the frozen check above measures a reflection where there is no mirror.
    {
        const auto camera = parallel();
        const auto contact = pixel(camera, {0, 0, postHalf}).y;
        const glm::vec3 up = glm::vec3(0, 1, 0) - camera.forward * camera.forward.y; // In the eye plane.
        const auto under = pixel(camera, camera.eye - up * (camera.eye.y / up.y)).y;
        record(R"({"kind":"edges","check":"mirror-edges-ortho-floor","shot":"mirror-ortho","other":"mirror-reference-ortho","rows":[)" +
               num(contact + 2) + "," + num(under - 2) + R"(],"maximum":1,"control":false})");
        record(R"({"kind":"edges","check":"mirror-edges-ortho-floor","shot":"mirror-ortho","other":"mirror-shifted-ortho","rows":[)" +
               num(contact + 2) + "," + num(under - 2) + R"(],"maximum":1,"control":true})");
    }
    mirrorShots("-grazing", plain, grazing(), false);

    // On the rough floor after 60 temporal frames the post's reflection has one
    // maximum across its width. Profile: the red code averaged over 5 rows at 25, 50 and 75% of
    // the way from contact to tip, 90 px each side of the centre; walking out from the peak no
    // rise above the lowest value so far of more than 10% of the peak. Control: two posts
    // 0.7 m apart.
    const auto roughSettled = [](bool two) {
        return [=](Check& c) {
            if (two)
                c.show({c.rough, c.post, c.twin});
            else
                c.show({c.rough, c.post});
            c.settleView(temporal(view()), effects());
        };
    };
    add("rough-settled", plain, roughSettled(false));
    add("rough-two", plain, roughSettled(true));
    {
        const auto contact = pixel(view(), {0, 0, postHalf}).y, tip = pixel(view(), {0, -postHeight, postHalf}).y;
        const auto centre = pixel(view(), {0, 0, postHalf}).x;
        for (const auto* shot : {"rough-settled", "rough-two"})
            record(R"({"kind":"single","check":"rough-one-maximum","shot":")" + std::string(shot) + R"(","rows":[)" +
                   num(contact + .25 * (tip - contact)) + "," + num(contact + .5 * (tip - contact)) + "," +
                   num(contact + .75 * (tip - contact)) + R"(],"centre":)" + num(centre) +
                   R"(,"reach":90,"maximum":0.1,"control":)" + flag(std::string(shot) == "rough-two") + "}");
    }

    // Rough floor: the reflection widens further from contact. 10-90% edge widths at rows 15% and
    // 85% of the way from contact to tip. Far at least 1.5 times near. Control: the mirror floor.
    add("rough", plain, [](Check& c) {
        c.show({c.rough, c.post});
        c.settleView(single(view()), effects(true));
    });
    {
        const auto contact = pixel(view(), {0, 0, postHalf}).y, tip = pixel(view(), {0, -postHeight, postHalf}).y;
        const auto centre = pixel(view(), {0, 0, postHalf}).x;
        for (const auto* shot : {"rough", "mirror"})
            record(R"({"kind":"widen","check":"rough-widens","shot":")" + std::string(shot) + R"(","near":)" +
                   num(contact + .15 * (tip - contact)) + R"(,"far":)" + num(contact + .85 * (tip - contact)) +
                   R"(,"centre":)" + num(centre) + R"(,"factor":1.5,"control":)" +
                   flag(std::string(shot) == "mirror") + "}");
    }
    // Noise on the rough floor: 30 frames after settling, the 99th percentile of per-pixel
    // standard deviation at most 1.5 SDR codes where the same frames without reflections are still.
    // Control: every frame a cut. A strength change would not do, because it keeps the history.
    const auto series = [=](const std::string& name, bool reflect, bool flicker) {
        for (unsigned f = 0; f < 30; ++f)
            add(name + "-" + std::to_string(f), env, [=](Check& c) {
                c.show({c.rough, c.post});
                auto fx = effects();
                fx.reflections = reflect ? 1.f : 0.f;
                auto v = temporal(view());
                v.cut = flicker;
                if (f == 0)
                    c.settleView(v, fx);
                else
                    c.pipeline->draw(v, dark(), fx);
            });
    };
    series("noise", true, false);
    series("noise-off", false, false);
    series("noise-flicker", true, true);
    {
        const auto names = [](const std::string& base) {
            std::string s = "[";
            for (unsigned f = 0; f < 30; ++f)
                s += (f ? ",\"" : "\"") + base + "-" + std::to_string(f) + "\"";
            return s + "]";
        };
        const auto box = R"("columns":[200,760],"rows":[)" + num(pixel(view(), {0, 0, 2}).y) + ",500]";
        record(R"({"kind":"stable","check":"rough-noise","series":)" + names("noise") + R"(,"mask":)" +
               names("noise-off") + "," + box + R"(,"maximum":1.5,"control":false})");
        record(R"({"kind":"stable","check":"rough-noise","series":)" + names("noise-flicker") + R"(,"mask":)" +
               names("noise-off") + "," + box + R"(,"maximum":1.5,"control":true})");
    }

    // A ray leaving the image: the wall's reflection fades to the sky over the band without a
    // step above 2 codes between neighbouring rows. Control: the narrowest band, 0.01.
    const auto fade = [](float band, bool down) {
        return [=](Check& c) {
            c.show({c.mirror, c.wall});
            auto fx = effects();
            fx.screenReflections.edgeFade = band;
            c.settleView(temporal(down ? lowDown() : low()), fx);
        };
    };
    add("fade", env, fade(.1f, false));
    add("fade-sharp", env, fade(.01f, false));
    add("fade-top", env, fade(.1f, true));
    add("fade-top-sharp", env, fade(.01f, true));
    // The rays leave the image at its sides: steps between neighbouring columns of 8-row means
    // (changed after the first run from rows, whose control did not fail).
    for (const auto* shot : {"fade", "fade-sharp"})
        record(R"({"kind":"steps","check":"edge-fade","shot":")" + std::string(shot) +
               R"(","bands":[[340,348],[420,428],[480,488]],"columns":[0,960],"maximum":2,"control":)" +
               flag(std::string(shot) == "fade-sharp") + "}");
    // Rays leaving through the top of the image. Steps between neighbouring rows of
    // 8-column means. Same limit and control. First frozen on the fade shot's rows 480 to 540, whose
    // rays all stay in the image (its control passed); moved after that run to a view 12 degrees
    // down whose rows 300 to 440 hold the top band.
    for (const auto* shot : {"fade-top", "fade-top-sharp"})
        record(R"({"kind":"vsteps","check":"edge-fade-top","shot":")" + std::string(shot) +
               R"(","bands":[[300,308],[476,484],[652,660]],"rows":[300,440],"maximum":2,"control":)" +
               flag(std::string(shot) == "fade-top-sharp") + "}");

    // A flat mirror with nothing above reflects only the sky: within 1 code of no reflections.
    // Control: the post above it.
    add("empty", env, [](Check& c) {
        c.show({c.mirror});
        c.settleView(temporal(view()), effects());
    });
    add("empty-off", env, [](Check& c) {
        c.show({c.mirror});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx);
    });
    add("empty-post", env, [](Check& c) {
        c.show({c.mirror, c.post});
        c.settleView(temporal(view()), effects());
    });
    record(R"({"kind":"pixels","check":"no-self-hits","shot":"empty","other":"empty-off","rows":[280,540],"maximum":1,"control":false})");
    record(R"({"kind":"pixels","check":"no-self-hits","shot":"empty-post","other":"empty-off","rows":[280,540],"maximum":1,"control":true})");

    // A thin post between a mirror wall and a far wall does not smear red along the mirror where
    // rays pass behind it: red pixels outside the analytic reflection, widened by 3 pixels, at
    // most 0.5% of that reflection's area. (A horizontal mirror cannot show this: its rays stay in
    // their own image column, away from anything in front.)
    add("thin", plain, [](Check& c) {
        c.show({c.side, c.sideWall, c.thin});
        c.place(c.thin, {-.6f, .6f, -3});
        c.settleView(temporal(view()), effects());
        c.place(c.thin, {.6f, .6f, -1});
    });
    add("thin-reference", plain, [](Check& c) {
        c.show({c.sideWall, c.sideWallMirrored, c.thin, c.thinMirrored});
        c.place(c.thin, {-.6f, .6f, -3});
        c.place(c.thinMirrored, {-2.4f, .6f, -3});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx);
        c.place(c.thin, {.6f, .6f, -1});
        c.place(c.thinMirrored, {.6f, -.6f, -1});
    });
    record(R"({"kind":"smear","check":"thin-post","shot":"thin","other":"thin-reference","rows":[0,540],"grow":3,"maximum":0.005,"control":false})");

    // The image shows how wide a panel is and not that it is thin. The thickness says so, and nothing
    // smears. Control: the default, which takes the panel for the front of something deep.
    const auto panelShot = [](float thickness) {
        return [=](Check& c) {
            c.show({c.side, c.sideWall, c.panel});
            auto fx = effects();
            fx.screenReflections.maxThickness = thickness;
            c.settleView(temporal(view()), fx);
        };
    };
    add("panel", plain, panelShot(.1f));
    add("panel-deep", plain, panelShot(gpu::ScreenReflections{}.maxThickness));
    add("panel-reference", plain, [](Check& c) {
        c.show({c.sideWall, c.sideWallMirrored, c.panel, c.panelMirrored});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx);
    });
    for (const auto* shot : {"panel", "panel-deep"})
        record(R"({"kind":"smear","check":"wide-panel","shot":")" + std::string(shot) +
               R"(","other":"panel-reference","rows":[0,540],"grow":3,"maximum":0.005,"control":)" +
               flag(std::string(shot) == "panel-deep") + "}");

    // A block 1 m deep still stops the rays that pass through it, at the default
    // thickness: inside the block's analytic reflection at most 5% of the pixels show the blue
    // wall behind it. Control: a thickness of 0.05 m.
    const auto blockShot = [](float thickness) {
        return [=](Check& c) {
            c.show({c.side, c.sideWall, c.block});
            auto fx = effects();
            fx.screenReflections.maxThickness = thickness;
            c.settleView(temporal(view()), fx);
        };
    };
    add("block", plain, blockShot(gpu::ScreenReflections{}.maxThickness));
    add("block-thin", plain, blockShot(.05f));
    add("block-reference", plain, [](Check& c) {
        c.show({c.sideWall, c.sideWallMirrored, c.block, c.blockMirrored});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx);
    });
    {
        // Left of the mirror wall's line at the block's height: only the reflection.
        const auto right = pixel(view(), {-1.5f, .6f, -3.5f}).x;
        for (const auto* shot : {"block", "block-thin"})
            record(R"({"kind":"leak","check":"thick-block","shot":")" + std::string(shot) +
                   R"(","other":"block-reference","columns":[0,)" + num(right) +
                   R"(],"shrink":2,"maximum":0.05,"control":)" + flag(std::string(shot) == "block-thin") + "}");
    }

    // The same without temporal history, where a mirror takes the hierarchical march, and with a thin post that every ray to
    // the block passes behind first. Each object has a thickness of its own, so the post does not open the block. The post
    // covers neither the block nor its reflection. Control: a thickness of 0.05 m.
    const auto behindPost = [](float thickness, bool reference) {
        return [=](Check& c) {
            if (reference)
                c.show({c.sideWall, c.sideWallMirrored, c.block, c.blockMirrored, c.thin, c.thinMirrored});
            else
                c.show({c.side, c.sideWall, c.block, c.thin});
            c.place(c.thin, {-1.1f, .7f, .5f});
            c.place(c.thinMirrored, {-1.9f, .7f, .5f});
            auto fx = effects();
            fx.screenReflections.maxThickness = thickness;
            if (reference)
                fx.reflections = 0;
            c.settleView(single(view()), fx);
            c.place(c.thin, {.6f, .6f, -1});
            c.place(c.thinMirrored, {.6f, -.6f, -1});
        };
    };
    add("post-block", plain, behindPost(gpu::ScreenReflections{}.maxThickness, false));
    add("post-block-thin", plain, behindPost(.05f, false));
    add("post-block-reference", plain, behindPost(gpu::ScreenReflections{}.maxThickness, true));
    {
        const auto right = pixel(view(), {-1.5f, .6f, -3.5f}).x;
        for (const auto* shot : {"post-block", "post-block-thin"})
            record(R"({"kind":"leak","check":"block-behind-post","shot":")" + std::string(shot) +
                   R"(","other":"post-block-reference","columns":[0,)" + num(right) +
                   R"(],"shrink":2,"maximum":0.05,"control":)" + flag(std::string(shot) == "post-block-thin") + "}");
    }

    // After a cut no reflection of the previous view remains two frames later: within 2 codes
    // (8x8 means) of a new pipeline's second frame of the new view. Control: the same switch
    // without the cut.
    const auto cutShot = [](bool cut) {
        return [=](Check& c) {
            c.show({c.mirror, c.post});
            c.settleView(temporal(view()), effects());
            c.show({c.mirror, c.ball});
            c.place(c.ball, {0, ballRadius, -4});
            auto next = temporal(aside());
            for (unsigned i = 0; i < 2; ++i) {
                next.cut = cut && i == 0;
                c.pipeline->draw(next, dark(), effects());
            }
            c.place(c.ball, {0, ballRadius, 1});
        };
    };
    add("cut", env, cutShot(true));
    add("cut-uncut", env, cutShot(false));
    add("cut-fresh", env, [](Check& c) {
        c.pipeline.reset();
        c.current = configs;
        c.use(env);
        c.show({c.mirror, c.ball});
        c.place(c.ball, {0, ballRadius, -4});
        c.settleView(temporal(aside()), effects(), 2);
        c.place(c.ball, {0, ballRadius, 1});
    });
    record(R"({"kind":"blocks","check":"cut","shot":"cut","other":"cut-fresh","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"cut","shot":"cut-uncut","other":"cut-fresh","rows":[0,540],"maximum":2,"control":true})");

    // A ball rolling over the mirror at 2.4 m/s: its reflection is one frame late. The lag of
    // the reflection's centre behind the analytic image at most one frame of motion plus a pixel,
    // and the trail behind it reported. Control: the analytic image three frames ahead.
    const auto rolling = [](bool reference, int ahead) {
        return [=](Check& c) {
            c.show(reference ? std::initializer_list<unsigned>{c.ball, c.ballMirrored}
                             : std::initializer_list<unsigned>{c.mirror, c.ball});
            auto v = temporal(view());
            for (unsigned i = 0; i < ballFrames; ++i) {
                const float x = -.8f + ballStep * float(i);
                c.place(c.ball, {x, ballRadius, 1});
                c.place(c.ballMirrored, {x + ballStep * float(ahead), -ballRadius, 1});
                v.cut = i == 0;
                c.pipeline->draw(v, dark(), effects());
            }
            c.place(c.ball, {0, ballRadius, 1});
            c.place(c.ballMirrored, {0, -ballRadius, 1});
        };
    };
    add("ball", plain, rolling(false, 0));
    // The same roll at three times the speed, the trail check's control.
    add("ball-fast", plain, [](Check& c) {
        c.show({c.mirror, c.ball});
        auto v = temporal(view());
        for (unsigned i = 0; i < ballFrames; ++i) {
            const float last = -.8f + ballStep * float(ballFrames - 1);
            c.place(c.ball, {last - 3 * ballStep * float(ballFrames - 1 - i), ballRadius, 1});
            v.cut = i == 0;
            c.pipeline->draw(v, dark(), effects());
        }
        c.place(c.ball, {0, ballRadius, 1});
    });
    // The analytic ball at its last position in one unjittered frame: no history, no trail.
    add("ball-exact", plain, [](Check& c) {
        c.show({c.ball, c.ballMirrored});
        const float last = -.8f + ballStep * float(ballFrames - 1);
        c.place(c.ball, {last, ballRadius, 1});
        c.place(c.ballMirrored, {last, -ballRadius, 1});
        auto v = single(view());
        v.cut = true;
        c.pipeline->draw(v, dark(), effects());
        c.place(c.ball, {0, ballRadius, 1});
        c.place(c.ballMirrored, {0, -ballRadius, 1});
    });
    add("ball-reference", plain, rolling(true, 0));
    add("ball-ahead", plain, rolling(true, 3));
    {
        const float x = -.8f + ballStep * float(ballFrames - 1);
        const auto stepPx = pixel(view(), {x + ballStep, -ballRadius, 1}).x - pixel(view(), {x, -ballRadius, 1}).x;
        const auto top = pixel(view(), {x, 0, 1 + ballRadius}).y + 1;
        for (const auto* other : {"ball-reference", "ball-ahead"})
            record(R"({"kind":"lag","check":"ball-lag","shot":"ball","other":")" + std::string(other) +
                   R"(","rows":[)" + num(top) + "," + num(pixel(view(), {x, -2 * ballRadius, 1 - ballRadius}).y + 4) +
                   R"(],"step":)" + num(stepPx) + R"(,"maximum":)" + num(stepPx + 1) + R"(,"control":)" +
                   flag(std::string(other) == "ball-ahead") + "}");
        // The reflection's trail, green pixels outside the exact ball, at most 1.5
        // times the analytic ball's own antialiasing trail plus one frame of motion across the
        // ball (the lag the guide accepts). Control: the roll at three times the speed.
        const float diameter = pixel(view(), {x, 0, 1 + ballRadius}).y - pixel(view(), {x, -2 * ballRadius, 1 + ballRadius}).y;
        for (const auto* shot : {"ball", "ball-fast"})
            record(R"({"kind":"trail","check":"ball-trail","shot":")" + std::string(shot) +
                   R"(","other":"ball-reference","exact":"ball-exact","rows":[)" + num(top) + "," +
                   num(pixel(view(), {x, -2 * ballRadius, 1 - ballRadius}).y + 4) + R"(],"factor":1.5,"strip":)" +
                   num(std::abs(diameter) * stepPx) + R"(,"control":)" + flag(std::string(shot) == "ball-fast") + "}");
    }

    // A strength change keeps the colour history. The post's own rows, which no
    // reflection reaches, after one frame at strength 0.8 match the same frame at strength 1
    // within 2 codes. Control: the same frame with a cut. (First frozen against the frame before;
    // the post's top edge differs by 183 codes between any two settled frames, so after that run
    // the reference became the same frame at strength 1, and the frame before is reported.)
    const auto strengthShot = [](int step) {
        return [=](Check& c) {
            c.show({c.mirror, c.post});
            c.settleView(temporal(view()), effects());
            if (step > 0) {
                auto fx = effects();
                fx.reflections = step == 3 ? 1.f : .8f;
                auto v = temporal(view());
                v.cut = step == 2;
                c.pipeline->draw(v, dark(), fx);
            }
        };
    };
    add("strength-before", env, strengthShot(0));
    add("strength-after", env, strengthShot(1));
    add("strength-cut", env, strengthShot(2));
    add("strength-same", env, strengthShot(3));
    {
        const auto topRow = pixel(view(), {0, postHeight, postHalf}).y - 2, contact = pixel(view(), {0, 0, postHalf}).y;
        for (const auto* shot : {"strength-after", "strength-cut"})
            record(R"({"kind":"pixels","check":"strength-keeps-history","shot":")" + std::string(shot) +
                   R"(","other":"strength-same","rows":[)" + num(topRow) + "," + num(contact - 2) +
                   R"(],"maximum":2,"control":)" + flag(std::string(shot) == "strength-cut") + "}");
        record(R"({"kind":"pixels","check":"strength-keeps-history","shot":"strength-same","other":"strength-before","rows":[)" +
               num(topRow) + "," + num(contact - 2) + R"(],"maximum":2,"report":true})");
    }

    // A render target keeps its own source: drawn after another target in every batch it matches
    // the target drawn alone within 2 codes. Control: the other target's view.
    const auto targetShot = [](bool both, unsigned shown) {
        return [=](Check& c) {
            c.show({c.mirror, c.post, c.wall});
            const std::array targets{gpu::RenderTarget{width, height}, gpu::RenderTarget{width, height}};
            c.pipeline->setTargets(targets);
            auto first = temporal(low()), second = temporal(view());
            for (unsigned i = 0; i < settle; ++i) {
                first.cut = second.cut = i == 0;
                if (both)
                    c.pipeline->renderTo(0, first, dark(), effects());
                c.pipeline->renderTo(1, second, dark(), effects());
                if (!both)
                    c.pipeline->renderTo(0, second, dark(), effects());
                gpu::Hud hud;
                hud.target(shown, {0, 0, float(width), float(height)});
                c.pipeline->present(hud);
            }
            c.pipeline->setTargets({});
        };
    };
    add("target", env, targetShot(true, 1));
    add("target-alone", env, targetShot(false, 1));
    add("target-other", env, targetShot(true, 0));
    record(R"({"kind":"blocks","check":"target","shot":"target","other":"target-alone","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"blocks","check":"target","shot":"target-other","other":"target-alone","rows":[0,540],"maximum":2,"control":true})");

    // Off: reserved but at strength 0 draws exactly what a pipeline without reflections draws.
    // Control: strength 1.
    add("off-reserved", env, [](Check& c) {
        c.show({c.mirror, c.post});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx);
    });
    add("off-on", env, [](Check& c) {
        c.show({c.mirror, c.post});
        c.settleView(temporal(view()), effects());
    });
    add("off-absent", off, [](Check& c) {
        c.pipeline.reset();
        c.current = configs;
        gpu::Config cfg{.width = width, .height = height, .shaderDirectory = c.shaders, .debug = c.debug, .repeatable = true};
        if (!c.canvas.empty())
            cfg.canvas = c.canvas;
        cfg.offscreenClear = {0, 0, 0, 1};
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.environment = &c.sky;
        c.pipeline = std::make_unique<gpu::Pipeline>(c.scene, cfg, q);
        c.show({c.mirror, c.post});
        auto fx = effects();
        fx.reflections = 0;
        c.settleView(temporal(view()), fx); // current stays unset: the next shot makes its own.
    });
    record(R"({"kind":"same","check":"off-path","shot":"off-reserved","other":"off-absent","control":false})");
    record(R"({"kind":"same","check":"off-path","shot":"off-on","other":"off-absent","control":true})");

    // Fog: the reflection reads the fogged previous frame, so the fog between the floor and the
    // post counts twice and its in-scatter once more. Reported against the mirrored post in the
    // same fog, the true path. Decision in docs/reflections.md#fog.
    const auto fogShot = [](bool reference) {
        return [=](Check& c) {
            c.show(reference ? std::initializer_list<unsigned>{c.post, c.mirrored}
                             : std::initializer_list<unsigned>{c.mirror, c.post});
            auto fx = effects(true);
            fx.fog.extinction = .08f;
            fx.fog.albedo = glm::vec3(0);
            fx.fog.distance = 32;
            c.settleView(single(view()), fx);
        };
    };
    add("fog", fogged, fogShot(false));
    add("fog-reference", fogged, fogShot(true));
    {
        const auto p = floorPoint(view(), .5f * postHeight);
        const float nv = glm::normalize(view().eye - p).y;
        record(R"({"kind":"ratio","check":"fog-error","shot":"fog","other":"fog-reference","px":)" +
               px(pixel(view(), p)) + R"(,"weight":)" +
               num(gpu::detail::reflectionWeight(floorBase, .072f, nv).y) + "}");
    }

    // A fixed camera sees the ball leave through the upper edge. Its floor image stays in view.
    // These are consecutive ticks. Preserve the analytic centre independently of screen visibility.
    const auto down = tilted(20);
    for (unsigned tick = 0; tick <= 40; ++tick) {
        const glm::vec3 centre{0, 1.65f + .04f * float(tick), lampEnd.z};
        const auto point = pixel(down, {0, -centre.y, centre.z});
        const float topAngle = 10 * pi / 180;
        const bool outside = (centre.y - down.eye.y) * std::cos(topAngle) -
                                 (down.eye.z - centre.z) * std::sin(topAngle) > ballRadius;
        const auto name = "crossing-" + std::to_string(tick);
        crossing += (tick ? "," : "") + std::string(R"({"shot":")") + name + R"(","px":)" + px(point) +
                    R"(,"outside":)" + flag(outside) + "}";
        add(name, plain, [=](Check& c) {
            c.show({c.mirror, c.ball});
            c.place(c.ball, centre);
            auto v = single(down);
            if (!tick)
                c.settleView(v, effects());
            else
                c.pipeline->draw(v, dark(), effects());
        });
    }
    add("crossing-empty", plain, [=](Check& c) {
        c.show({c.mirror});
        c.settleView(single(down), effects());
    });
    add("crossing-exact", plain, [=](Check& c) {
        c.show({c.ballMirrored});
        c.place(c.ballMirrored, {0, -lampEnd.y, lampEnd.z});
        c.settleView(single(down), effects());
        c.place(c.ballMirrored, {0, -ballRadius, 1});
    });
    add("crossing-baked", lamp, [=](Check& c) {
        c.show({c.mirror, c.interior, c.ball});
        c.place(c.ball, lampEnd);
        auto fx = effects();
        fx.probes = c.lampLight;
        c.settleView(single(down), fx);
        c.place(c.ball, {0, ballRadius, 1});
    });
    // Look down steeply enough that the wall itself is entirely above the view.
    for (bool local : {false, true})
        add(local ? "room-dark" : "room-open", local ? room : env, [=](Check& c) {
            auto fx = effects();
            if (local) {
                c.show({c.mirror, c.interior});
                fx.probes = c.roomLight;
            } else {
                c.show({c.mirror});
            }
            c.settleView(single(tilted(48)), fx);
        });

    // Runtime checks for formerly missing permutations. Force each program to create
    // its actual shader resources and draw the original mirror.
    for (auto [config, name] : std::array{std::pair{cutout, "cutouts"}, std::pair{integrated, "joint"},
                                         std::pair{motion, "motion"}, std::pair{compact, "compact"},
                                         std::pair{hard, "hard"}, std::pair{refine, "refined"}}) {
        const auto label = std::string("combination-") + name;
        add(label, config, [config](Check& c) {
            c.show({config == integrated ? c.mapped : c.mirror, c.post});
            auto fx = effects(true);
            if (config == integrated)
                fx.filterNormals = fx.jointFiltering = true;
            c.settleView(single(view()), fx);
            if (c.pipeline->reflectionState().technique != gpu::ReflectionTechnique::screen)
                throw std::runtime_error("Missing reflection in combined pipeline");
        });
        record(R"({"kind":"value","check":")" + label + R"(","shot":")" + label + R"(","px":)" +
               px(pixel(view(), floorPoint(view(), .5f * postHeight))) + R"(,"expected":)" +
               num(postColour.y * gpu::detail::reflectionWeight(
                                      floorBase, .072f, glm::normalize(view().eye - floorPoint(view(), .8f)).y).y) +
               R"(,"tolerance":0.03,"control":false})");
    }
    // Same paired atlases with the local box disabled must expose the distant sky.
    add("room-distant", room, [](Check& c) {
        c.show({c.mirror});
        c.settleView(single(tilted(48)), effects());
        auto state = c.pipeline->reflectionState();
        if (state.technique != gpu::ReflectionTechnique::screen || state.probe)
            throw std::runtime_error("Expected the shared screen trace without the local box");
    });
    record(R"({"kind":"pixels","check":"room-distant","shot":"room-distant","other":"room-open","rows":[0,540],"maximum":2,"control":false})");
    record(R"({"kind":"pixels","check":"room-distant","shot":"room-dark","other":"room-open","rows":[0,540],"maximum":2,"control":true})");

    // Reuse the frozen camera paths and negative controls. Check the original screen
    // technique separately, including the identical shot with a plane forced off.
    const auto repeat = [&](const std::string& name, Config config = plane) {
        const auto i = std::ranges::find(shots, name, &Shot::name);
        if (i == shots.end())
            throw std::logic_error("Missing reflection fixture " + name);
        add("plane-" + name, config, i->draw);
    };
    for (const char* name : {"mirror", "mirror-half", "mirror-ortho", "mirror-half-ortho", "rough", "rough-settled", "rough-two", "ball"})
        repeat(name);
    for (unsigned tick = 0; tick <= 40; ++tick)
        repeat("crossing-" + std::to_string(tick));
    repeat("mirror-4x", plane4);
    // The primary camera can enlarge a tiny emitter using screen coordinates.
    // The virtual camera must rasterize its geometry at the reflected position.
    for (bool filter : {false, true}) {
        add(filter ? "plane-emitter" : "plane-sphere", plane, [filter](Check& c) {
            struct Footprint : render::ScenePolicy {
                unsigned draw;
                glm::vec3 center;
                float radius;
                mutable const render::FrameView* camera = nullptr;
                void begin(const render::FrameView& frame, const render::Frustum&) const { camera = &frame; }
                void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
                    if (id == draw && !render::filterEmissiveSphere(style, *camera, center, radius))
                        throw std::runtime_error("Expected a filtered sphere in the primary camera");
                }
            };
            c.show({c.mirror, c.ball});
            auto& local = c.scene.nodes[c.scene.draws[c.ball].node].local;
            const auto saved = local;
            const glm::vec3 center{.6f, 1.3f, 0};
            const float radius = .018f;
            local = glm::scale(at(center), glm::vec3(radius / ballRadius));
            c.scene.updateWorld();
            auto camera = single(view());
            camera.cut = true;
            if (filter)
                c.pipeline->draw(camera, dark(), effects(true), Footprint{.draw = c.ball, .center = center, .radius = radius});
            else
                c.pipeline->draw(camera, dark(), effects(true));
            local = saved;
            c.scene.updateWorld();
        });
    }
    record(R"({"kind":"pixels","check":"plane-footprint","shot":"plane-emitter","other":"plane-sphere","rows":[320,540],"maximum":0,"control":false})");
    record(R"({"kind":"pixels","check":"plane-footprint","shot":"plane-emitter","other":"plane-clear","rows":[320,540],"maximum":0,"control":true})");
    // A unit-index window with zero specular must pass the floor reflection
    // through, even on the first frame. The half-strength control must fail.
    for (bool control : {false, true}) {
        const std::string name = control ? "plane-window-half" : "plane-window";
        add(name, through, [control](Check& c) {
            c.show({c.mirror, c.post, c.pane});
            auto fx = effects(true);
            fx.reflections = control ? .5f : 1.f;
            c.settleView(single(view()), fx, 1);
        });
        const auto middle = floorPoint(view(), .5f * postHeight);
        const auto colour = postColour.y * gpu::detail::reflectionWeight(
            floorBase, .072f, cosine(view(), middle)).y;
        record(R"({"kind":"value","check":"plane-through","shot":")" + name + R"(","px":)" +
               px(pixel(view(), middle)) + R"(,"expected":)" + num(colour) +
               R"(,"tolerance":0.03,"control":)" + flag(control) + "}");
    }
    // Thin smoke before the floor dims its reflection by its own opacity and does not remove it.
    // Behind the floor point the mirrored camera looks past thin smoke and draws a dense sheet.
    {
        const auto middle = floorPoint(view(), .5f * postHeight);
        const auto colour = postColour.y * gpu::detail::reflectionWeight(
            floorBase, .072f, cosine(view(), middle)).y;
        const auto smoke = [&](const std::string& name, bool dense, bool behind, float strength, Config config = plane) {
            const glm::vec3 place{0, 1, behind ? .5f * (middle.z + postHalf) : 4.f};
            add(name, config, [=](Check& c) {
                const auto sheet = dense ? c.soot : c.haze;
                c.place(sheet, place);
                c.show({c.mirror, c.post, sheet});
                auto fx = effects(true);
                fx.reflections = strength;
                c.settleView(single(view()), fx);
            });
        };
        const auto value = [&](const std::string& shot, float expected, bool control) {
            record(R"({"kind":"value","check":"plane-smoke","shot":")" + shot + R"(","px":)" + px(pixel(view(), middle)) +
                   R"(,"expected":)" + num(expected) + R"(,"tolerance":0.03,"control":)" + flag(control) + "}");
        };
        smoke("plane-smoke", false, false, 1);
        smoke("plane-smoke-half", false, false, .5f);
        smoke("plane-haze", false, true, 1);
        smoke("plane-soot", true, true, 1);
        value("plane-smoke", .7f * colour, false);
        value("plane-smoke-half", .7f * colour, true);
        value("plane-haze", colour, false);
        value("plane-soot", colour, true);
        // The same with shadow pages, whose camera program tests depth early on Direct3D 12.
        smoke("plane-pages-smoke", false, false, 1, planePages);
        smoke("plane-pages-haze", false, true, 1, planePages);
        value("plane-pages-smoke", .7f * colour, false);
        value("plane-pages-haze", colour, false);
        record(R"({"kind":"most","check":"plane-soot","shot":"plane-soot","px":)" + px(pixel(view(), middle)) +
               R"(,"maximum":)" + num(.02f * colour) + R"(,"control":false})");
    }
    add("plane-split", partial, [](Check& c) {
        c.show({c.mirror, c.post});
        c.settleView(single(view()), effects(true));
    });
    for (const auto* name : {"plane-split", "mirror-half"}) {
        const auto middle = floorPoint(view(), .5f * postHeight);
        const auto colour = postColour.y * gpu::detail::reflectionWeight(
            floorBase, .072f, cosine(view(), middle)).y;
        for (int x = -2; x <= 2; ++x)
            record(R"({"kind":"value","check":"plane-edge","shot":")" + std::string(name) + R"(","px":)" +
                   px(pixel(view(), middle) + glm::vec2(x, 0)) + R"(,"expected":)" + num(colour) +
                   R"(,"tolerance":0.03,"control":)" + flag(std::string_view(name) == "mirror-half") + "}");
    }
    for (unsigned tick = 0; tick < 30; ++tick)
        repeat("noise-" + std::to_string(tick), planeEnv);
    repeat("thin", planeSide);
    repeat("block", planeSide);
    add("plane-under", plane, [](Check& c) {
        c.show({c.mirror, c.mirrored});
        c.settleView(single(view()), effects(true));
    });
    repeat("empty", planeEnv);
    add("plane-clear", plane, [](Check& c) {
        c.show({c.mirror});
        c.settleView(single(view()), effects(true));
    });
    for (const auto& [name, config] : {std::pair{"plane-force", forced}, {"plane-away", clipped},
                                      {"plane-low", plane}, {"plane-matte", plane}}) {
        add(name, config, [=](Check& c) {
            const std::string_view mode(name);
            c.show({mode == "plane-matte" ? c.rough : c.mirror, c.post});
            auto fx = effects(true);
            if (mode == "plane-low")
                fx.screenReflections.quality = gpu::ReflectionQuality::low;
            if (mode == "plane-matte")
                fx.screenReflections.maxRoughness = .2f;
            c.settleView(single(view()), fx);
        });
    }
    for (const auto* name : {"plane-force", "plane-away"})
        record(R"({"kind":"pixels","check":"plane-fallback","shot":")" + std::string(name) +
               R"(","other":"mirror","rows":[0,540],"maximum":0,"control":false})");
    record(R"({"kind":"pixels","check":"plane-clip","shot":"plane-under","other":"plane-clear","rows":[0,540],"maximum":0,"control":false})");
    // A post through the floor. The mirrored view cuts what is under the plane, which must not hide
    // the reflection of what stands behind it.
    for (const bool under : {false, true})
        add(under ? "plane-pages-under" : "plane-pages", planePages, [=](Check& c) {
            if (under) {
                c.place(c.mirrored, {0, .05f - .5f * postHeight, 4});
                c.show({c.mirror, c.post, c.mirrored});
            } else {
                c.show({c.mirror, c.post});
            }
            c.settleView(single(view()), effects(true));
            c.place(c.mirrored, {0, -.5f * postHeight, 0});
        });
    add("plane-pages-clear", planePages, [](Check& c) {
        c.show({c.mirror});
        c.settleView(single(view()), effects(true));
    });
    for (const std::string name : {"plane-pages", "plane-pages-under", "plane-pages-clear"}) {
        const auto middle = floorPoint(view(), .5f * postHeight);
        const auto colour = postColour.y * gpu::detail::reflectionWeight(
            floorBase, .072f, cosine(view(), middle)).y;
        record(R"({"kind":"value","check":"plane-through-floor","shot":")" + name + R"(","px":)" +
               px(pixel(view(), middle)) + R"(,"expected":)" + num(colour) + R"(,"tolerance":0.03,"control":)" +
               flag(name == "plane-pages-clear") + "}");
    }
    record(R"({"kind":"pixels","check":"plane-clip","shot":"plane-mirror","other":"plane-clear","rows":[0,540],"maximum":0,"control":true})");

    // Refused combinations and settings name what to change. A refused draw keeps the pipeline:
    // the next good frame draws.
    add("refusals", plain, [](Check& c) {
        c.refusals.clear();
        const auto attempt = [&](auto&& f) {
            try {
                f();
                c.refusals.push_back("accepted");
            } catch (const std::invalid_argument& e) {
                c.refusals.push_back(e.what());
            }
        };
        gpu::Config cfg{.width = 64, .height = 64, .shaderDirectory = c.shaders, .debug = c.debug, .repeatable = true};
        if (!c.canvas.empty())
            cfg.canvas = c.canvas;
        attempt([&] {
            gpu::Quality q{.photometric = false};
            q.screenReflections = true;
            gpu::Pipeline p(c.scene, cfg, q);
        });
        attempt([&] {
            gpu::Quality q{.photometric = true};
            q.screenReflections = true;
            q.alternateRaster = gpu::RasterProfile{4, 1024};
            gpu::Pipeline p(c.scene, cfg, q);
        });
        attempt([&] {
            gpu::Quality q{.photometric = true};
            q.screenReflections = true;
            q.tracing = gpu::Tracing::required;
            gpu::Pipeline p(c.scene, cfg, q);
        });
        c.show({c.mirror, c.post});
        attempt([&] {
            gpu::Effects fx = effects();
            fx.reflections = 1.5f;
            c.pipeline->draw(temporal(view()), dark(), fx);
        });
        attempt([&] {
            gpu::Effects fx = effects();
            fx.screenReflections.maxDistance = 0;
            c.pipeline->draw(temporal(view()), dark(), fx);
        });
        c.settleView(single(view()), effects(true));
    });
    record(R"({"kind":"value","check":"refusal-recovers","shot":"refusals","px":)" +
           px(pixel(view(), floorPoint(view(), .5f * postHeight))) + R"(,"expected":)" +
           num(postColour.y * gpu::detail::reflectionWeight(
                                  floorBase, .072f, glm::normalize(view().eye - floorPoint(view(), .8f)).y).y) +
           R"(,"tolerance":0.03,"control":false})");
}

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Indicative GPU cost: kit-check --reflections-cost in a build with -DKIT_CHECK_COST=ON. The
// mirror or rough floor fills the lower half of a 1672x941 temporal view with the post, the
// wall and the ball above it. The GPU is shared with the desktop, so read medians as indicative.
inline void cost(const std::filesystem::path& shaders) {
    Check c(shaders, false);
    struct Tier {
        const char* name;
        bool reserved;
        float strength;
        gpu::ReflectionQuality quality;
        bool rough;
    };
    using Q = gpu::ReflectionQuality;
    const Tier tiers[]{{"not reserved", false, 0, Q::medium, false}, {"reserved, strength 0", true, 0, Q::medium, false},
                       {"low, mirror", true, 1, Q::low, false},       {"medium, mirror", true, 1, Q::medium, false},
                       {"high, mirror", true, 1, Q::high, false},     {"low, roughness 0.4", true, 1, Q::low, true},
                       {"medium, roughness 0.4", true, 1, Q::medium, true}, {"high, roughness 0.4", true, 1, Q::high, true}};
    constexpr unsigned w = 1672, h = 941;
    std::cout << "reflection cost at " << w << "x" << h << ", median of 300 frames after 60, ms\n" << std::fixed
              << std::setprecision(3);
    for (const auto& tier : tiers) {
        c.show({tier.rough ? c.rough : c.mirror, c.post, c.wall, c.ball});
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.screenReflections = tier.reserved;
        q.benchmark = true;
        const auto made = std::chrono::steady_clock::now();
        gpu::Pipeline pipeline(c.scene, {.width = w, .height = h, .shaderDirectory = shaders, .repeatable = true}, q);
        const double setup = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - made).count();
        auto fx = Check::effects();
        fx.reflections = tier.strength;
        if (tier.reserved)
            fx.screenReflections.quality = tier.quality;
        render::ViewInput v{.camera = view(), .width = w, .height = h, .sampling = render::Sampling::temporal,
                            .jitter = true};
        v.camera.aspect = float(w) / h;
        std::vector<double> sceneMs, gpuMs;
        for (int frame = 0; frame < 360; ++frame) {
            v.cut = frame == 0;
            pipeline.draw(v, Check::dark(), fx);
            pipeline.benchmarkWait();
            if (frame < 60)
                continue;
            const auto sample = pipeline.benchmarkSample();
            sceneMs.push_back(sample.sceneMs);
            gpuMs.push_back(sample.gpuMs);
        }
        const auto median = [](std::vector<double> m) {
            std::ranges::sort(m);
            return m[m.size() / 2];
        };
        std::cout << "  " << tier.name << "  scene " << median(sceneMs) << "  frame " << median(gpuMs) << "  (setup "
                  << setup << " on the CPU clock)\n";
    }
}
#endif

} // namespace reflectcheck
