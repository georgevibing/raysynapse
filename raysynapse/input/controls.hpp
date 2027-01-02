#pragma once
// Identifiers of keys, buttons, sticks and touch gestures, and their bindings to actions.
//
//     Key::space                                  // A key, by its physical position.
//     Mouse::left, Pad::south, Pad::leftStick     // Buttons, sticks and triggers.
//     cross(Key::w, Key::a, Key::s, Key::d)       // Four keys as a stick: up, left, down, right.
//     chord(Key::leftControl, Key::s)             // The last control is pressed while the others are held.
//
// Gamepad buttons are named by position, because the printed labels differ between manufacturers.

#include "keys.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace raysynapse::input {
enum class Mouse : std::uint8_t {
    none, left, right, middle, back, forward, button6, button7, button8,
    wheelUp, wheelDown, wheelLeft, wheelRight, // One press per notch.
    move,  // Relative motion while captured. See Devices::capture.
    drag,  // Relative motion with a button down while not captured.
    wheel, // Rotation in notches. Up and right are positive.
};
enum class Pad : std::uint8_t {
    none,
    south, east, west, north, // Face buttons: bottom, right, left and top.
    up, down, left, right,    // Directional pad.
    leftBumper, rightBumper, leftTrigger, rightTrigger,
    leftStickPress, rightStickPress,
    start, select, guide, share, touchpad, paddle1, paddle2, paddle3, paddle4,
    leftStickUp, leftStickDown, leftStickLeft, leftStickRight, // A stick as four buttons.
    rightStickUp, rightStickDown, rightStickLeft, rightStickRight,
    leftStick, rightStick,
};
enum class Touch : std::uint8_t {
    none,
    tap, // A short touch of the picture.
    button1, button2, button3, button4, button5, button6, button7, button8, // Virtual buttons of the application or the page.
    stick, // Virtual stick.
    look,  // A finger dragged over the picture.
};

enum class Kind : std::uint8_t { none, key, mouse, pad, touch, joystick };
enum class Shape : std::uint8_t {
    none,
    button,  // 0 or 1.
    trigger, // 0 to 1. Also usable as a button.
    axis,    // -1 to 1.
    stick,   // Two axes, up and right are positive.
    amount,  // Distance in two axes since the last event, up and right are positive.
};

struct Control {
    Kind kind = Kind::none;
    std::uint8_t code = 0;

    constexpr Control() = default;
    constexpr Control(Kind kind, std::uint8_t code) : kind(kind), code(code) {}
    constexpr Control(Key key) : kind(Kind::key), code(std::uint8_t(key)) {}
    constexpr Control(Mouse part) : kind(Kind::mouse), code(std::uint8_t(part)) {}
    constexpr Control(Pad part) : kind(Kind::pad), code(std::uint8_t(part)) {}
    constexpr Control(Touch part) : kind(Kind::touch), code(std::uint8_t(part)) {}
    bool operator==(const Control&) const = default;
    constexpr explicit operator bool() const { return kind != Kind::none && (code || kind == Kind::joystick); }
};
// Steering wheels, flight sticks, pedals and other devices without a standard layout. Their controls are numbered: up
// to 128 buttons and 32 axes. In browsers up to 120 buttons, and the buttons 124 to 127 are the directions of a hat
// switch: up, down, left and right.
constexpr Control joystickButton(unsigned number) { return {Kind::joystick, std::uint8_t(number < 128 ? number : 127)}; }
constexpr Control joystickAxis(unsigned number) { return {Kind::joystick, std::uint8_t(128 + (number < 32 ? number : 31))}; }

[[nodiscard]] constexpr Shape shape(Control control) {
    if (!control)
        return Shape::none;
    switch (control.kind) {
    case Kind::key: return Shape::button;
    case Kind::mouse: return control.code >= std::uint8_t(Mouse::move) ? Shape::amount : Shape::button;
    case Kind::pad:
        if (control.code >= std::uint8_t(Pad::leftStick))
            return Shape::stick;
        return Pad(control.code) == Pad::leftTrigger || Pad(control.code) == Pad::rightTrigger ? Shape::trigger : Shape::button;
    case Kind::touch:
        return Touch(control.code) == Touch::look ? Shape::amount : Touch(control.code) == Touch::stick ? Shape::stick : Shape::button;
    case Kind::joystick: return control.code >= 128 ? Shape::axis : Shape::button;
    default: return Shape::none;
    }
}
// True for buttons and triggers.
[[nodiscard]] constexpr bool presses(Control control) {
    return shape(control) == Shape::button || shape(control) == Shape::trigger;
}

// Identifier in saved controls, such as "KeyW", "Mouse.left", "Pad.south" or "Joystick.axis2".
[[nodiscard]] std::string name(Control control);
[[nodiscard]] std::optional<Control> controlFromName(std::string_view name);

// One binding of an action. A value type.
struct Binding {
    enum class Form : std::uint8_t {
        single, // parts[0], while all controls in `with` are held.
        pair,   // parts[0] is -1 and parts[1] is 1.
        cross,  // Up, left, down, right.
    };
    Form form = Form::single;
    std::array<Control, 4> parts{};
    std::array<Control, 2> with{};

    constexpr Binding() = default;
    constexpr Binding(Control control) : parts{control} {}
    constexpr Binding(Key part) : Binding(Control(part)) {}
    constexpr Binding(Mouse part) : Binding(Control(part)) {}
    constexpr Binding(Pad part) : Binding(Control(part)) {}
    constexpr Binding(Touch part) : Binding(Control(part)) {}
    bool operator==(const Binding&) const = default;
    [[nodiscard]] constexpr unsigned size() const { return form == Form::single ? 1 : form == Form::pair ? 2 : 4; }
    [[nodiscard]] constexpr unsigned held() const { return unsigned(bool(with[0])) + unsigned(bool(with[1])); }
};
constexpr Binding chord(Control held, Control pressed) {
    Binding out(pressed);
    out.with[0] = held;
    return out;
}
constexpr Binding chord(Control held, Control alsoHeld, Control pressed) {
    Binding out = chord(held, pressed);
    out.with[1] = alsoHeld;
    return out;
}
constexpr Binding pair(Control negative, Control positive) {
    Binding out(negative);
    out.form = Binding::Form::pair;
    out.parts[1] = positive;
    return out;
}
constexpr Binding cross(Control up, Control left, Control down, Control right) {
    Binding out(up);
    out.form = Binding::Form::cross;
    out.parts = {up, left, down, right};
    return out;
}
inline constexpr Binding wasd = cross(Key::w, Key::a, Key::s, Key::d);
inline constexpr Binding arrows = cross(Key::up, Key::left, Key::down, Key::right);
inline constexpr Binding dpad = cross(Pad::up, Pad::left, Pad::down, Pad::right);

// Serialized form: "Space", "ControlLeft+KeyS", "KeyQ/KeyE" or "KeyW/KeyA/KeyS/KeyD".
[[nodiscard]] std::string name(const Binding& binding);
[[nodiscard]] std::optional<Binding> bindingFromName(std::string_view name);
} // namespace raysynapse::input
