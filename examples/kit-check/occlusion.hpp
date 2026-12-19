#pragma once
// Ambient occlusion on both players: kit-check --occlusion. Each step draws a few frames
// and captures some of them. occlusion.mjs measures the captures against the frozen
// criteria of docs/ambient-occlusion.md, and the crease steps against the CPU reference
// of engine/device/ambient-occlusion.hpp over the same analytic depth.
// Grey surfaces of albedo 0.5. The measured steps light them with ambient light only and
// read the exposed green channel (Measurement::exposed), so the ratio of two frames is exact.

#include <engine/device/pipeline.hpp>
#include <engine/render/atmosphere.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace occlusion {
using namespace engine;
enum Kind {
    measured, // Ambient only, exposed green channel.
    display,  // Ambient only, display codes.
    direct,   // Sun only, no ambient, environment or bounce: occlusion must change nothing.
    moving,   // Jittered history for 120 frames, still or panning. Every frame is captured.
    settled,  // One frame of the pan, held until history settles.
    refused,  // Combinations the pipeline must refuse.
};
// Pipelines. Each is made when a step first asks for it.
enum Setup { base, four, sky, cascades };
// Views of the analytic scene.
enum View { open90, open45, open15, open5, crease, ortho, post, still, pan, target, shaders, skyView };
struct Step {
    std::string name;
    Kind kind;
    View view;
    bool on;
    int frames;
    Setup setup = base;
    int at = 0; // Pan frame of a settled step.
};
inline constexpr unsigned width = 960, height = 540;
inline constexpr int sequence = 120, settle = 24;
inline constexpr float radius = .5f, albedo = .5f;
inline constexpr std::array checkpoints{20, 40, 60, 80, 100, 119}; // Pan frames compared with settled views.

inline const std::vector<Step>& steps() {
    static const std::vector<Step> list = [] {
        std::vector<Step> s;
        const auto both = [&](const std::string& name, Kind kind, View view, int frames, Setup setup = base, int at = 0) {
            for (const bool on : {true, false})
                s.push_back({name + (on ? "-on" : "-off"), kind, view, on, frames, setup, at});
        };
        both("open-90", measured, open90, 3);
        both("open-45", measured, open45, 3);
        both("open-15", measured, open15, 3);
        both("open-5", measured, open5, 3);
        both("crease", measured, crease, 3);
        both("ortho", measured, ortho, 3);
        both("crease-4x", measured, crease, 3, four);
        both("post", display, post, 3);
        both("direct", direct, crease, 3);
        both("still", moving, still, sequence);
        both("pan", moving, pan, sequence);
        for (const int at : checkpoints)
            both("settled-" + std::to_string(at), settled, pan, settle, base, at);
        // Every other path the pipeline supports with occlusion: each must darken the crease.
        both("variant-4x", display, crease, 6, four);
        both("variant-atmosphere", display, skyView, 6, sky);
        both("variant-cascades", display, crease, 6, cascades);
        both("variant-target", display, target, 6);
        both("variant-shaders", display, shaders, 6);
        s.push_back({"refused", refused, crease, false, 1});
        return s;
    }();
    return list;
}

// One frame of the pan: across the crease and back, 0.2 degrees and 2 cm sideways a frame,
// so the ball and the card move across the wall and reveal it.
inline float panTime(int frame) { return float(frame < sequence / 2 ? frame : sequence - frame); }
inline glm::vec3 panForward(int frame) {
    const float yaw = glm::radians(-6.f + .2f * panTime(frame));
    return glm::normalize(glm::vec3(std::sin(yaw) * .9f, -.45f, -std::cos(yaw) * .9f));
}
inline glm::vec3 panEye(int frame) { return {-.6f + .02f * panTime(frame), 1.6f, 0}; }

