// Entry points for the browser. web/host.mjs calls them. Your game is in main.cpp.
#include "game.hpp"
#include "live.hpp"

#include <algorithm>
#include <emscripten/emscripten.h>
#include <exception>
#include <string>

namespace {
std::unique_ptr<host::Game> game;
std::string message;
std::string textureJson;
host::Live live; // Off until ./dev's page script calls liveGame.

template <class Body> int guarded(Body&& body) {
    try {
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
// preset is 0, 1 or 2 for low, medium and high. forceUncompressed != 0 forces RGBA8 fallback.
EMSCRIPTEN_KEEPALIVE int startGame(unsigned width, unsigned height, unsigned preset, int forceUncompressed) {
    return guarded([&] {
        engine::gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders"};
        config.canvas = "#view";
        config.forceUncompressedTextures = forceUncompressed != 0;
        host::preset = host::Preset(std::min(preset, 2u));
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
// The player picked another quality. A refusal ends the game with its message, as any failure does.
EMSCRIPTEN_KEEPALIVE int chooseQuality(unsigned preset) {
    return guarded([&] {
        host::preset = host::Preset(std::min(preset, 2u));
        game->choose();
    });
}
EMSCRIPTEN_KEEPALIVE int stepGame(float seconds, unsigned width, unsigned height, unsigned held, unsigned edges,
                                  float lookX, float lookY) {
    return guarded([&] {
        (void)live.poll(*game);
        game->update({held, edges, {lookX, lookY}}, seconds);
        game->draw(width, height);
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
    return guarded([&] {
        game->update(game->script(frame), 1.f / 60);
        game->draw(width, height);
    });
}
EMSCRIPTEN_KEEPALIVE const char* gameFailure() {
    return message.c_str();
}
}
