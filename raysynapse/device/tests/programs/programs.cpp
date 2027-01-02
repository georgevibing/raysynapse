// SPDX-License-Identifier: MIT
// Plays with the staged programs of the library: the game's own programs in place of the stock ones, a program that is
// missing or damaged, and one that changes during play. check.mjs compares the pictures on every API.
//   raysynapse-program-tests <copy of the staged shaders> <new folder> [control]
// The control leaves the files alone, so that nothing is refused and nothing changes.
#include "../pictures/test-scene.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

const gpu::Lighting light{.clear = {.025f, .05f, .08f, 1}, .ambient = glm::vec3(.08f), .direction = {1, 0, 1}, .radiance = glm::vec3(3)};
#ifdef __EMSCRIPTEN__
constexpr const char* extension = ".wgsl";
#elif defined(RAYSYNAPSE_VULKAN)
constexpr const char* extension = ".spv";
#else
constexpr const char* extension = ".dxil";
#endif

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + file.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void write(const fs::path& file, const std::string& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out.write(bytes.data(), std::streamsize(bytes.size())))
        throw std::runtime_error("Cannot write " + file.string());
}

struct Game {
    explicit Game(const gpu::Config& config, std::vector<std::string> shaders = {}) : scene(gpu::test::receiverAndBlocker()), view(gpu::test::camera(config)) {
        gpu::Quality quality{.shadowResolution = 256, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false};
        const gpu::ResolveProgram own{};
        if (!shaders.empty())
            quality.resolve = &own;
        quality.shaders = std::move(shaders);
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
    }
    void draw() {
        scene.materials[1].shader = shader;
        gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
        effects.resolve.enabled = resolve;
        if (resolve)
            effects.resolve.parameters[0].x = .75f;
        pipeline->draw(view, light, effects);
    }
    // Walks past the bar, up to the last frame, which the caller draws. In the middle the resolve of the game is on for
    // three frames, or the history is cut in the same places.
    void walk(bool own, bool cut) {
        constexpr int frames = 12, on = 5, off = 8;
        view.sampling = render::Sampling::temporal;
        for (int i = 0; i < frames; ++i) {
            view.camera.eye.x = .01f * float(i);
            view.cut = i == 0 || (cut && (i == on || i == off));
            resolve = own && i >= on && i < off;
            if (i + 1 < frames)
                draw();
        }
    }
    render::Scene scene;
    render::ViewInput view;
    std::unique_ptr<gpu::Pipeline> pipeline;
    int shader = -1;
    bool resolve = false;
};

struct Play {
    gpu::Config config;
    bool control = false;
    std::unique_ptr<Game> game, old;
    std::vector<std::pair<fs::path, std::string>> kept; // Files that a step changed, with what was in them.
    std::string said;

    const std::string stock = "physical-scene-ps", tint = "tests_tint", other = "tests_other", bend = "tests_bend";

