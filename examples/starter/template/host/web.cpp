// Entry points for the browser. web/host.mjs calls them. Your game is in main.cpp.
#include "game.hpp"
#include "live.hpp"

#include <emscripten/emscripten.h>
#include <exception>
#include <string>

namespace {
std::unique_ptr<host::Game> game;
std::string message;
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
EMSCRIPTEN_KEEPALIVE int startGame(unsigned width, unsigned height) {
    return guarded([&] {
        engine::gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders"};
        config.canvas = "#view";
        game = host::createGame(config, "/content");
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
        game->update(host::scripted(frame), 1.f / 60);
        game->draw(width, height);
    });
}
EMSCRIPTEN_KEEPALIVE const char* gameFailure() {
    return message.c_str();
}
}
