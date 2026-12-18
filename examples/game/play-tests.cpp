// SPDX-License-Identifier: MIT
// Night Shift play contract. Runs the full shift on the CPU with scripted
// input, restarts it and checks picking layers and pool limits. No device.
// Pass night-line.pack as the first argument to repeat it in the real hall.
#include "game.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace render = engine::render;
constexpr float tick = 1.f / 60;

void check(bool ok, std::string_view message) {
    if (!ok) {
        std::cerr << "Night Shift check failed. " << message << '\n';
        std::exit(1);
    }
}

bool mentions(const shift::Game& game, std::string_view text) {
    for (const auto& note : game.notes())
        if (note.find(text) != std::string::npos)
            return true;
    return false;
}

// A caller-built stand-in hall with the floor material the emblem looks for.
render::Scene stubHall(const char* floorName) {
    render::MeshBuilder b;
    const auto floor = b.material({.name = floorName, .base = {.1f, .1f, .1f, 1}});
    const auto counter = b.material({.name = "Counter", .base = {.5f, .3f, .1f, 1}, .roughness = .4f});
    auto tiles = render::plane(14, 9, 14, 9);
    shift::props::transform(tiles,
                            shift::props::at({0, 0, 1.5f}) * shift::props::turnX(-shift::props::pi / 2));
    b.mesh(std::move(tiles), floor);
    b.mesh(render::box(4.29f, shift::layout::counterTop, shift::layout::counterDepth), counter,
           shift::props::at({0, .5f * shift::layout::counterTop, .5f * shift::layout::counterDepth}));
    b.group(glm::translate(glm::mat4(1), glm::vec3(0, 3.6f, .5f)), {}, "Seconds");
    return b.finish();
}

shift::Input press(bool shift::Input::*button) {
    shift::Input in;
    in.*button = true;
    return in;
}

// Returns the step count to the win, with the state at that moment.
struct Run {
    unsigned steps = 0;
    glm::vec3 eye{0};
    std::uint64_t ticks = 0;
};
Run finish(shift::Game& game, unsigned limit = 900) {
    Run run;
    while (!game.won() && run.steps < limit) {
        game.step(game.autopilot(), tick);
        ++run.steps;
    }
    check(game.won(), "Scripted play did not clear the line");
    run.eye = game.eye();
    run.ticks = game.status().ticks;
    return run;
}

void shiftAndRestart(shift::Game& game) {
    check(!game.won() && game.status().step == shift::Step::findKey, "A new shift starts at the key");
    check(game.status().target == shift::Target::key, "The key starts under the crosshair");
    const auto first = finish(game);
    check(game.status().sparks == shift::sparkSlots, "The lever should throw its sparks");
    for (int i = 0; i < 150; ++i)
        game.step({}, tick);
    check(game.won() && game.status().sparks == 0, "Sparks must expire and the win must hold");

    game.step(press(&shift::Input::reset), tick);
    check(!game.won() && game.status().step == shift::Step::findKey && game.status().ticks == 0,
          "Reset returns to the start");
    const auto second = finish(game);
    check(first.steps == second.steps && first.ticks == second.ticks && first.eye == second.eye,
          "The same input must replay the same shift");
    std::cout << "  cleared in " << first.steps << " steps, repeated after reset\n";
    game.step(press(&shift::Input::reset), tick);
}