    fs::path file(const std::string& name) const { return config.shaderDirectory / (name + extension); }
    void change(const fs::path& at, const std::string* bytes) {
        kept.emplace_back(at, read(at));
        if (control)
            return;
        if (bytes)
            write(at, *bytes);
        else
            fs::remove(at);
    }
    void restore() {
        for (const auto& [at, bytes] : kept)
            write(at, bytes);
        kept.clear();
    }
    void begin(std::vector<std::string> shaders = {}) {
        game.reset();
        game = std::make_unique<Game>(config, std::move(shaders));
    }
    // Draws the first frame of a step. The caller repeats `again` while programs compile.
    void step(const std::string& name) {
        if (name == "stock") {
            begin();
        } else if (name == "hosted") {
            begin({tint, bend});
        } else if (name == "surface") {
            game->shader = 0;
        } else if (name == "vertex") {
            game->shader = 1;
        } else if (name == "resolve") {
            game->shader = -1, game->resolve = true;
        } else if (name == "returned") {
            game->resolve = false;
        } else if (name == "toggled") {
            game->walk(true, false);
        } else if (name == "cut" || name == "kept") {
            game->walk(false, name == "cut");
        } else if (name == "missing") {
            change(file(stock), nullptr);
            begin();
        } else if (name == "damaged") {
            auto bytes = read(file(stock));
            bytes.resize(bytes.size() / 2 | 1);
            change(file(stock), &bytes);
            begin();
        } else if (name == "restored" || name == "repaired") {
            restore();
            begin();
        } else if (name == "direct") { // What the exchanged programs have to show.
            begin({other, bend});
            game->shader = 0;
        } else if (name == "before") {
            begin({tint, bend});
            game->shader = 0;
        } else if (name == "during") { // The files change while the application runs.
            std::vector<fs::path> files;
            for (const auto& entry : fs::directory_iterator(config.shaderDirectory))
                if (entry.path().filename().string().contains("material-" + other + "-"))
                    files.push_back(entry.path());
            if (files.empty())
                throw std::runtime_error("No program to exchange");
            for (const auto& entry : files) {
                const auto bytes = read(entry);
                auto target = entry.filename().string();
                target.replace(target.find(other), other.size(), tint);
                change(config.shaderDirectory / target, &bytes);
            }
            said = std::to_string(files.size()) + " files";
        } else if (name == "swapped" || name == "back") {
            if (name == "back")
                restore();
            old = std::move(game); // Holds what it draws until the next game has its programs.
            begin({tint, bend});
            game->shader = 0;
        } else {
            throw std::invalid_argument("Unknown step " + name);
        }
        game->draw();
        old.reset();
    }
};
constexpr const char* steps[]{"stock",   "hosted",  "surface",  "vertex",  "resolve",  "returned", "toggled", "cut",  "kept",
                              "missing", "restored", "damaged", "repaired", "direct", "before",   "during",  "swapped", "back"};
bool refuses(std::string_view step) { return step == "missing" || step == "damaged"; }
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Play> play;
std::string answer;
int run(const auto& action) {
    try {
        action();
        answer = play->said;
        return 1;
    } catch (const std::exception& error) {
        answer = error.what();
        return 0;
    }
}
} // namespace
extern "C" {
// 1 when the frame was drawn. Otherwise programSaid() has the reason.
EMSCRIPTEN_KEEPALIVE int programStep(const char* step, int control) {
    return run([&] {
        if (!play) {
            play = std::make_unique<Play>();
            play->config = {.width = 288, .height = 192, .shaderDirectory = "/shaders"};
        }
        play->control = control != 0;
        play->said.clear();
        play->step(step);
    });
}
EMSCRIPTEN_KEEPALIVE int programAgain() {
    return run([] { play->game->draw(); });
}
EMSCRIPTEN_KEEPALIVE int programsCompiling() { return play && play->game ? int(play->game->pipeline->compiling()) : 0; }
EMSCRIPTEN_KEEPALIVE const char* programSaid() { return answer.c_str(); }
}
int main() {}
#else
int main(int argc, char** argv) try {
    const bool control = argc == 4 && std::string_view(argv[3]) == "control";
    if (argc != 3 && !control)
        throw std::invalid_argument("Supply a copy of the staged shaders, a new folder and optionally `control`");
    const fs::path output = argv[2];
    if (!fs::create_directories(output))
        throw std::invalid_argument("Choose a new folder");
    Play play{.config = {.width = 288, .height = 192, .shaderDirectory = argv[1]}, .control = control};
    bool first = true;
    for (const std::string name : steps) {
        std::string error;
        play.said.clear();
        try {
            play.step(name);
        } catch (const std::exception& reason) {
            error = reason.what();
            if (!refuses(name))
                throw;
        }
        if (std::exchange(first, false))
            std::printf("Adapter %s\n", play.game->pipeline->adapter().c_str());
        if (error.empty()) {
            play.game->pipeline->capture(output / (name + ".png"));
            std::printf("Drew %s%s%s\n", name.c_str(), play.said.empty() ? "" : " after exchanging ", play.said.c_str());
        } else {
            std::printf("Refused %s: %s\n", name.c_str(), error.c_str());
        }
        std::fflush(stdout);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Program test failed. %s\n", error.what());
    return 1;
}
#endif
