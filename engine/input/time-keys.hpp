#pragma once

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
} // namespace engine::input
