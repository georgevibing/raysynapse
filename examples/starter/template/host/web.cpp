// Entry points for the browser, called by web/host.js. The game is in main.cpp.
#include "game.hpp"
#include "input.hpp"
#include "keep.hpp"
#include "live.hpp"
#include "record.hpp"
#include "resolution.hpp"
#include "state.hpp"
#include "upscaling.hpp"
#include <raysynapse/render/console.hpp>
#ifdef RS_TIER_REPLAY
#include <tier-replay.hpp>
#endif

#include <algorithm>
#include <cstdlib>
#include <emscripten/emscripten.h>
#include <exception>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace {
std::optional<host::Listener> listener;
std::unique_ptr<host::Game> game; // Declared after the listener, so it is destroyed first.
std::optional<host::Recording> recording; // For ./dev measure.
std::string message, failurePhase;
std::string stateJson, textureJson, inputJson;
unsigned taps = 0, frameCount = 0, lastWidth = 0, lastHeight = 0;
double elapsedSeconds = 0;
const host::Step& stepAt(unsigned step) { return host::steps[std::min<std::size_t>(step, std::size(host::steps) - 1)]; }
host::Live live; // Inactive until ./dev's page script calls liveGame.

template <class Body> int guarded(const char* phase, Body&& body) {
    try {
        failurePhase = phase;
        body();
        return 1;
    } catch (const std::exception& error) {
        message = error.what();
    } catch (...) {
        message = "Unknown failure";
    }
    host::detail::running = nullptr;
    game.reset();
    return 0;
}
} // namespace

