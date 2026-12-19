// SPDX-License-Identifier: MIT
// GPU check for host surface shaders and HUD text. Draws fixed frames that check.mjs
// compares. A dissolved object must leave the same image as a hidden one.
#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/text/hud.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace {
using namespace engine;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;
// In draw order. Names become file names.
constexpr std::array frames{"whole", "half", "gone",  "hidden", "stock",    "toon",
                            "text",  "late", "flood", "after",  "feed",  "device"};
enum Frame { whole, half, gone, hidden, stock, toon, withText, late, flood, after, feed, forward };

std::vector<std::byte> read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    const std::vector<char> raw(std::istreambuf_iterator<char>(in), {});
    const auto bytes = std::as_bytes(std::span(raw));
    return {bytes.begin(), bytes.end()};
}
render::Scene makeScene(int& ball, int& knot) {
    render::MeshBuilder b;
    auto floor = b.material({.name = "Floor", .base = {.5f, .5f, .52f, 1}, .roughness = .9f});
    auto red = b.material({.name = "Ball", .base = {.75f, .16f, .1f, 1}, .roughness = .5f});
    auto blue = b.material({.name = "Knot", .base = {.1f, .35f, .7f, 1}, .roughness = .4f});
    const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
    b.mesh(b.geometry(render::plane(12, 12)), floor, glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
    ball = int(b.mesh(b.geometry(render::sphere(.8f, 48, 24)), red, at({-1.1f, .9f, 0})).index());
    knot = int(b.mesh(b.geometry(render::torus(.6f, .25f)), blue, at({1.2f, .9f, .2f})).index());
    return b.finish();
}
render::ViewInput camera() {
    const glm::vec3 eye(0, 2.6f, 5.4f);
    return {.camera = {eye, glm::normalize(glm::vec3(0, .6f, 0) - eye), .8f, float(width) / height, .1f, 40},
            .width = width, .height = height, .sampling = render::Sampling::single, .jitter = false};
}

struct Check {
    int ball = 0, knot = 0;
    render::Scene scene = makeScene(ball, knot);
    bool pages;
    text::Fonts fonts{512};
    text::Fonts::Id font{};
    gpu::Hud hud;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<gpu::Device> device;
    std::unique_ptr<render::Renderer<>> renderer;
    gpu::Config config;

    Check(const fs::path& root, bool pages, bool debug) : pages(pages) {
        config = {.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view"};
        config.debug = debug;
        font = fonts.add(read(root / "fonts/NotoSans.ttf"));
        fonts.fallback(font, fonts.add(read(root / "fonts/NotoSansCJK-sample.ttf")));
        gpu::Quality quality{.photometric = true, .shadowPages = pages ? 24u : 0u};
        quality.shaders = {"toon", "dissolve"};
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (pages) {
            // One spotlight from the side. Its cached pages must follow the parameters.
            const glm::vec3 from(-3, 4, 3);
            const render::lights::Light spot{.position = from, .range = 14, .intensity = glm::vec3(160),
                                             .direction = glm::normalize(glm::vec3(0, .4f, 0) - from),
                                             .outer = .7f, .inner = .5f};
            pipeline->setLights(std::span(&spot, 1));
            render::shadows::Options options;
            options.lights = {0};
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
    }
    void write(glm::vec2 at, float size) {
        // Opaque, so every presentation route must give the same text pixels.
        hud.rect({10, 10, 430, 300}, {.05f, .06f, .09f, 1});
        const text::Style style{.size = size};
        (void)text::draw(hud, fonts, font,
                         u8"Hello, world! AVATAR\nΓειά σου Κόσμε\nПривет, мир\n"
                         u8"こんにちは世界。\n你好世界\n안녕하세요 세계",
                         at, style, {1, .95f, .8f, 1});
        (void)text::draw(hud, fonts, font, u8"Centred words wrap here", {620, 30},
                         {.size = 22, .width = 160, .align = text::Align::center});
    }
    void draw(Frame frame) {
        auto& one = scene.materials[scene.draws[1].material];
        auto& two = scene.materials[scene.draws[2].material];
        one.shader = two.shader = -1;
        one.parameters = {0, 2.2f, 4, 0};
        two.parameters = {4, .6f, 0, 0};
        scene.nodes[std::size_t(ball)].visible = frame != hidden;
        if (frame == whole || frame == half || frame == gone) {
            one.shader = 1;
            one.parameters.x = frame == whole ? 0.f : frame == half ? .5f : 1.f;
        }
        if (frame == toon)
            one.shader = two.shader = 0;
        (void)fonts.beginFrame();
        hud.clear();
        if (frame >= feed)
            hud.target(0, {0, 0, width, height});
        if (frame >= withText)
            write({24, 20}, 26);
        if (frame == late) { // New glyphs while earlier ones are in use.
            (void)text::draw(hud, fonts, font, u8"0123456789 ΑΒΓΔ жщю", {24, 400}, {.size = 40});
        }
        if (frame == flood) { // More than the sheet holds. Later frames must recover.
            for (float size = 12; size < 90; size += 1.5f)
                (void)fonts.layout(font, u8"ABCDEFGHIJKLMNOPQRSTUVWXYZ", {.size = size});
        }
        if (frame == after) // Let the sheet settle before rebuilding the same words.
            for (int i = 0; i < 4; ++i)
                if (fonts.beginFrame()) {
                    hud.clear();
                    write({24, 20}, 26);
                }
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(pages ? .8f : 2.6f);
        light.ambient = glm::vec3(.35f);
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        const gpu::RenderTarget view{width, height};
        if (frame == forward) {
            pipeline.reset(); // One canvas, one owner.
            device = std::make_unique<gpu::Device>(scene, config);
            renderer = std::make_unique<render::Renderer<>>(scene);
            device->setTargets(std::span(&view, 1));
            device->renderTo(0, renderer->prepare(camera()), light);
            device->present(hud);
            return;
        }
        if (frame == feed) {
            pipeline->setHud({});
            pipeline->setTargets(std::span(&view, 1));
            pipeline->renderTo(0, camera(), light, effects);
            pipeline->present(hud);
            return;
        }
        pipeline->setHud(hud);
        pipeline->draw(camera(), light, effects);
    }
};

// Automatic exposure and HDR output. Emissive cards on black give exact scene
// luminance: L cd/m2 for an emissive of L. check.mjs --exposure compares the
// readings and captures with the CPU references in engine/device/output-tests.cpp.
struct ExposureCheck {
    enum Kind { card, spot, stepped, temporalAuto, temporalManual, temporalStep, temporalFresh, hdr };
    struct Step {
        const char* name;
        Kind kind;
        float level;  // Card luminance, or frames per second for stepped
        int frames;
    };
    static constexpr std::array steps{
        Step{"card-low", card, 1 / 64.f, 12},     Step{"card-mid", card, 1, 12},
        Step{"card-high", card, 64, 12},          Step{"spot", spot, 0, 12},
        Step{"spot-emitter", spot, 1, 12},        Step{"step-30", stepped, 30, 70},
        Step{"step-60", stepped, 60, 130},        Step{"temporal-auto", temporalAuto, 0, 90},
        Step{"temporal-manual", temporalManual, 0, 90}, Step{"temporal-stepped", temporalStep, 0, 210},
        Step{"temporal-fresh", temporalFresh, 0, 1},
        // Two and twenty frames after the scene turns 4 EV brighter, for viewing.
        Step{"adapt-flash", temporalStep, 0, 92}, Step{"adapt-tau", temporalStep, 0, 110},
        Step{"hdr-dark", hdr, .25f, 3},
        Step{"hdr-mid", hdr, 1, 3},               Step{"hdr-bright", hdr, 16, 3},
    };
    static constexpr int settle = 10; // Frames before a step's change.
    render::Scene scene;
    int cardNode = 0, spotNode = 0, emitterNode = 0, floorNode = 0, ballNode = 0, knotNode = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Hud panel; // Drawn at paper white over HDR frames.
    float lastGain = 1;
    unsigned linearFrames = 0; // Mirrors the frame numbers readings carry.

    explicit ExposureCheck(const fs::path& root, bool debug) {
        render::MeshBuilder b;
        const auto glow = [&](const char* name, glm::vec3 emissive) {
            return b.material({.name = name, .base = {0, 0, 0, 1}, .emissive = emissive, .roughness = 1});
        };
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        cardNode = int(b.mesh(b.geometry(render::plane(12, 12)), glow("Card", glm::vec3(1)), at({0, 0, 0})).index());
        spotNode = int(b.mesh(b.geometry(render::plane(1.26f, 1.26f)), glow("Spot", glm::vec3(1)), at({-1, 0, .02f})).index());
        emitterNode = int(b.mesh(b.geometry(render::plane(.3f, .3f)), glow("Emitter", glm::vec3(16384)), at({2, 1, .04f})).index());
        floorNode = int(b.mesh(b.geometry(render::plane(12, 12)), glow("Floor", glm::vec3(.5f)),
                               glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0})).index());
        ballNode = int(b.mesh(b.geometry(render::sphere(.8f, 48, 24)), glow("Ball", {2, .3f, .2f}), at({-1.1f, .9f, 0})).index());
        knotNode = int(b.mesh(b.geometry(render::torus(.6f, .25f)), glow("Knot", {.2f, .5f, 2}), at({1.2f, .9f, .2f})).index());
        scene = b.finish();
        gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view"};
        config.debug = debug;
        config.offscreenClear = {0, 0, 0, 1};
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, gpu::Quality{.photometric = true, .outputPass = true});
    }
    render::Material& material(int node) { return scene.materials[scene.draws[std::size_t(node)].material]; }
    void show(std::initializer_list<int> nodes) {
        for (auto& n : scene.nodes)
            n.visible = false;
        for (const int n : nodes)
            scene.nodes[std::size_t(n)].visible = true;
    }
    // Draw frame i of a step. Returns the newest reading as JSON.
    std::string draw(const Step& step, int i) {
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.ambient = glm::vec3(0);
        light.radiance = glm::vec3(0);
        light.exposure = 1;
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
        auto view = camera();
        const glm::vec3 eye(0, 0, 5);
        view.camera = {eye, {0, 0, -1}, .8f, float(width) / height, .1f, 40};
        view.cut = i == 0;
        bool hdrOutput = false;
        switch (step.kind) {
        case card:
            show({cardNode});
            material(cardNode).emissive = glm::vec3(step.level);
            break;
        case spot:
            show(step.level > 0 ? std::initializer_list<int>{spotNode, emitterNode} : std::initializer_list<int>{spotNode});
            break;
        case stepped:
            show({cardNode});
            material(cardNode).emissive = glm::vec3(i < settle ? 1.f : 16.f);
            effects.exposure.seconds = 1 / step.level;
            break;
        case temporalAuto:
        case temporalManual:
        case temporalStep:
        case temporalFresh: {
            show({floorNode, ballNode, knotNode});
            view = camera();
            view.cut = i == 0;
            effects.feedback = .9f;
            const float scale = step.kind == temporalStep && i >= 90 ? 16.f : 1.f;
            const float boost = step.kind == temporalFresh ? 16.f : scale;
            material(floorNode).emissive = glm::vec3(.5f) * boost;
            material(ballNode).emissive = glm::vec3(2, .3f, .2f) * boost;
            material(knotNode).emissive = glm::vec3(.2f, .5f, 2) * boost;
            if (step.kind == temporalManual || step.kind == temporalFresh) {
                effects.exposure.mode = gpu::ExposureMode::manual;
                light.exposure = lastGain;
            }
            break;
        }
        case hdr:
            show({cardNode});
            material(cardNode).emissive = glm::vec3(step.level);
            effects.exposure.mode = gpu::ExposureMode::manual;
            hdrOutput = true;
            if (i == 0)
                pipeline->setOutput({.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 1000});
            panel.clear();
            panel.rect({20, 20, 120, 80}, {.2f, .6f, .9f, 1});
            pipeline->setHud(panel);
            break;
        }
        if (effects.exposure.mode == gpu::ExposureMode::automatic || hdrOutput)
            ++linearFrames;
        pipeline->draw(view, light, effects);
        return reading();
    }
    std::string reading() {
        const auto r = pipeline->exposure();
        if (!r)
            return "null";
        if (r->gain > 0)
            lastGain = r->gain;
        char text[160];
        std::snprintf(text, sizeof(text), R"({"frame":%u,"ev100":%.6f,"gain":%.8g,"metered":%.6f})", r->frame,
                      r->ev100, r->gain, r->metered);
        return text;
    }
    std::string output() const {
        const auto o = pipeline->output();
        char text[400];
        std::snprintf(text, sizeof(text),
                      R"({"hdr":%s,"format":"%s","paperWhite":%g,"peak":%g,"displayPeak":%g,"reason":"%s","linearFrames":%u})",
                      o.hdr ? "true" : "false", o.format.c_str(), o.paperWhite, o.peak, o.displayPeak,
                      o.reason.c_str(), linearFrames);
        return text;
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
// One exposure frame per call so mapAsync readings arrive between frames.
extern "C" EMSCRIPTEN_KEEPALIVE const char* exposureFrame(int step, int frame) {
    static std::unique_ptr<ExposureCheck> check;
    static std::string result;
    try {
        if (!check)
            check = std::make_unique<ExposureCheck>("/", false);
        if (step < 0) { // Poll after a step without drawing.
            result = R"({"reading":)" + check->reading() + R"(,"output":)" + check->output() + "}";
            return result.c_str();
        }
        result = R"({"reading":)" + check->draw(ExposureCheck::steps.at(std::size_t(step)), frame) + "}";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = "";
    }
    return result.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE int exposureSteps() {
    return int(ExposureCheck::steps.size());
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* exposureStepName(int step) {
    return ExposureCheck::steps.at(std::size_t(step)).name;
}
extern "C" EMSCRIPTEN_KEEPALIVE int exposureStepFrames(int step) {
    return ExposureCheck::steps.at(std::size_t(step)).frames;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawFrame(int pages, int frame) try {
    static Check check("/", pages != 0, false);
    check.draw(Frame(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
#else
int exposureMain(const fs::path& root, const fs::path& out, bool debug) {
    ExposureCheck check(root, debug);
    std::cout << "exposure " << check.pipeline->adapter() << '\n';
    std::ofstream json(out / "exposure.json");
    json << "{\"steps\":[";
    for (std::size_t s = 0; s < ExposureCheck::steps.size(); ++s) {
        const auto& step = ExposureCheck::steps[s];
        json << (s ? "," : "") << "\n{\"name\":\"" << step.name << "\",\"readings\":[";
        for (int i = 0; i < step.frames; ++i)
            json << (i ? "," : "") << check.draw(step, i);
        const auto file = out / (std::string(step.name) + ".png");
        check.pipeline->capture(file); // Waits for the frame, so the reading below is the last one.
        if (step.kind == ExposureCheck::hdr)
            check.pipeline->capture(out / (std::string(step.name) + ".pfm"));
        json << "],\"final\":" << check.reading() << ",\"output\":" << check.output() << "}";
    }
    json << "]}\n";
    return json ? 0 : 1;
}

int main(int argc, char** argv) try {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::ranges::find(args, "--debug") != args.end();
    const bool exposure = std::ranges::find(args, "--exposure") != args.end();
    if (args.empty() || args.size() != 1u + debug + exposure)
        throw std::invalid_argument("Usage: kit-check <new directory> [--exposure] [--debug]");
    const fs::path out(argv[1]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    if (exposure)
        return exposureMain(fs::absolute(argv[0]).parent_path(), out, debug);
    for (bool pages : {false, true}) {
        Check check(fs::absolute(argv[0]).parent_path(), pages, debug);
        std::cout << (pages ? "shadow pages " : "sun map ") << check.pipeline->adapter() << '\n';
        for (std::size_t i = 0; i < frames.size(); ++i) {
            check.draw(Frame(i));
            const auto file = out / ((pages ? "pages-" : "sun-") + std::string(frames[i]) + ".png");
            check.pipeline ? check.pipeline->capture(file) : check.device->capture(file);
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
