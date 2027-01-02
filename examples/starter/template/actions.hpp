#pragma once
// The actions of the player with their default keys, gamepad buttons and touch gestures. To add one, name it in Do,
// add a line below and query it in main.cpp: player.pressed(Do::jump). Keys are physical positions, so WASD works on
// every keyboard layout. See docs/input.md in the RaySynapse repository, also for menus and rebinding.
#include "host/game.hpp"

enum class Do { move, copy, standard, toon, dissolve };

inline std::vector<raysynapse::input::Action> actions() {
    using namespace raysynapse::input;
    return {
        {Do::move, "move", Type::stick, {wasd, arrows, Pad::leftStick, Touch::stick}},
        {Do::copy, "copy", Type::button, {Key::space, Pad::south, Touch::tap, Touch::button1}},
        {Do::standard, "standard", Type::button, {Key::digit1, Pad::left}},
        {Do::toon, "toon", Type::button, {Key::digit2, Pad::up}},
        {Do::dissolve, "dissolve", Type::button, {Key::digit3, Pad::right}},
    };
}
