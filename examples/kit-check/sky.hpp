// SPDX-License-Identifier: MIT
#pragma once
// A panorama behind the scene on both players: kit-check --sky (docs/sky.md). The pictures are
// formulas of the direction, so every reading has a value to compare with. baked.mjs reads the shots.
#include "baked.hpp"
#include <raysynapse/materials/sky.hpp>

namespace skycheck {
using namespace raysynapse;
using bakedcheck::Read, bakedcheck::width, bakedcheck::height;

inline constexpr glm::vec3 uniform{.35f, .5f, .7f};
inline glm::vec3 smooth(glm::vec3 d) { return .5f + .4f * d; }
// Bright and dark cells of 10 degrees.
inline constexpr float cell = std::numbers::pi_v<float> / 18;
inline glm::vec3 cells(glm::vec3 d) {
    const float u = std::atan2(d.z, d.x) / cell, v = std::acos(std::clamp(d.y, -1.f, 1.f)) / cell;
    return glm::vec3((int(std::floor(u)) + int(std::floor(v))) & 1 ? .9f : .1f);
}
template <class F> materials::Panorama panorama(unsigned w, F&& colour) {
    materials::Panorama p{w, w / 2, {}};
    for (unsigned y = 0; y < p.height; ++y)
        for (unsigned x = 0; x < p.width; ++x) {
            const float phi = (float(x) + .5f) / float(p.width) * 2 * std::numbers::pi_v<float> - std::numbers::pi_v<float>;
            const float theta = (float(y) + .5f) / float(p.height) * std::numbers::pi_v<float>;
            p.pixels.push_back(colour(glm::vec3(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi))));
        }
    return p;
}
// No surface in sight.
inline render::Perspective toward(glm::vec3 d) {
    return {{800, 30, -500}, glm::normalize(d), 1.f, float(width) / height, .1f, 60};
}
inline render::Perspective onScene() {
    const glm::vec3 eye(0, 1.4f, 5);
    return {eye, glm::normalize(glm::vec3(0, .9f, 0) - eye), .9f, float(width) / height, .1f, 60};
}
inline glm::vec3 direction(const render::Perspective& c, glm::vec2 pixel) {
    const auto right = glm::normalize(glm::cross(c.forward, glm::vec3(0, 1, 0))), up = glm::cross(right, c.forward);
    const auto ndc = (pixel / glm::vec2(width, height) * 2.f - 1.f) * glm::vec2(1, -1) * std::tan(c.fovY * .5f);
    return glm::normalize(c.forward + right * ndc.x * c.aspect + up * ndc.y);
}

