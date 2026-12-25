#pragma once

#include "../render/debug-history.hpp"
#include "../render/time-control.hpp"
#include "input.hpp"

namespace engine::input {
// Pauses the game with one key and moves it by one frame with another. Call it after Devices::poll and before
// TimeControl::advance. It does nothing while the player writes, for example in a console.
inline void drive(render::TimeControl& time, Devices& devices, Key pause = Key::p, Key step = Key::n) {
    devices.use(pause), devices.use(step);
    if (devices.writing())
        return;
    for (const auto& event : devices.events()) {
        if (event.type != Event::Type::control || event.control.kind != Kind::key || event.value.x != 1)
            continue;
        if (Key(event.control.code) == pause)
            time.pause(!time.paused());
        else if (Key(event.control.code) == step)
            time.step();
    }
}
// Pauses and shows an earlier frame with one key, and a later one with another. Both go on while they are held.
inline void drive(render::DebugHistory& history, render::TimeControl& time, Devices& devices, Key back = Key::comma, Key forward = Key::period) {
    devices.use(back), devices.use(forward);
    if (devices.writing())
        return;
    for (const auto& event : devices.events()) {
        if (event.type == Event::Type::focusLost)
            history.wind(0);
        if (event.type != Event::Type::control || event.control.kind != Kind::key)
            continue;
        const auto key = Key(event.control.code);
        if (key != back && key != forward)
            continue;
        if (event.value.x == 1)
            time.pause();
        history.wind(event.value.x != 1 ? 0 : key == back ? -1 : 1);
    }
}
} // namespace engine::input