inline render::Perspective lens(View view, int frame) {
    const float aspect = float(width) / height;
    const auto look = [&](glm::vec3 eye, glm::vec3 forward, float ortho = 0) {
        render::Perspective p{eye, glm::normalize(forward), .9f, aspect, .1f, 80};
        p.orthoHeight = ortho;
        return p;
    };
    // The open floor from 1.7 m up, down to 5 degrees above it.
    const auto down = [&](float degrees) {
        const float a = glm::radians(degrees);
        return look({40, 1.7f, 30}, {0, -std::sin(a), -std::cos(a)});
    };
    switch (view) {
    case open90:
        return look({40, 1.7f, 30}, {0, -1, -.0001f});
    case open45:
        return down(45);
    case open15:
        return down(15);
    case open5:
        return down(5);
    case ortho:
        return look({.3f, 3.6f, 2.6f}, {.3f, -.6f, -1}, 4);
    case post:
        return look({-30, 1.5f, 0}, {0, 0, -1});
    case pan:
    case still:
        return look(panEye(view == pan ? frame : 0), panForward(view == pan ? frame : 0));
    case skyView:
        return look({0, 1.6f, 0}, {.35f, -.2f, -1});
    default: // crease, target, shaders
        return look({0, 1.6f, 0}, {.35f, -.45f, -1});
    }
}
} // namespace occlusion

struct OcclusionCheck {
    using Step = occlusion::Step;
    engine::render::Scene scene;
    int floorNode = 0, wallNode = 0, postNode = 0, farNode = 0, ballNode = 0, cardNode = 0;
    std::filesystem::path root;
    bool debug = false;
    occlusion::Setup current = occlusion::base;
    std::unique_ptr<engine::render::atmosphere::Atlas> air;
    std::unique_ptr<engine::gpu::Pipeline> pipeline;
    std::string refusals;

