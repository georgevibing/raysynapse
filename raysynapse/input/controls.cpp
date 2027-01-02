#include "controls.hpp"

#include <charconv>
#include <span>

namespace raysynapse::input {
namespace {
constexpr std::string_view mouseNames[]{"none", "left", "right", "middle", "back", "forward", "button6", "button7", "button8",
                                        "wheelUp", "wheelDown", "wheelLeft", "wheelRight", "move", "drag", "wheel"};
constexpr std::string_view padNames[]{"none", "south", "east", "west", "north", "up", "down", "left", "right",
                                      "leftBumper", "rightBumper", "leftTrigger", "rightTrigger",
                                      "leftStickPress", "rightStickPress", "start", "select", "guide", "share", "touchpad",
                                      "paddle1", "paddle2", "paddle3", "paddle4",
                                      "leftStickUp", "leftStickDown", "leftStickLeft", "leftStickRight",
                                      "rightStickUp", "rightStickDown", "rightStickLeft", "rightStickRight",
                                      "leftStick", "rightStick"};
constexpr std::string_view touchNames[]{"none", "tap", "button1", "button2", "button3", "button4", "button5", "button6",
                                        "button7", "button8", "stick", "look"};
static_assert(std::size(mouseNames) == std::size_t(Mouse::wheel) + 1);
static_assert(std::size(padNames) == std::size_t(Pad::rightStick) + 1);
static_assert(std::size(touchNames) == std::size_t(Touch::look) + 1);

struct Group {
    Kind kind;
    std::string_view prefix;
    std::span<const std::string_view> names;
};
constexpr Group groups[]{{Kind::mouse, "Mouse.", mouseNames}, {Kind::pad, "Pad.", padNames}, {Kind::touch, "Touch.", touchNames}};

std::optional<unsigned> number(std::string_view text, unsigned below) {
    unsigned out = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    if (error != std::errc() || end != text.data() + text.size() || out >= below)
        return {};
    return out;
}
} // namespace

std::string name(Control control) {
    if (control.kind == Kind::key) {
        const auto* entry = info(Key(control.code));
        return entry ? std::string(entry->code) : "none";
    }
    if (control.kind == Kind::joystick)
        return (control.code < 128 ? "Joystick.button" : "Joystick.axis") + std::to_string(control.code % 128);
    for (const auto& group : groups)
        if (group.kind == control.kind && control && control.code < group.names.size())
            return std::string(group.prefix) + std::string(group.names[control.code]);
    return "none";
}

std::optional<Control> controlFromName(std::string_view text) {
    if (const auto key = keyFromCode(text); key != Key::none)
        return key;
    for (const auto& group : groups)
        if (text.starts_with(group.prefix))
            for (std::size_t i = 1; i < group.names.size(); ++i)
                if (group.names[i] == text.substr(group.prefix.size()))
                    return Control(group.kind, std::uint8_t(i));
    constexpr std::string_view button = "Joystick.button", axis = "Joystick.axis";
    if (text.starts_with(button))
        if (const auto n = number(text.substr(button.size()), 128))
            return joystickButton(*n);
    if (text.starts_with(axis))
        if (const auto n = number(text.substr(axis.size()), 32))
            return joystickAxis(*n);
    return {};
}

std::string name(const Binding& binding) {
    std::string out;
    for (const auto held : binding.with)
        if (held)
            out += name(held) + "+";
    for (unsigned i = 0; i < binding.size(); ++i)
        out += (i ? "/" : "") + name(binding.parts[i]);
    return out;
}

std::optional<Binding> bindingFromName(std::string_view text) {
    Binding out;
    unsigned held = 0;
    for (auto plus = text.find('+'); plus != text.npos; plus = text.find('+')) {
        const auto control = controlFromName(text.substr(0, plus));
        if (!control || !presses(*control) || held == out.with.size())
            return {};
        out.with[held++] = *control;
        text.remove_prefix(plus + 1);
    }
    unsigned count = 0;
    for (bool more = true; more;) {
        const auto slash = text.find('/');
        more = slash != text.npos;
        const auto control = controlFromName(text.substr(0, slash));
        if (!control || count == out.parts.size())
            return {};
        out.parts[count++] = *control;
        if (more)
            text.remove_prefix(slash + 1);
    }
    if (count == 3 || (count > 1 && held))
        return {};
    out.form = count == 1 ? Binding::Form::single : count == 2 ? Binding::Form::pair : Binding::Form::cross;
    if (count > 1)
        for (unsigned i = 0; i < count; ++i)
            if (!presses(out.parts[i]))
                return {};
    return out;
}
} // namespace raysynapse::input
