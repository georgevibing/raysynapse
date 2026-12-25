// Entry points for the browser. web/host.mjs calls them. Your game is in main.cpp.
#include "game.hpp"
#include "live.hpp"
#include "state.hpp"
#ifdef RS_TIER_REPLAY
#include <tier-replay.hpp>
#endif

#include <algorithm>
#include <emscripten/emscripten.h>
#include <exception>
#include <fstream>
#include <string>

namespace {
std::unique_ptr<host::Game> game;
std::string message, failurePhase;
std::string stateJson, textureJson;
unsigned frameCount = 0, lastWidth = 0, lastHeight = 0;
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
        game = host::createGame(config, "/content");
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
EMSCRIPTEN_KEEPALIVE int stepGame(float seconds, unsigned width, unsigned height, unsigned held, unsigned edges,
                                  float lookX, float lookY) {
    return guarded("Game::update", [&] {
        (void)live.poll(*game);
        game->update({held, edges, {lookX, lookY}}, seconds);
        failurePhase = "Game::draw";
        game->draw(width, height);
        ++frameCount;
        elapsedSeconds += double(seconds);
        lastWidth = width;
        lastHeight = height;
        live.drawn();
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
#ifdef RS_TIER_REPLAY
        host::tierReplay(*game, frame, width, height);
#else
        game->update(game->script(frame), 1.f / 60);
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
        game->observeState(wantState != 0);
        game->update({held, edges, {lookX, lookY}}, seconds);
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
EMSCRIPTEN_KEEPALIVE const char* gameFailure() {
    return message.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* gameFailurePhase() {
    return failurePhase.c_str();
}
}