    explicit OcclusionCheck(const std::filesystem::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        using namespace engine;
        render::MeshBuilder b;
        const auto grey = b.material({.name = "Grey", .base = {occlusion::albedo, occlusion::albedo, occlusion::albedo, 1},
                                      .roughness = 1});
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto up = glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0});
        floorNode = int(b.mesh(b.geometry(render::plane(160, 160, 4, 4)), grey, up).index());
        // The crease: a wall meeting the floor 3 m ahead of the eye at the origin.
        wallNode = int(b.mesh(b.geometry(render::plane(12, 5)), grey, at({0, 2.5f, -3})).index());
        // A post 10 cm wide 2 m ahead of an eye at (-30, 1.5, 0), and a wall 20 m behind it.
        postNode = int(b.mesh(b.geometry(render::box(.1f, 12, .1f)), grey, at({-30, 6, -2})).index());
        farNode = int(b.mesh(b.geometry(render::plane(60, 30)), grey, at({-30, 15, -22})).index());
        // A host surface shader and a cutout beside the crease.
        const auto toon = b.material({.name = "Toon", .base = {.6f, .3f, .2f, 1}, .roughness = .6f, .shader = 0});
        ballNode = int(b.mesh(b.geometry(render::sphere(.4f, 48, 24)), toon, at({.8f, .4f, -2.5f})).index());
        const auto cut = b.material({.name = "Cutout", .base = {.3f, .5f, .3f, 1}, .roughness = 1, .cutoff = .5f,
                                     .doubleSided = true});
        cardNode = int(b.mesh(b.geometry(render::plane(.8f, .8f)), cut, at({-.6f, .4f, -2.6f})).index());
        scene = b.finish();
    }

    void use(occlusion::Setup setup) {
        using namespace engine;
        if (pipeline && setup == current)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Config config{.width = occlusion::width, .height = occlusion::height, .shaderDirectory = root / "shaders",
                           .canvas = "#view"};
        config.debug = debug;
        gpu::Quality quality{.photometric = true, .outputPass = true, .ambientOcclusion = true};
        if (setup != occlusion::sky) // Host shaders do not take the atmosphere.
            quality.shaders = {"toon"};
        if (setup == occlusion::four)
            quality.sceneSamples = 4;
        if (setup == occlusion::sky) {
            if (!air)
                air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
            quality.atmosphere = air.get();
        }
        if (setup == occlusion::cascades)
            quality.shadowPages = 6;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (setup == occlusion::cascades)
            pipeline->setSunCascades(3, 30);
        current = setup;
    }

    void show(std::initializer_list<int> nodes) {
        for (auto& n : scene.nodes)
            n.visible = false;
        for (const int n : nodes)
            scene.nodes[std::size_t(n)].visible = true;
        // The ball's host shader exists only where the pipeline has one.
        auto& ball = scene.materials[scene.draws[std::size_t(ballNode)].material];
        ball.shader = current == occlusion::sky ? -1 : 0;
    }

    // Draw frame i of a step.
    void draw(const Step& step, int i) {
        using namespace engine;
        using namespace occlusion;
        if (step.kind == refused) {
            refusals = refuse();
            return;
        }
        use(step.setup);
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(1);
        light.exposure = .6f;
        gpu::Effects effects{.extent = 30, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.ambientOcclusion = {.enabled = step.on, .radius = radius};
        render::ViewInput view{.camera = lens(step.view, step.kind == settled ? step.at : i),
                               .width = width, .height = height, .sampling = render::Sampling::single,
                               .jitter = false, .cut = i == 0};
        show({floorNode, wallNode, ballNode, cardNode});
        switch (step.kind) {
        case measured:
            if (step.view <= open5)
                show({floorNode});
            else
                show({floorNode, wallNode});
            effects.measurement = gpu::Measurement::exposed;
            effects.channel = 1;
            break;
        case display:
            if (step.view == post)
                show({floorNode, postNode, farNode});
            break;
        case direct:
            light.ambient = glm::vec3(0);
            light.radiance = glm::vec3(3);
            light.direction = glm::normalize(glm::vec3(.4f, 1, .6f));
            break;
        case moving:
        case settled:
            view.sampling = render::Sampling::temporal;
            view.jitter = true;
            effects.feedback = .9f;
            break;
        case refused:
            break;
        }
        if (step.setup == sky) {
            light.radiance = glm::vec3(2);
            light.direction = glm::normalize(glm::vec3(.3f, .4f, -.5f));
        }
        if (step.setup == cascades) {
            light.radiance = glm::vec3(1);
            light.direction = glm::normalize(glm::vec3(.4f, 1, .6f));
        }
        if (step.view == target) {
            // A render target with its own history, shown full screen.
            const gpu::RenderTarget shape{width, height};
            if (i == 0)
                pipeline->setTargets(std::span(&shape, 1));
            pipeline->renderTo(0, view, light, effects);
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->present(hud);
            return;
        }
        pipeline->draw(view, light, effects);
    }

    // Each refusal must name both settings. Returns them as a JSON array.
    std::string refuse() {
        using namespace engine;
        pipeline.reset();
        gpu::Config config{.width = 64, .height = 64, .shaderDirectory = root / "shaders", .canvas = "#view"};
        std::string out = "[";
        const auto attempt = [&](const char* name, gpu::Quality quality, bool effectsOnly = false) {
            std::string message = "accepted";
            try {
                gpu::Pipeline p(scene, config, quality);
                if (effectsOnly) {
                    gpu::Effects effects;
                    effects.ambientOcclusion.enabled = true;
                    p.draw({.camera = occlusion::lens(occlusion::crease, 0), .width = 64, .height = 64}, {}, effects);
                }
            } catch (const std::exception& e) {
                message = e.what();
            }
            std::string quoted;
            for (const char c : message)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            out += std::string(out.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","message":")" + quoted + "\"}";
        };
        const gpu::Quality on{.photometric = true, .ambientOcclusion = true};
        auto q = on;
        q.alternateRaster = gpu::RasterProfile{4, 1024};
        attempt("alternateRaster", q);
        q = on;
        q.differentialMotion = true;
        attempt("differentialMotion", q);
        q = on;
        q.computeBend = true;
        attempt("computeBend", q);
        q = on;
        q.photometric = false;
        attempt("photometric", q);
        attempt("effects", {.photometric = true}, true);
        return out + "]";
    }

    // The CPU reference at pixels near the crease: [x, y, visibility, gap], as JSON.
    static std::string reference(occlusion::View view) {
        using namespace engine;
        const auto p = occlusion::lens(view, 0);
        gpu::detail::OcclusionImage image;
        image.width = occlusion::width;
        image.height = occlusion::height;
        image.forward = glm::dvec3(p.forward);
        image.right = glm::normalize(glm::cross(image.forward, glm::dvec3(0, 1, 0)));
        image.up = glm::cross(image.right, image.forward);
        image.parallel = p.orthographic();
        image.focal = image.parallel ? double(image.height) / p.orthoHeight : .5 * image.height / std::tan(.5 * p.fovY);
        image.positions.resize(std::size_t(image.width) * image.height);
        const glm::dvec3 eye(p.eye);
        for (unsigned y = 0; y < image.height; ++y)
            for (unsigned x = 0; x < image.width; ++x) {
                const double sx = (x + .5 - .5 * image.width) / image.focal;
                const double sy = (.5 * image.height - y - .5) / image.focal;
                glm::dvec3 o(0), d = image.forward + image.right * sx + image.up * sy;
                if (image.parallel) {
                    o = image.right * sx + image.up * sy;
                    d = image.forward;
                }
                // The floor (y = 0) and the wall (z = -3, 12 m wide, 5 m tall), relative to the eye.
                double best = 1e300;
                if (d.y < 0)
                    best = std::min(best, (-eye.y - o.y) / d.y);
                if (d.z < 0) {
                    const double t = (-3 - eye.z - o.z) / d.z;
                    const glm::dvec3 hit = eye + o + d * t;
                    if (std::abs(hit.x) <= 6 && hit.y >= 0 && hit.y <= 5)
                        best = std::min(best, t);
                }
                if (best < 1e300 && best > 0)
                    image.positions[std::size_t(y) * image.width + x] = o + d * best;
            }
        std::string out = "[";
        for (unsigned y = 6; y < image.height - 6; y += 6)
            for (unsigned x = 6; x < image.width - 6; x += 6) {
                const auto& at = image.at(int(x), int(y));
                if (!at)
                    continue;
                const glm::dvec3 world = *at + eye;
                const bool floor = std::abs(world.y) < 1e-6;
                const double gap = floor ? world.z + 3 : world.y;
                if (gap > 1.5 * occlusion::radius || gap < .02)
                    continue;
                const double visible = gpu::detail::referenceVisibility(image, int(x), int(y),
                                                                       floor ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, 1),
                                                                       occlusion::radius, 24, 128);
                char item[96];
                std::snprintf(item, sizeof(item), "%s[%u,%u,%.5f,%.4f]", out.size() > 1 ? "," : "", x, y, visible, gap);
                out += item;
            }
        return out + "]";
    }

    // Steps, captures and references for occlusion.mjs.
    static std::string describe() {
        std::string out = R"({"radius":)" + std::to_string(occlusion::radius) + R"(,"albedo":)" +
                          std::to_string(occlusion::albedo) + R"(,"steps":[)";
        bool first = true;
        for (const auto& step : occlusion::steps()) {
            out += std::string(first ? "" : ",") + R"({"name":")" + step.name + R"(","kind":)" +
                   std::to_string(int(step.kind)) + R"(,"frames":)" + std::to_string(step.frames) + "}";
            first = false;
        }
        return out + R"(],"crease":)" + reference(occlusion::crease) + R"(,"ortho":)" + reference(occlusion::ortho) +
               "}";
    }
};
