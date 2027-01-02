#pragma once
// Reads keyboard, mouse, gamepads and touch for host::Input, and replays the input of automated runs. Both
// go through host::devices, so the actions in main.cpp receive the same input.

#include "game.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace host {
class Listener {
    using Id = raysynapse::input::Id;
    static constexpr unsigned keyCount = unsigned(Key::c) + 1;
    enum : std::uint16_t { move = keyCount, stick, look, escape, menu };

    // In the order of host::Key, each with its gamepad button.
    static std::vector<raysynapse::input::Action> actions() {
        using namespace raysynapse::input;
        using K = raysynapse::input::Key;
        constexpr std::array<std::pair<K, Pad>, keyCount> table{{
            {K::w, {}}, {K::a, {}}, {K::s, {}}, {K::d, {}}, {K::up, {}}, {K::left, {}}, {K::down, {}}, {K::right, {}},
            {K::q, Pad::leftBumper}, {K::e, Pad::rightBumper}, {K::space, Pad::south}, {K::enter, Pad::north},
            {K::leftShift, Pad::leftStickPress}, {K::backtick, Pad::select}, {K::digit1, Pad::left}, {K::digit2, Pad::up},
            {K::digit3, Pad::right}, {K::digit4, Pad::down}, {K::digit5, {}}, {K::digit6, {}}, {K::c, Pad::west}}};
        // Key names for placeholders such as {space} in the text of game.json.
        constexpr std::array<std::string_view, keyCount> names{
            "w", "a", "s", "d", "up", "left", "down", "right", "q", "e", "space", "enter", "shift", "backtick",
            "digit1", "digit2", "digit3", "digit4", "digit5", "digit6", "c"};
        std::vector<Action> out;
        for (unsigned i = 0; i < keyCount; ++i) {
            const auto [key, button] = table[i];
            Action action{Id(std::uint16_t(i)), std::string(names[i]), Type::button, {key}};
            if (button != Pad{})
                action.bindings.push_back(button);
            if (host::Key(i) == host::Key::space)
                action.bindings.insert(action.bindings.end(), {Touch::tap, Touch::button1});
            out.push_back(std::move(action));
        }
        out.push_back({Id(move), "move", Type::stick, {wasd, arrows, Pad::leftStick, Touch::stick}});
        out.push_back({Id(stick), "stick", Type::stick, {Pad::leftStick, Touch::stick}});
        out.push_back({Id(look), "look", Type::look, {Mouse::drag, Mouse::move, Pad::rightStick, Touch::look}});
        out.push_back({Id(escape), "escape", Type::button, {K::escape}});
        out.push_back({Id(menu), "menu", Type::button, {Pad::start}});
        return out;
    }

  public:
    raysynapse::input::Devices devices;

    // Without a window it receives no device input and only replays.
    explicit Listener(const std::optional<raysynapse::input::Window>& window)
        : devices(window.value_or(raysynapse::input::Window{.canvas = ""})), keys(devices, actions()) {
        host::devices = &devices;
        host::keys = &keys;
    }
    ~Listener() { host::devices = nullptr, host::keys = nullptr; }
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    // Call once per frame, before Game::update.
    const Input& read() {
        devices.poll();
        keys.update();
        input = {.look = keys.look(Id(look)), .stick = keys.stick(Id(stick))};
        for (unsigned i = 0; i < keyCount; ++i) {
            const Id key{std::uint16_t(i)};
            input.held |= unsigned(keys.down(key)) << i;
            input.edges |= unsigned(keys.pressed(key)) << i;
        }
        return input;
    }
    // Applies one frame of an automated run instead of device input.
    const Input& play(const Input& script, float seconds) {
        const auto touch = [&](unsigned i, bool on) {
            devices.post(devices.keyboard(), keys.list()[i].bindings.front().parts[0], on ? 1.f : 0.f);
        };
        for (unsigned i = 0; i < keyCount; ++i) {
            const bool was = input.held >> i & 1, held = script.held >> i & 1, edge = script.edges >> i & 1;
            if (was && (edge || !held))
                touch(i, false);
            if ((held && !was) || edge)
                touch(i, true);
            if (edge && !held)
                touch(i, false);
        }
        if (script.look != glm::vec2(0))
            devices.post(devices.mouse(), raysynapse::input::Mouse::drag, script.look / keys.settings().touchTurn);
        devices.advance(seconds);
        keys.update();
        return input = script; // Return the script unchanged, bit for bit.
    }
    [[nodiscard]] const Input& last() const { return input; }
    // escaped() reports Escape and asked() the start button of a gamepad, in the frame of the press. Only
    // Escape closes a game without a menu.
    [[nodiscard]] bool escaped() const { return keys.pressed(Id(escape)); }
    [[nodiscard]] bool asked() const { return keys.pressed(Id(menu)); }

  private:
    raysynapse::input::Actions keys;
    Input input;
};
} // namespace host
