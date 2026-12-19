// SPDX-License-Identifier: MIT
// GPU check for host surface shaders and HUD text. Draws fixed frames that check.mjs
// compares. A dissolved object must leave the same image as a hidden one.
#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/text/hud.hpp>

#include "cost.hpp"
#include "vertex.hpp"

#include <array>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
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
        quality.shaders = {"toon", "dissolve", "wave"}; // The wave moves vertices but is never selected here.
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
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE int drawFrame(int pages, int frame) try {
    static Check check("/", pages != 0, false);
    check.draw(Frame(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// One vertex mode per page load. The log holds the analytic shapes of the frames drawn so far.
std::unique_ptr<vertex::Check> moving;
std::string movingLog;
extern "C" EMSCRIPTEN_KEEPALIVE int drawVertex(int mode, int frame) try {
    if (!moving)
        moving = std::make_unique<vertex::Check>(
            gpu::Config{.width = width, .height = height, .shaderDirectory = "/shaders", .canvas = "#view"}, mode);
    moving->draw(unsigned(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* vertexLog() {
    movingLog = moving ? moving->log.str() : std::string();
    return movingLog.c_str();
}
#else
int main(int argc, char** argv) try {
#ifdef ENGINE_STUDIO_BENCHMARK
    if (argc == 2 && std::string_view(argv[1]) == "--cost") {
        vertex::cost(fs::absolute(argv[0]).parent_path() / "shaders");
        return 0;
    }
#endif
    const bool debug = argc == 3 && std::string_view(argv[2]) == "--debug";
    if (argc != 2 && !debug)
        throw std::invalid_argument("Usage: kit-check <new directory> [--debug]");
    const fs::path out(argv[1]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    for (bool pages : {false, true}) {
        Check check(fs::absolute(argv[0]).parent_path(), pages, debug);
        std::cout << (pages ? "shadow pages " : "sun map ") << check.pipeline->adapter() << '\n';
        for (std::size_t i = 0; i < frames.size(); ++i) {
            check.draw(Frame(i));
            const auto file = out / ((pages ? "pages-" : "sun-") + std::string(frames[i]) + ".png");
            check.pipeline ? check.pipeline->capture(file) : check.device->capture(file);
        }
    }
    std::ofstream shapes(out / "vertex.jsonl");
    for (int mode = 0; mode < int(vertex::modes.size()); ++mode) {
        const auto root = fs::absolute(argv[0]).parent_path();
        vertex::Check check({.width = width, .height = height, .shaderDirectory = root / "shaders", .debug = debug},
                            mode);
        std::cout << "vertex " << vertex::modes[std::size_t(mode)] << ' ' << check.pipeline->adapter() << '\n';
        const auto count = mode == 3 ? vertex::skinFrames.size() : vertex::frames.size();
        for (std::size_t i = 0; i < count; ++i) {
            check.draw(unsigned(i));
            const std::string name = mode == 3 ? vertex::skinFrames[i] : vertex::frames[i];
            check.pipeline->capture(out / ("vertex-" + std::string(vertex::modes[std::size_t(mode)]) + "-" + name + ".png"));
        }
        shapes << check.log.str();
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
