// SPDX-License-Identifier: MIT
// Night Shift play contract. Runs the full shift on the CPU with scripted
// input, restarts it and checks picking layers and pool limits. No device.
// Pass night-line.pack as the first argument to repeat it in the real hall.
#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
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

// Backtick must stow an inspected key both ways, or inspection locks the new camera.
void inspectAndFly(shift::Game& game) {
    const auto& status = game.status();
    const auto use = press(&shift::Input::interact), fly = press(&shift::Input::fly);
    shift::Input away, ahead, turn, rise, both = fly;
    away.yaw = shift::props::pi;
    ahead.forward = rise.up = 1;
    turn.yaw = .5f * shift::props::pi;
    both.interact = true;
    const auto repeat = [&](const shift::Input& in, int count) {
        for (int i = 0; i < count; ++i)
            game.step(in, tick);
    };
    const auto worlds = [&] {
        std::vector<glm::mat4> all;
        for (const auto& node : game.scene().nodes)
            all.push_back(node.world);
        return all;
    };
    game.step(press(&shift::Input::reset), tick);
    const auto home = game.eye();
    game.step(use, tick);
    game.step(away, tick);
    repeat(ahead, 15);
    game.step({}, 0); // Zero-length steps freeze the clock, so only input moves anything.
    const auto walked = game.eye();
    const auto carried = worlds();
    check(status.holding && walked.z > home.z + .2f, "The held key must not block walking");

    const auto inspect = [&] {
        game.step(use, 0);
        check(status.inspecting && status.holding, "E should inspect the held key");
        const auto shown = worlds();
        game.step(turn, 0);
        check(worlds() != shown, "Look should turn the inspected key");
    };
    for (const auto& toggle : {fly, both})
        for (const bool open : {true, false})
            for (const bool flying : {true, false}) {
                if (open)
                    inspect();
                game.step(toggle, 0);
                check(status.fly == flying && status.holding && !status.inspecting && worlds() == carried,
                      "Backtick should leave the key in the hand and the pose unchanged");
            }

    inspect();
    game.step(fly, tick);
    repeat(rise, 45);
    const auto hover = game.eye();
    check(hover.y > walked.y + 1, "Space should climb after inspection");
    game.step(turn, tick);
    repeat(ahead, 20);
    check(std::abs(game.eye().x - hover.x) > .5f, "Look and W should steer the flight");
    inspect();
    game.step(fly, tick);
    check(!status.fly && !status.inspecting && status.holding && glm::length(game.eye() - walked) < .001f,
          "Landing should stow the key at the walking position");
    repeat(ahead, 15);
    check(game.eye().z > walked.z + .2f, "Walking should resume along the old heading");
    (void)finish(game);
    game.step(press(&shift::Input::reset), tick);
    check(!status.holding && !status.fly && game.eye() == home && status.target == shift::Target::key,
          "Reset should restore the original start");
}

// Zoom is held, takes the same time at any step rate and leaves the key in
// frame.
void zoom(shift::Game& game) {
    const auto& status = game.status();
    const auto held = press(&shift::Input::zoom), reset = press(&shift::Input::reset);
    const auto repeat = [&](const shift::Input& in, int count, float dt) {
        for (int i = 0; i < count; ++i)
            game.step(in, dt);
    };
    // A small vertical miss is close enough for aim assist at 1x. The prompt
    // must use the lens being drawn, even partway through the zoom.
    game.step(reset, tick);
    shift::Input offset{};
    offset.pitch = .06f;
    game.step(offset, tick);
    check(status.target == shift::Target::key, "Aim assist should find the key before zoom");
    game.step(held, .1f);
    const auto during = status.target;
    game.step(held, 0);
    check(during == status.target && during != shift::Target::key, "Zoom and the interaction prompt disagree");
    for (const int rate : {30, 60, 120}) {
        const float dt = 1.f / float(rate);
        game.step(reset, dt);
        game.step({}, dt);
        check(game.zoom() == 1, "The default view must stay at exactly 1x");
        repeat(held, rate / 10, dt);
        check(std::abs(game.zoom() - 1.58299f) < 1e-3f, "Zoom must not depend on the step rate");
        repeat(held, rate / 10, dt);
        check(game.zoom() == 2, "Holding zoom should reach exactly 2x within .2 s");
        repeat({}, rate / 5, dt);
        check(game.zoom() == 1, "Releasing zoom should return to exactly 1x within .2 s");
    }
    repeat(held, 5, tick);
    auto both = held;
    both.reset = true;
    game.step(both, tick);
    check(game.zoom() == 1, "Reset must clear the zoom");

    // The shift starts looking straight at the key, which gives its node and the
    // view axis.
    const auto& nodes = game.scene().nodes;
    const auto counter = shift::props::at(shift::layout::key) * shift::props::turnY(shift::layout::keyYaw);
    std::size_t key = 0;
    const auto matches = [&](const glm::mat4& world) {
        float most = 0;
        for (int i = 0; i < 4; ++i)
            most = std::max(most, glm::length(world[i] - counter[i]));
        return most < 1e-4f;
    };
    while (key < nodes.size() && !matches(nodes[key].world))
        ++key;
    check(key < nodes.size(), "The key should start on the counter");
    const auto axis = glm::normalize(shift::layout::key - game.eye());
    const auto onScreen = [&] { // Offset from the crosshair as a tangent, magnified by the lens.
        const auto to = glm::vec3(nodes[key].world[3]) - game.eye();
        const float depth = glm::dot(to, axis);
        return (to - depth * axis) * (game.zoom() / depth);
    };
    game.step(press(&shift::Input::interact), tick);
    check(status.holding, "E takes the key");
    const auto normal = onScreen();
    repeat(held, 12, tick);
    check(game.zoom() == 2 && glm::length(onScreen() - normal) < .05f,
          "The held key should keep its place on screen at 2x");

    // Inspection overrides a held zoom. Stowing the key hands it back.
    auto away = held, use = held;
    away.yaw = shift::props::pi;
    use.interact = true;
    game.step(away, tick);
    game.step(use, tick);
    check(status.inspecting, "E should inspect the held key while zoomed");
    repeat(held, 12, tick);
    check(status.inspecting && game.zoom() == 1, "Inspection must return to 1x");
    game.step(use, tick);
    repeat(held, 12, tick);
    check(!status.inspecting && game.zoom() == 2, "A held zoom should resume after inspection");
    game.step(reset, tick);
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
    inspectAndFly(game);
    zoom(game);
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
            inspectAndFly(game);
            zoom(game);
            modes(game);
        }
    } catch (const std::exception& error) {
        std::cerr << "Night Shift play failed. " << error.what() << '\n';
        return 1;
    }
    std::cout << "Night Shift play checks passed\n";
}