enum Setup { stock, four, reversed, turned, squares, plain, plainFour, plainFog, plainPost, mirrored, rebuilt, small };

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::vector<Read> reads;
    std::vector<std::array<std::string, 3>> equal;
    std::string refusals = "[]";
    std::filesystem::path shaders;
    bool debug;
    render::Scene scene;
    materials::Environment flat, soft;
    materials::SkyPicture smoothSky, turnedSky, cellSky, uniformSky;
    gpu::ReflectionPlane surface{{0, .01f, 0}, {0, 1, 0}, {1, 0, 0}, {3, 3}, .5f};
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup current = stock;
    bool withPicture = false;

    Check(const std::filesystem::path& directory, bool debugLayer) : shaders(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto grey = b.material({.name = "Grey", .base = {.4f, .4f, .4f, 1}, .roughness = 1});
        const auto pane = b.material({.name = "Pane", .base = {.2f, .6f, .3f, .4f}, .roughness = .6f});
        const auto glossy = b.material({.name = "Mirror", .base = {.95f, .95f, .95f, 1}, .roughness = .02f, .metallic = 1});
        render::Material clear{.name = "Glass", .base = {1, 1, 1, 1}, .roughness = .05f};
        clear.lobes.transmission = 1;
        const auto glass = b.material(clear);
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        (void)b.mesh(b.geometry(render::box(1.4f, 1.4f, 1.4f)), grey, glm::rotate(at({-1.4f, .7f, 0}), .5f, {0, 1, 0}));
        (void)b.mesh(b.geometry(render::plane(1.2f, 1.2f)), pane, at({0, 1.2f, .4f}));
        (void)b.mesh(b.geometry(render::plane(1.2f, 1.2f)), glass, at({1.5f, 1.2f, .4f}));
        (void)b.mesh(b.geometry(render::plane(6, 6)), glossy, glm::rotate(at({0, .01f, 0}), -glm::half_pi<float>(), {1, 0, 0}));
        scene = b.finish();
        flat = materials::bakeEnvironment(1, 1, std::array{uniform}, 32, 32);
        auto round = panorama(1024, smooth);
        soft = materials::bakeEnvironment(round.width, round.height, round.pixels, 64, 64);
        smoothSky = materials::makeSkyPicture(round);
        materials::turnPanorama(round, std::numbers::pi_v<float> / 2);
        turnedSky = materials::makeSkyPicture(round);
        cellSky = materials::makeSkyPicture(panorama(2048, cells));
        uniformSky = materials::makeSkyPicture(panorama(64, [](glm::vec3) { return uniform; }));
        makeShots();
    }

    void use(Setup setup, bool picture) {
        if (pipeline && setup == current && picture == withPicture)
            return;
        pipeline.reset(); // One pipeline per window.
        gpu::Quality q{.photometric = true, .lobes = true};
        q.environment = setup >= plain && setup <= plainPost ? &flat : &soft;
        q.sceneSamples = setup == four || setup == plainFour ? 4 : 1;
        q.reversedDepth = setup == reversed || setup == plainPost;
        if (setup == plainFog || setup == plainPost)
            q.fogTile = 16;
        if (setup == rebuilt || setup == small)
            q.temporalScale = setup == small ? gpu::TemporalScale::percent67 : gpu::TemporalScale::native;
        if (setup == mirrored) {
            q.screenReflections = true;
            q.reflectionPlanes = {&surface, 1};
        }
        if (picture)
            q.sky = setup == turned ? &turnedSky : setup == squares || setup == rebuilt || setup == small ? &cellSky
                    : setup >= plain && setup <= plainPost ? &uniformSky : &smoothSky;
        const gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .canvas = "#view", .debug = debug,
                            .repeatable = true};
        pipeline = std::make_unique<gpu::Pipeline>(scene, c, q);
        current = setup;
        withPicture = picture;
    }
    struct Frame {
        Setup setup = stock;
        render::Perspective camera = onScene();
        int channel = -1; // Read this channel's exposed value, or draw the picture for -1.
        bool picture = true;
        bool cut = true;
        float feedback = 0;
    };
    void render(const Frame& f) {
        use(f.setup, f.picture);
        scene.nodes[scene.draws[3].node].visible = f.setup == mirrored;
        gpu::Lighting light;
        light.clear = glm::vec4(f.picture ? glm::vec3(1, 0, 1) : uniform, 1); // Must not show behind a picture.
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(0);
        gpu::Effects fx{.extent = 12, .indirect = 0, .feedback = f.feedback, .reflections = f.setup == mirrored ? 1.f : 0.f, .samples = 1};
        if (f.setup == plainFog || f.setup == plainPost)
            fx.fog.extinction = .02f, fx.fog.albedo = glm::vec3(.6f);
        if (f.channel >= 0) {
            fx.measurement = gpu::Measurement::exposed;
            fx.channel = unsigned(f.channel);
        }
        const render::ViewInput view{.camera = f.camera, .width = width, .height = height,
                                     .sampling = f.feedback > 0 ? render::Sampling::temporal : render::Sampling::single,
                                     .jitter = f.setup == rebuilt || f.setup == small, .cut = f.cut};
        for (int i = 0; i < (f.setup == mirrored ? 4 : 1); ++i)
            pipeline->draw(view, light, fx);
    }
    void draw(std::size_t shot) { shots.at(shot).draw(); }

    void look(const std::string& name, Setup setup, glm::vec3 d) {
        const auto camera = toward(d);
        for (int channel = 0; channel < 3; ++channel) {
            const auto shot = name + "-" + "rgb"[channel];
            shots.push_back({shot, [this, setup, camera, channel] { render({.setup = setup, .camera = camera, .channel = channel}); }});
            for (const float x : {40.5f, 480.5f, 919.5f})
                for (const float y : {30.5f, 270.5f, 509.5f}) {
                    auto from = direction(camera, {x, y});
                    if (setup == turned) // A quarter turn shows at +Z what stood at +X.
                        from = {from.z, from.y, -from.x};
                    reads.push_back({shot, {x, y}, smooth(from)[channel], .008f, "sky at " + std::to_string(int(x)) + ", " + std::to_string(int(y)), ""});
                }
        }
    }
    void pair(const std::string& name, Setup setup) {
        shots.push_back({name + "-clear", [this, setup] { render({.setup = setup, .picture = false}); }});
        shots.push_back({name, [this, setup] { render({.setup = setup}); }});
        equal.push_back({name + "-clear", name, "2"});
    }
    void makeShots() {
        look("ahead", stock, {1, .1f, .2f});
        look("seam", stock, {-1, -.1f, .01f}); // Both edges of the picture meet here.
        look("zenith", stock, {.05f, 1, .02f});
        look("nadir", stock, {.02f, -1, .05f});
        look("four", four, {-.3f, .4f, -1});
        look("reversed", reversed, {.3f, -.4f, 1});
        look("turned", turned, {.6f, .1f, 1});
        // A picture of one colour is the clear colour, at edges, through glass and in fog too.
        pair("plain", plain);
        pair("plain-four", plainFour);
        pair("plain-fog", plainFog);
        pair("plain-post", plainPost); // Fog with reversed depth.
        equal.push_back({"plain-fog", "plain-post", "2"});
        // Turn while history builds up, then take the same view without any. The cells must stay
        // as clean, and a motion that is off by a pixel smears every edge between them.
        const auto turn = [](int i) {
            const float a = .02f * float(i);
            return toward({std::cos(a), .12f, std::sin(a)});
        };
        shots.push_back({"pan-single", [this, turn] { render({.setup = squares, .camera = turn(24)}); }});
        shots.push_back({"pan", [this, turn] {
            for (int i = 0; i <= 24; ++i)
                render({.setup = squares, .camera = turn(i), .cut = i == 0, .feedback = .9f});
        }});
        equal.push_back({"pan-single", "pan", "40"});
        for (const auto setup : {rebuilt, small}) {
            const std::string name = setup == small ? "pan-67" : "pan-native";
            shots.push_back({name, [this, turn, setup] {
                for (int i = 0; i <= 24; ++i)
                    render({.setup = setup, .camera = turn(i), .cut = i == 0, .feedback = .9f});
            }});
            equal.push_back({"pan-single", name, "60"});
        }
        // The floor shows the sky above the camera, as sharp as the picture. Compare the channels,
        // because the metal takes the same share of each.
        shots.push_back({"mirror", [this] { render({.setup = mirrored}); }});
        for (int channel = 0; channel < 3; ++channel)
            shots.push_back({std::string("mirror-") + "rgb"[channel], [this, channel] { render({.setup = mirrored, .channel = channel}); }});
        for (const glm::vec2 at : {glm::vec2(100.5f, 480.5f), glm::vec2(565.5f, 400.5f), glm::vec2(850.5f, 480.5f)}) {
            const auto down = direction(onScene(), at);
            const auto seen = smooth({down.x, -down.y, down.z});
            for (const int channel : {0, 2})
                reads.push_back({std::string("mirror-") + "rgb"[channel], at, seen[channel] / seen.y, .02f, "floor", "mirror-g"});
        }
    }
    std::string describe() const {
        std::ostringstream text;
        text << std::setprecision(9) << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"patches":[],"refusals":[],"equal":[)";
        for (std::size_t i = 0; i < equal.size(); ++i)
            text << (i ? "," : "") << R"([")" << equal[i][0] << R"(",")" << equal[i][1] << R"(",)" << equal[i][2] << ']';
        text << R"(],"reads":[)";
        for (std::size_t i = 0; i < reads.size(); ++i) {
            const auto& r = reads[i];
            text << (i ? "," : "") << R"({"shot":")" << r.shot << R"(","at":[)" << r.at.x << ',' << r.at.y << R"(],"value":)" << r.value
                 << R"(,"tolerance":)" << r.tolerance << R"(,"note":")" << r.note << '"';
            if (!r.of.empty())
                text << R"(,"of":")" << r.of << '"';
            text << '}';
        }
        text << "]}";
        return text.str();
    }
};

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// Camera pass with the whole screen, half of it and none of it showing a 4096 x 2048 picture.
inline void cost(const std::filesystem::path& shaders) {
    render::MeshBuilder b;
    (void)b.mesh(b.geometry(render::plane(400, 200)), b.material({.name = "Wall", .base = {.5f, .5f, .5f, 1}, .roughness = .8f}),
                 glm::translate(glm::mat4(1), glm::vec3(0, -100, 0)));
    auto scene = b.finish();
    const auto picture = materials::makeSkyPicture(panorama(4096, cells));
    const auto light = materials::bakeEnvironment(1, 1, std::array{glm::vec3(.5f)}, 64, 64);
    const std::array heights{40.f, 0.f, -40.f}; // Of the camera. The wall ends at 0.
    for (const glm::uvec2 size : {glm::uvec2(1920, 1080), glm::uvec2(3840, 2160)}) {
        std::cout << size.x << " x " << size.y << ", camera pass, median and middle half, ms\n" << std::fixed << std::setprecision(3);
        for (const bool on : {false, true}) {
            gpu::Quality quality{.photometric = true, .environment = &light};
            quality.sky = on ? &picture : nullptr;
            quality.benchmark = true;
            gpu::Pipeline pipeline(scene, {.width = size.x, .height = size.y, .shaderDirectory = shaders, .repeatable = true}, quality);
            const gpu::Effects fx{.extent = 12, .indirect = 0, .reflections = 0, .samples = 1};
            for (std::size_t i = 0; i < heights.size(); ++i) {
                render::ViewInput view{.camera = {{0, heights[i], 12}, {0, 0, -1}, .8f, 16.f / 9, .1f, 400},
                                       .width = size.x, .height = size.y, .sampling = render::Sampling::temporal};
                std::vector<double> times;
                for (int frame = 0; frame < 400; ++frame) {
                    view.time += 1.f / 60;
                    pipeline.draw(view, gpu::Lighting{}, fx);
                    pipeline.benchmarkWait();
                    if (frame >= 100)
                        times.push_back(pipeline.benchmarkSample().sceneMs);
                }
                std::ranges::sort(times);
                std::cout << (on ? "  picture, " : "  one colour, ") << std::array{"all sky", "half", "no sky"}[i] << "  "
                          << times[times.size() / 2] << "  " << times[times.size() / 4] << " to " << times[times.size() * 3 / 4] << '\n';
            }
        }
    }
}
#endif
} // namespace skycheck
