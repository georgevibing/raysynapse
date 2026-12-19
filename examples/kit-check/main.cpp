// SPDX-License-Identifier: MIT
// GPU check for host surface shaders and HUD text. Draws fixed frames that check.mjs
// compares. A dissolved object must leave the same image as a hidden one.
#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/text/hud.hpp>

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

// The sun map, nested shadow pages or camera-fitted sun cascades.
enum class Sun { map, pages, cascades };
constexpr std::array suns{"sun", "pages", "cascades"};

struct Check {
    int ball = 0, knot = 0;
    render::Scene scene = makeScene(ball, knot);
    bool pages;
    Sun sun;
    text::Fonts fonts{512};
    text::Fonts::Id font{};
    gpu::Hud hud;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<gpu::Device> device;
    std::unique_ptr<render::Renderer<>> renderer;
    gpu::Config config;

    Check(const fs::path& root, Sun sun, bool debug) : pages(sun != Sun::map), sun(sun) {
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
            if (sun == Sun::cascades) {
                options.cascades = 3; // Fitted to the camera out to 30 m.
                options.sunDistance = 30;
            }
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

// Sun shadows out to 160 m in four cascades fitted to the camera. A 480 m ground holds four
// identical posts 2, 10, 40 and 120 m from the camera and a raised beam whose shadow runs
// across every cascade boundary. check.mjs measures the frames against the analytic shadows
// that describe() lists. The sun stands 35 degrees above the ground.
struct Reach {
    enum Set { coverage, motion };
    static constexpr std::array sets{"reach", "motion"};
    static constexpr glm::vec3 toSun{.52652f, .57358f, .62748f};
    static constexpr float distance = 160, height = 3, pitch = .17453f; // 10 degrees down.
    static constexpr unsigned cascades = 4, pageSize = 1024, steps = 120, settle = 30;
    static constexpr std::array<float, 4> post{2, 10, 40, 120}, bearing{35, -15, 8, -4}; // Metres, degrees.
    static constexpr glm::vec3 postSize{2, 10, 2}, beamCentre{85, 6.5f, 6}, beamSize{160, 1, 3};

    // 4K, so a pixel is finer than a texel of the cascade it is shaded with up to 120 m.
    static glm::uvec2 size(Set) { return {3840, 2160}; }
    static glm::vec3 postAt(unsigned i) {
        const float b = glm::radians(bearing[i]);
        return {post[i] * std::sin(b), 0, -post[i] * std::cos(b)};
    }
    // Yaw in radians from -z toward +x.
    static render::Perspective look(glm::vec3 eye, float yaw, float aspect, float down = pitch) {
        const glm::vec3 forward(std::sin(yaw) * std::cos(down), -std::sin(down), -std::cos(yaw) * std::cos(down));
        return {eye, forward, .9f, aspect, .1f, 500};
    }
    static std::vector<std::string> frames(Set set) {
        if (set == coverage)
            return {"reach", "reach-half", "reach-gone", "reach-hidden", "reach-ortho", "reach-feed", "reach-msaa"};
        std::vector<std::string> names;
        for (const char* kind : {"yaw", "dolly", "eye-yaw", "eye-dolly"})
            for (unsigned i = 0; i <= steps; ++i) {
                char name[16];
                std::snprintf(name, sizeof name, "%s-%03u", kind, i);
                names.emplace_back(name);
            }
        for (const char* name : {"seam", "seam-270", "seam-315", "seam-gone", "seam-hidden", "settled", "cut", "fresh"})
            names.emplace_back(name);
        return names;
    }
    // The camera of each frame. Coverage frames share one view except the parallel one.
    static render::Perspective camera(Set set, unsigned frame) {
        const auto s = size(set);
        const float aspect = float(s.x) / float(s.y);
        const glm::vec3 eye(0, height, 0);
        if (set == coverage) {
            if (frame != 4)
                return look(eye, 0, aspect);
            // Every post within the fitted distance along this view.
            const glm::vec3 from(-20, 50, -20);
            auto parallel = look(from, 0, aspect);
            parallel.forward = glm::normalize(glm::vec3(0, 0, -70) - from);
            parallel.nearClip = 1;
            parallel.farClip = 600;
            parallel.orthoHeight = 120;
            return parallel;
        }
        const auto name = frames(set)[frame];
        const float t = float(frame % (steps + 1)) / steps, toward = glm::radians(140.f);
        // Raised views from the shadowed side, looking down 35 degrees: turn 90 degrees from 30 m
        // up across the beam's shadow, then move 20 m at 8 m up toward the near posts.
        if (name.starts_with("yaw-"))
            return look({-10, 30, -30}, glm::radians(45.f + 90.f * t), aspect, glm::radians(35.f));
        if (name.starts_with("dolly-"))
            return look(glm::vec3(-20, 8, -31) + glm::vec3(std::sin(toward), 0, -std::cos(toward)) * (20.f * t), toward,
                        aspect, glm::radians(35.f));
        // A player's eye, 1.7 m up, beside the far end of the beam's shadow: turn 90 degrees
        // away from the sun across it, then walk 20 m along it.
        if (name.starts_with("eye-yaw-"))
            return look({170, 1.7f, -10}, glm::radians(225.f + 90.f * t), aspect);
        if (name.starts_with("eye-dolly-"))
            return look(glm::vec3(170 - 20 * t, 1.7f, -10), glm::radians(270.f), aspect);
        // Along the beam's shadow across the sun, and twice facing away from it.
        if (name == "seam-270")
            return look({165, height, -1.1f}, glm::radians(270.f), aspect);
        if (name == "seam-315")
            return look({163, height, 3}, glm::radians(315.f), aspect);
        if (name.starts_with("seam"))
            return look(eye, glm::radians(90.f), aspect);
        if (name == "settled")
            return look(eye, 0, aspect);
        return look({8, height, -25}, glm::radians(-15.f), aspect); // After the cut.
    }
    static std::string describe(Set set) {
        const auto vec = [](glm::vec3 v) {
            char text[96];
            std::snprintf(text, sizeof text, "[%.9g,%.9g,%.9g]", v.x, v.y, v.z);
            return std::string(text);
        };
        const auto s = size(set);
        std::string json = "{\"width\":" + std::to_string(s.x) + ",\"height\":" + std::to_string(s.y) +
                           ",\"toSun\":" + vec(glm::normalize(toSun)) + ",\"distance\":" + std::to_string(distance) +
                           ",\"cascades\":" + std::to_string(cascades) + ",\"split\":" +
                           std::to_string(render::shadows::Options{}.sunSplit) + ",\"interior\":" +
                           std::to_string(pageSize - 2 * render::shadows::GUARD) + ",\"boxes\":[";
        for (unsigned i = 0; i < post.size(); ++i)
            json += "{\"post\":" + std::to_string(i) + ",\"min\":" + vec(postAt(i) - postSize * glm::vec3(.5f, 0, .5f)) +
                    ",\"max\":" + vec(postAt(i) + postSize * glm::vec3(.5f, 1, .5f)) + "},";
        json += "{\"min\":" + vec(beamCentre - beamSize * .5f) + ",\"max\":" + vec(beamCentre + beamSize * .5f) + "}]";
        json += ",\"ground\":{\"min\":" + vec({-240, 0, -240}) + ",\"max\":" + vec({240, 0, 240}) + "}";
        json += ",\"frames\":[";
        const auto names = frames(set);
        for (unsigned i = 0; i < names.size(); ++i) {
            const auto c = camera(set, i);
            json += std::string(i ? "," : "") + "{\"name\":\"" + names[i] + "\",\"eye\":" + vec(c.eye) +
                    ",\"forward\":" + vec(c.forward) + ",\"fovY\":" + std::to_string(c.fovY) +
                    ",\"near\":" + std::to_string(c.nearClip) + ",\"far\":" + std::to_string(c.farClip) +
                    ",\"ortho\":" + std::to_string(c.orthoHeight) + "}";
        }
        return json + "]}";
    }

    Set set;
    render::Scene scene;
    std::vector<unsigned> posts; // Node indices of the posts and the beam, which share one material.
    gpu::Config config;
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned samples = 0;

    Reach(const fs::path& root, Set set, bool debug) : set(set) {
        render::MeshBuilder b;
        auto ground = b.material({.name = "Ground", .base = {.5f, .5f, .5f, 1}, .roughness = .9f});
        auto pillar = b.material({.name = "Post", .base = {.7f, .62f, .5f, 1}, .roughness = .7f});
        b.mesh(b.geometry(render::plane(480, 480)), ground, glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
        const auto shape = b.geometry(render::box(postSize.x, postSize.y, postSize.z));
        for (unsigned i = 0; i < post.size(); ++i)
            posts.push_back(b.mesh(shape, pillar, glm::translate(glm::mat4(1), postAt(i) + glm::vec3(0, postSize.y / 2, 0)))
                                .index());
        posts.push_back(
            b.mesh(b.geometry(render::box(beamSize.x, beamSize.y, beamSize.z)), pillar, glm::translate(glm::mat4(1), beamCentre))
                .index());
        scene = b.finish();
        const auto s = size(set);
        config = {.width = s.x, .height = s.y, .shaderDirectory = root / "shaders", .canvas = "#view"};
        config.debug = debug;
        make(1);
    }
    void make(unsigned sceneSamples) {
        if (samples == sceneSamples)
            return;
        pipeline.reset(); // One canvas, one owner.
        gpu::Quality quality{.sceneSamples = sceneSamples, .photometric = true, .shadowPages = cascades,
                             .pageSize = pageSize};
        quality.shaders = {"toon", "dissolve"};
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        pipeline->setSunCascades(cascades, distance);
        samples = sceneSamples;
    }
    void draw(unsigned frame) {
        const auto names = frames(set);
        const auto& name = names.at(frame);
        auto& material = scene.materials[scene.draws[1].material];
        material.shader = -1;
        material.parameters = {0, 1.5f, 0, 0};
        if (name == "reach-half" || name.ends_with("-gone")) {
            material.shader = 1;
            material.parameters.x = name == "reach-half" ? .5f : 1.f;
        }
        for (auto node : posts)
            scene.nodes[node].visible = !name.ends_with("-hidden");
        if (name == "fresh")
            samples = 0; // A new pipeline that has never seen another view.
        make(name == "reach-msaa" ? 4 : 1);
        gpu::Lighting light;
        light.direction = toSun;
        // A clear day: sky light a small share of the sun, so full shadow reads well below lit ground.
        light.radiance = glm::vec3(3);
        light.ambient = glm::vec3(.1f);
        gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        const auto s = size(set);
        const bool temporal = name == "settled" || name == "cut" || name == "fresh";
        render::ViewInput view{.camera = camera(set, frame), .width = s.x, .height = s.y,
                               .sampling = temporal ? render::Sampling::temporal : render::Sampling::single,
                               .jitter = false};
        if (temporal)
            effects.feedback = .9f;
        if (name == "reach-feed") {
            const gpu::RenderTarget target{s.x, s.y};
            gpu::Hud hud;
            hud.target(0, {0, 0, float(s.x), float(s.y)});
            pipeline->setTargets(std::span(&target, 1));
            pipeline->renderTo(0, view, light, effects);
            pipeline->present(hud);
            pipeline->setTargets({});
            return;
        }
        if (name == "settled")
            for (unsigned i = 1; i < settle; ++i)
                pipeline->draw(view, light, effects);
        view.cut = name == "cut";
        pipeline->draw(view, light, effects);
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE int drawFrame(int sun, int frame) try {
    static Check check("/", Sun(sun), false);
    check.draw(Frame(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// One reach pipeline per page: 0 is the coverage set and 1 the motion set, both 4K.
extern "C" EMSCRIPTEN_KEEPALIVE int drawReach(int set, int frame) try {
    static Reach reach("/", Reach::Set(set), false);
    reach.draw(unsigned(frame));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* reachFrames(int set) {
    static std::string json;
    json = Reach::describe(Reach::Set(set));
    return json.c_str();
}
#else
int main(int argc, char** argv) try {
    const bool debug = argc == 3 && std::string_view(argv[2]) == "--debug";
    if (argc != 2 && !debug)
        throw std::invalid_argument("Usage: kit-check <new directory> [--debug]");
    const fs::path out(argv[1]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    const auto root = fs::absolute(argv[0]).parent_path();
    for (auto sun : {Sun::map, Sun::pages, Sun::cascades}) {
        Check check(root, sun, debug);
        std::cout << suns[size_t(sun)] << ' ' << check.pipeline->adapter() << '\n';
        for (std::size_t i = 0; i < frames.size(); ++i) {
            check.draw(Frame(i));
            const auto file = out / (std::string(suns[size_t(sun)]) + "-" + frames[i] + ".png");
            check.pipeline ? check.pipeline->capture(file) : check.device->capture(file);
        }
    }
    // Fitted sun cascades over a long ground: coverage, then turning and moving, at 4K.
    for (auto set : {Reach::coverage, Reach::motion}) {
        std::ofstream(out / (std::string(Reach::sets[set]) + ".json")) << Reach::describe(set);
        Reach reach(root, set, debug);
        std::cout << "reach " << Reach::sets[set] << '\n';
        const auto names = Reach::frames(set);
        for (unsigned i = 0; i < names.size(); ++i) {
            reach.draw(i);
            reach.pipeline->capture(out / (names[i] + ".png"));
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