extern "C" {
// The table of quality steps in resolution.hpp, as JSON. Ready before startGame. scene is in percent of each side.
EMSCRIPTEN_KEEPALIVE const char* qualitySteps() {
    static std::string text;
    text = "[";
    for (const auto& step : host::steps)
        text += std::string(text.size() > 1 ? "," : "") + "{\"preset\":\"" + host::presetName(step.preset) +
                "\",\"scene\":" + std::to_string(host::percent(step.scene)) + ",\"picture\":" + std::to_string(step.picture) +
                ",\"rate\":" + std::to_string(step.rate) + ",\"work\":" + std::to_string(step.work) + "}";
    text += "]";
    return text.c_str();
}
// Most pixels of the picture. Ready before startGame.
EMSCRIPTEN_KEEPALIVE double pictureLimit() {
    return host::mostPixels(std::nullopt);
}
// step is a row of that table. forceUncompressed != 0 forces RGBA8 fallback. quiet != 0 plays no sound.
EMSCRIPTEN_KEEPALIVE int startGame(unsigned width, unsigned height, unsigned step, int forceUncompressed, int quiet) {
    return guarded("createGame", [&] {
        raysynapse::gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders"};
        config.canvas = "#view";
        config.forceUncompressedTextures = forceUncompressed != 0;
        host::preset = stepAt(step).preset;
        host::sceneScale = stepAt(step).scene;
        host::quiet = quiet != 0;
        if (std::ifstream locFile("/locale.txt"); locFile) {
            std::string tag;
            if (std::getline(locFile, tag) && !tag.empty())
                host::locale = tag;
        }
        frameCount = 0;
        elapsedSeconds = 0;
        lastWidth = width;
        lastHeight = height;
        stateJson.clear();
        host::detail::running = nullptr;
        game.reset();
        listener.reset();
        // An automated run replays its script instead of reading devices.
        listener.emplace(host::quiet ? std::nullopt : std::optional(raysynapse::input::Window{.canvas = "#view"}));
        game = host::createGame(config, "/content");
        host::detail::running = game.get();
    });
}
EMSCRIPTEN_KEEPALIVE const char* gameTextureStats() {
    if (!game)
        return "{}";
    const auto stats = game->renderer().textureStats();
    const auto uploaded = stats.uploadedFormats();
    const auto preferred = raysynapse::render::formatName(stats.preferredFormat);
    textureJson = "{\"uploaded\":\"" + uploaded + "\",\"preferred\":\"" + preferred +
                  "\",\"format\":\"" + uploaded + "\",\"summary\":\"" + raysynapse::render::compressionSummary(stats.support) +
                  "\",\"fallbackReason\":\"" + stats.fallbackReason +
                  "\",\"forcedUncompressed\":" + (stats.support.forceUncompressed ? "true" : "false") +
                  ",\"bc\":" + (stats.support.bc ? "true" : "false") +
                  ",\"astc\":" + (stats.support.astc ? "true" : "false") +
                  ",\"etc2\":" + (stats.support.etc2 ? "true" : "false") +
                  ",\"gpuBytes\":" + std::to_string(stats.gpuBytes) +
                  ",\"sourceBytes\":" + std::to_string(stats.sourceBytes) +
                  ",\"count\":" + std::to_string(stats.count) +
                  ",\"compressedCount\":" + std::to_string(stats.compressedCount) +
                  ",\"transcodedCount\":" + std::to_string(stats.transcodedCount) + "}";
    return textureJson.c_str();
}
// Number of programs that the browser is still compiling. The page starts to draw at zero.
EMSCRIPTEN_KEEPALIVE unsigned preparingGame() {
    return game ? game->renderer().compiling() : 0;
}
// True while the clouds of an open sky are still being generated. The page keeps its cover until then.
EMSCRIPTEN_KEEPALIVE int cloudsComing() {
    return game && game->renderer().openSkyState().cloudsComing;
}
// Applies a row of the table of quality steps. A game that refuses its preset keeps the one it had.
EMSCRIPTEN_KEEPALIVE int chooseQuality(unsigned step) {
    return guarded("Game::choose", [&] { host::apply(*game, stepAt(step)); });
}
// The preset that the game draws.
EMSCRIPTEN_KEEPALIVE const char* activePreset() {
    return host::presetName(host::preset);
}
// 0 where the renderer has no temporal scale. The picture then gets smaller instead of the scene.
EMSCRIPTEN_KEEPALIVE int scalesScene() {
    return game && game->renderer().viewProfile().temporalScale != host::Scale::off;
}
// 1 while an upscaler draws. Automatic quality then has no use for a smaller scene.
EMSCRIPTEN_KEEPALIVE int upscales() {
    return game && host::upscales(game->renderer());
}
// A rejected request leaves the game and the last valid request unchanged.
EMSCRIPTEN_KEEPALIVE int chooseUpscale(unsigned mode, unsigned technique) {
    if (!game) return 0;
    try {
        game->renderer().setUpscale({raysynapse::gpu::UpscaleMode(mode), raysynapse::gpu::UpscaleTechnique(technique)});
        return 1;
    } catch (const std::exception& error) {
        message = error.what();
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE int upscaleMenu() {
#ifdef GAME_UPSCALING
    return 1;
#else
    return 0;
#endif
}
EMSCRIPTEN_KEEPALIVE const char* upscaleStatus() {
    static std::string text;
    text = game ? host::upscaling::summary(game->renderer().upscaleState()) : "Waiting for the first picture";
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE unsigned upscaleTechniques() {
    return game ? host::upscaling::techniqueMask(game->renderer().upscaleState().support) : 1;
}
EMSCRIPTEN_KEEPALIVE unsigned upscaleChoice(unsigned field) {
    const auto request = game ? game->renderer().upscaleState().requested : raysynapse::gpu::Upscale{};
    return field ? unsigned(request.technique) : unsigned(request.mode);
}
EMSCRIPTEN_KEEPALIVE int stepGame(float seconds, unsigned width, unsigned height) {
    return guarded("Game::update", [&] {
        (void)live.poll(*game);
        const auto& input = listener->read();
        if (listener->escaped() || listener->asked())
            (void)game->escape();
        for (const auto& event : host::devices->events())
            taps += event.control.kind == raysynapse::input::Kind::touch && event.value.x == 1 &&
                    event.control.code <= unsigned(raysynapse::input::Touch::button8);
        game->update(input, seconds);
        failurePhase = "Game::draw";
        game->draw(width, height);
        ++frameCount;
        elapsedSeconds += double(seconds);
        lastWidth = width;
        lastHeight = height;
        live.drawn();
        host::keepSettings();
    });
}
// ./dev serves a page script that writes commands into /live and calls these. See live.hpp.
EMSCRIPTEN_KEEPALIVE void liveGame() {
    live = host::Live("/live/commands.txt");
}
EMSCRIPTEN_KEEPALIVE void restoreGame() {
    if (game)
        game->restore(host::Live::saved("/live/state.txt"));
}
// The same frames as --smoke on Windows.
EMSCRIPTEN_KEEPALIVE int scriptedGame(unsigned frame, unsigned width, unsigned height) {
    return guarded("Game::update", [&] {
        if (recording)
            recording->frame();
#ifdef RS_TIER_REPLAY
        host::tierReplay(*game, frame, width, height);
#else
        game->update(listener->play(game->script(frame), 1.f / 60), 1.f / 60);
        failurePhase = "Game::draw";
        game->draw(width, height);
#endif
        frameCount = frame + 1;
        elapsedSeconds = double(frameCount) / 60.0;
        lastWidth = width;
        lastHeight = height;
    });
}
// Deterministic frame driven by ./dev shot (overrides Game::script).
EMSCRIPTEN_KEEPALIVE int stepScriptGame(float seconds, unsigned width, unsigned height, unsigned held, unsigned edges,
                                        float lookX, float lookY, int wantState, int film) {
    return guarded("Game::update", [&] {
        if (recording)
            recording->frame();
        game->observeState(wantState != 0);
        game->update(listener->play({held, edges, {lookX, lookY}}, seconds), seconds);
        failurePhase = "Game::draw";
        game->draw(width, height);
        if (film)
            host::settle(*game, {held, edges, {lookX, lookY}}, width, height);
        game->observeState(false);
        ++frameCount;
        elapsedSeconds += double(seconds);
        lastWidth = width;
        lastHeight = height;
    });
}
// Input of the last frame, for window.game.input. held has one bit for each host::Key.
EMSCRIPTEN_KEEPALIVE const char* inputGame() {
    if (!listener)
        return "{}";
    const auto& input = listener->last();
    const auto move = input.move();
    inputJson = "{\"held\":" + std::to_string(input.held) + ",\"edges\":" + std::to_string(input.edges) + ",\"move\":[" +
                std::to_string(move.x) + "," + std::to_string(move.y) + "],\"look\":[" + std::to_string(input.look.x) + "," +
                std::to_string(input.look.y) + "],\"taps\":" + std::to_string(taps) + ",\"devices\":[";
    for (const auto& device : host::devices->list()) {
        inputJson += inputJson.back() == '[' ? "" : ",";
        host::appendJsonString(inputJson, device.name);
    }
    inputJson += "]}";
    return inputJson.c_str();
}
EMSCRIPTEN_KEEPALIVE void observeGameState(int enabled) {
    if (game)
        game->observeState(enabled != 0);
}
EMSCRIPTEN_KEEPALIVE const char* stateGame() {
    if (!game)
        return "{}";
    stateJson = host::serializeStateJson(*game, frameCount, elapsedSeconds, lastWidth, lastHeight);
    return stateJson.c_str();
}
// Runs the line in /console.txt in the console that the game started. Returns JSON.
EMSCRIPTEN_KEEPALIVE const char* consoleGame() {
    static std::string answer;
    auto* const console = raysynapse::render::Console::active();
    if (!console)
        return "null";
    std::ifstream file("/console.txt");
    const std::string line(std::istreambuf_iterator<char>(file), {});
    answer.clear();
    host::appendJsonString(answer, console->run(line));
    return answer.c_str();
}
// Returns the lines of the game log as JSON.
EMSCRIPTEN_KEEPALIVE const char* logGame() {
    static std::string lines;
    const auto* const log = raysynapse::render::Log::active();
    lines = log ? log->json() : "null";
    return lines.c_str();
}
// Returns the data of the active profiler. kind is 0 for JSON, 1 for CSV with one row per frame and 2 for a Perfetto
// trace. Empty when no profiler runs.
EMSCRIPTEN_KEEPALIVE const char* profileGame(int kind) {
    static std::string text;
    const auto write = [&](const auto& from) { text = kind == 0 ? from.json() : kind == 1 ? from.csv() : from.trace(); };
    text.clear();
    if (recording)
        write(*recording);
    else if (const auto* const profiler = raysynapse::render::Profiler::active())
        write(*profiler);
    return text.c_str();
}
// Starts recording with the next scripted frame. After the last one, recordGame(0, 0) ends that frame.
EMSCRIPTEN_KEEPALIVE void recordGame(unsigned frames, unsigned warm) {
    if (frames)
        recording.emplace(frames, warm);
    else if (recording)
        recording->frame();
}
// Diagnostic information after a lost graphics device.
EMSCRIPTEN_KEEPALIVE const char* lostGame() {
    static std::string text;
    const auto lost = game ? game->renderer().lost() : std::nullopt;
    text = lost ? lost->json() : "null";
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* gameFailure() {
    return message.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* gameFailurePhase() {
    return failurePhase.c_str();
}
}
