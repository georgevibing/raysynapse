// Entry points for the browser. web/host.mjs calls them. Your game is in main.cpp.
#include "game.hpp"
#include "input.hpp"
#include "keep.hpp"
#include "live.hpp"
#include "record.hpp"
#include "state.hpp"
#include <engine/render/console.hpp>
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
std::unique_ptr<host::Game> game; // Goes before the listener.
std::optional<host::Recording> recording; // Of ./dev measure.
std::string message, failurePhase;
std::string stateJson, textureJson, inputJson;
unsigned taps = 0, frameCount = 0, lastWidth = 0, lastHeight = 0;
double elapsedSeconds = 0;
host::Live live; // Off until ./dev's page script calls liveGame.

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
// preset is 0, 1 or 2 for low, medium and high. forceUncompressed != 0 forces RGBA8 fallback. quiet != 0 plays no sound.
EMSCRIPTEN_KEEPALIVE int startGame(unsigned width, unsigned height, unsigned preset, int forceUncompressed, int quiet) {
    return guarded("createGame", [&] {
        engine::gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders"};
        config.canvas = "#view";
        config.forceUncompressedTextures = forceUncompressed != 0;
        host::preset = host::Preset(std::min(preset, 2u));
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
        // An automated run plays its own script in place of the player.
        listener.emplace(host::quiet ? std::nullopt : std::optional(engine::input::Window{.canvas = "#view"}));
        game = host::createGame(config, "/content");
        host::detail::running = game.get();
    });
}
EMSCRIPTEN_KEEPALIVE const char* gameTextureStats() {
    if (!game)
        return "{}";
    const auto stats = game->renderer().textureStats();
    const auto uploaded = stats.uploadedFormats();
    const auto preferred = engine::render::formatName(stats.preferredFormat);
    textureJson = "{\"uploaded\":\"" + uploaded + "\",\"preferred\":\"" + preferred +
                  "\",\"format\":\"" + uploaded + "\",\"summary\":\"" + engine::render::compressionSummary(stats.support) +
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
// Programs the browser is still compiling for the renderer. The page draws when this is zero.
EMSCRIPTEN_KEEPALIVE unsigned preparingGame() {
    return game ? game->renderer().compiling() : 0;
}
// The player picked another quality. The starter keeps the previous profile if selection fails.
EMSCRIPTEN_KEEPALIVE int chooseQuality(unsigned preset) {
    return guarded("Game::choose", [&] {
        host::preset = host::Preset(std::min(preset, 2u));
        game->choose();
    });
}
EMSCRIPTEN_KEEPALIVE int stepGame(float seconds, unsigned width, unsigned height) {
    return guarded("Game::update", [&] {
        (void)live.poll(*game);
        const auto& input = listener->read();
        if (listener->escaped() || listener->asked())
            (void)game->escape();
        for (const auto& event : host::devices->events())
            taps += event.control.kind == engine::input::Kind::touch && event.value.x == 1 &&
                    event.control.code <= unsigned(engine::input::Touch::button8);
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
// What the game heard in its last frame. held has a bit for each host::Key. For window.game.input.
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
// Runs the line in /console.txt in the console that the game has started. The answer is JSON.
EMSCRIPTEN_KEEPALIVE const char* consoleGame() {
    static std::string answer;
    auto* const console = engine::render::Console::active();
    if (!console)
        return "null";
    std::ifstream file("/console.txt");
    const std::string line(std::istreambuf_iterator<char>(file), {});
    answer.clear();
    host::appendJsonString(answer, console->run(line));
    return answer.c_str();
}
// The lines of the game's log as JSON.
EMSCRIPTEN_KEEPALIVE const char* logGame() {
    static std::string lines;
    const auto* const log = engine::render::Log::active();
    lines = log ? log->json() : "null";
    return lines.c_str();
}
// All that the game's profiler knows. kind is 0 for JSON, 1 for a table with a row for each frame and 2 for a
// trace that opens in Perfetto. Empty when none runs.
EMSCRIPTEN_KEEPALIVE const char* profileGame(int kind) {
    static std::string text;
    const auto write = [&](const auto& from) { text = kind == 0 ? from.json() : kind == 1 ? from.csv() : from.trace(); };
    text.clear();
    if (recording)
        write(*recording);
    else if (const auto* const profiler = engine::render::Profiler::active())
        write(*profiler);
    return text.c_str();
}
// Records from the next scripted frame on. After the last one, recordGame(0, 0) ends that frame.
EMSCRIPTEN_KEEPALIVE void recordGame(unsigned frames, unsigned warm) {
    if (frames)
        recording.emplace(frames, warm);
    else if (recording)
        recording->frame();
}
// What is known about the graphics card if it has stopped.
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