void layersAndPools(shift::Game& game) {
    using shift::Target;
    const auto& status = game.status();
    // The lever is locked without the key, and the key leaves the picks once held.
    check(status.target == Target::key, "Expected the key in view");
    game.step(press(&shift::Input::interact), tick);
    check(status.holding && status.step == shift::Step::throwLever, "E takes the key");
    game.step({}, tick);
    check(status.target != Target::key, "A held key must not be pickable");

    // Eight parcels fit, a ninth is refused with a message, X removes them.
    for (unsigned i = 0; i < shift::parcelSlots; ++i)
        game.step(press(&shift::Input::spawn), tick);
    check(status.parcels == shift::parcelSlots, "All parcel slots should fill");
    game.step(press(&shift::Input::spawn), tick);
    check(status.parcels == shift::parcelSlots && status.message.find("X REMOVES") != std::string_view::npos,
          "A full shelf must refuse and say why");

    // Face the settled stack. X sees parcels, E does not.
    shift::Input down;
    down.pitch = -.4f;
    game.step(down, tick);
    for (int i = 0; i < 120; ++i)
        game.step({}, tick);
    check(status.parcelAimed && status.target != Target::parcel, "Parcels answer only to X");
    for (unsigned i = shift::parcelSlots; i > 0; --i) {
        game.step(press(&shift::Input::remove), tick);
        check(status.parcels == i - 1, "X should remove one parcel");
    }
    game.step(press(&shift::Input::remove), tick);
    check(status.parcels == 0 && status.message.find("NO PARCELS") != std::string_view::npos,
          "Removing from an empty floor must explain itself");
}

void modes(shift::Game& game) {
    const auto& status = game.status();
    game.step(press(&shift::Input::reset), tick);
    const auto home = game.eye();
    game.step(press(&shift::Input::fly), tick);
    shift::Input rise;
    rise.up = 1;
    for (int i = 0; i < 60; ++i)
        game.step(rise, tick);
    check(status.fly && game.eye().y > home.y + 1, "Space should climb in free flight");
    game.step(press(&shift::Input::fly), tick);
    check(!status.fly && glm::length(game.eye() - home) < .001f, "Backtick returns to the walking camera");

    // Walking straight ahead stops at the counter.
    shift::Input ahead;
    ahead.forward = 1;
    for (int i = 0; i < 240; ++i)
        game.step(ahead, tick);
    check(game.eye().z >= shift::layout::walkMin.y - .001f, "The counter must stop the player");

    // Bad input is neutral rather than fatal.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    shift::Input bad;
    bad.forward = bad.yaw = bad.pitch = nan;
    const auto before = game.eye();
    game.step(bad, nan);
    check(glm::length(game.eye() - before) < .01f, "Nonfinite input must not move the player");

    // The built-in effect is opt-in. A host can replace it or veto a toggle.
    check(!status.weather && !status.motes, "The shift starts with clear air");
    game.step(press(&shift::Input::weather), tick);
    check(status.weather && status.motes > 0, "T should stage dust in the default hall");
    game.step(press(&shift::Input::weather), tick);
    check(!status.weather && !status.motes, "Clearing the air must retire the motes");
    game.onWeather([](bool) { return false; });
    game.step(press(&shift::Input::weather), tick);
    check(!status.weather && !status.motes, "A rejected custom toggle should keep the air clear");
    game.onWeather([](bool) { return true; });
    game.step(press(&shift::Input::weather), tick);
    check(status.weather, "The weather hook should switch on");
    game.step(press(&shift::Input::reset), tick);
    check(status.weather && status.step == shift::Step::findKey, "Reset keeps view and weather choices");
}

void play(const char* name, render::Scene hall, bool projected) {
    std::cout << name << '\n';
    shift::Game game(std::move(hall));
    check(mentions(game, "No floor tiles") != projected, "Unexpected emblem path");
    check(game.scene().draws.size() > 40 && game.scene().textures.size() >= 2, "Props are missing");
    shiftAndRestart(game);
    layersAndPools(game);
    modes(game);
}
} // namespace

int main(int argc, char** argv) {
    try {
        play("Stub hall with terrazzo", stubHall("Terrazzo 0"), true);
        play("Stub hall with plain floor", stubHall("Concrete"), false);
        play("Empty hall", {}, false);
        if (argc > 1) {
            const std::filesystem::path pack = argv[1];
            std::cout << "Night Line pack\n";
            shift::Game game(pack);
            for (const auto& note : game.notes())
                std::cout << "  note " << note << '\n';
            check(!mentions(game, "No floor tiles"), "The emblem should project onto the hall floor");
            shiftAndRestart(game);
            layersAndPools(game);
            modes(game);
        }
    } catch (const std::exception& error) {
        std::cerr << "Night Shift play failed. " << error.what() << '\n';
        return 1;
    }
    std::cout << "Night Shift play checks passed\n";
}
