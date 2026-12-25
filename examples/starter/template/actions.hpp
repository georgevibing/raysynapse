#pragma once
// What the player can do, and with which key, button or finger. To add something, give it a name in Do and a line
// below, then ask for it in main.cpp: player.pressed(Do::jump). Keys are places, so WASD is right on every keyboard.
// See docs/input.md in the RaySynapse repository, also for menus and players who choose their own controls.
#include "host/game.hpp"

enum class Do { move, copy, standard, toon, dissolve };

inline std::vector<engine::input::Action> actions() {
    using namespace engine::input;
    return {
        {Do::move, "move", Type::stick, {wasd, arrows, Pad::leftStick, Touch::stick}},
        {Do::copy, "copy", Type::button, {Key::space, Pad::south, Touch::tap, Touch::button1}},
        {Do::standard, "standard", Type::button, {Key::digit1, Pad::left}},
        {Do::toon, "toon", Type::button, {Key::digit2, Pad::up}},
        {Do::dissolve, "dissolve", Type::button, {Key::digit3, Pad::right}},
    };
}
