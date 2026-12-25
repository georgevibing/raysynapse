#pragma once

#include "../render/console-panel.hpp"
#include "input.hpp"

namespace engine::input {
// Gives the keyboard to the console while it is open, and opens and closes it with a key. Call it after
// Devices::poll. True means that the console is open, so let the player's own controls rest.
inline bool drive(render::ConsolePanel& panel, Devices& devices, Key toggle = Key::f1) {
    using To = render::ConsolePanel::Key;
    devices.use(toggle);
    if (panel.open)
        panel.type(devices.typed());
    for (const auto& event : devices.events()) {
        if (event.type != Event::Type::control || event.control.kind != Kind::key || event.value.x != 1)
            continue;
        const auto key = Key(event.control.code);
        if (key == toggle || (panel.open && key == Key::escape)) {
            panel.open = key == toggle && !panel.open;
            continue;
        }
        if (!panel.open)
            continue;
        switch (key) {
        case Key::up: panel.press(To::up); break;
        case Key::down: panel.press(To::down); break;
        case Key::left: panel.press(To::left); break;
        case Key::right: panel.press(To::right); break;
        case Key::home: panel.press(To::begin); break;
        case Key::end: panel.press(To::end); break;
        case Key::del: panel.press(To::remove); break;
        case Key::tab: panel.press(To::complete); break;
        case Key::pageUp: panel.press(To::back); break;
        case Key::pageDown: panel.press(To::forward); break;
        default: break;
        }
    }
    devices.write(panel.open);
    return panel.open;
}
} // namespace engine::input
