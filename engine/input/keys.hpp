#pragma once
// The keys of a keyboard by their place, not by what is printed on them. Key::w is the key above S on every
// layout, so W, A, S and D stay under the same fingers on a French or a German keyboard. The numbers are those
// of the USB standard (HID usage page 7) and never change, so recordings and saved controls keep their meaning.

#include <array>
#include <cstdint>
#include <string_view>

namespace engine::input {
enum class Key : std::uint8_t {
    none = 0,
    a = 0x04, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t, u, v, w, x, y, z,
    digit1 = 0x1E, digit2, digit3, digit4, digit5, digit6, digit7, digit8, digit9, digit0,
    enter = 0x28, escape, backspace, tab, space, minus, equal, leftBracket, rightBracket, backslash,
    semicolon = 0x33, quote, backtick, comma, period, slash, capsLock,
    f1 = 0x3A, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12,
    printScreen = 0x46, scrollLock, pause, insert, home, pageUp, del, end, pageDown, right, left, down, up,
    numLock = 0x53, padDivide, padMultiply, padSubtract, padAdd, padEnter,
    pad1 = 0x59, pad2, pad3, pad4, pad5, pad6, pad7, pad8, pad9, pad0, padDecimal,
    intlBackslash = 0x64, // Beside the left Shift on European keyboards.
    menu = 0x65,
    padEqual = 0x67,
    f13 = 0x68, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24,
    padComma = 0x85,
    intlRo = 0x87, kana, intlYen, convert, nonConvert, // Japanese and Brazilian keyboards.
    lang1 = 0x90, lang2,                               // Korean keyboards.
    leftControl = 0xE0, leftShift, leftAlt, leftMeta, rightControl, rightShift, rightAlt, rightMeta,
};

struct KeyInfo {
    Key key = Key::none;
    std::string_view code;  // The name in saved controls. The same as KeyboardEvent.code in a browser.
    std::uint16_t scan = 0; // Windows scan code as key messages carry it. 0xE0 in the high byte for extended keys.
    std::string_view label; // What a US keyboard shows. Ask the device for the player's own layout.
};

inline constexpr auto keys = std::to_array<KeyInfo>({
    {Key::a, "KeyA", 0x1E, "A"}, {Key::b, "KeyB", 0x30, "B"}, {Key::c, "KeyC", 0x2E, "C"}, {Key::d, "KeyD", 0x20, "D"},
    {Key::e, "KeyE", 0x12, "E"}, {Key::f, "KeyF", 0x21, "F"}, {Key::g, "KeyG", 0x22, "G"}, {Key::h, "KeyH", 0x23, "H"},
    {Key::i, "KeyI", 0x17, "I"}, {Key::j, "KeyJ", 0x24, "J"}, {Key::k, "KeyK", 0x25, "K"}, {Key::l, "KeyL", 0x26, "L"},
    {Key::m, "KeyM", 0x32, "M"}, {Key::n, "KeyN", 0x31, "N"}, {Key::o, "KeyO", 0x18, "O"}, {Key::p, "KeyP", 0x19, "P"},
    {Key::q, "KeyQ", 0x10, "Q"}, {Key::r, "KeyR", 0x13, "R"}, {Key::s, "KeyS", 0x1F, "S"}, {Key::t, "KeyT", 0x14, "T"},
    {Key::u, "KeyU", 0x16, "U"}, {Key::v, "KeyV", 0x2F, "V"}, {Key::w, "KeyW", 0x11, "W"}, {Key::x, "KeyX", 0x2D, "X"},
    {Key::y, "KeyY", 0x15, "Y"}, {Key::z, "KeyZ", 0x2C, "Z"},
    {Key::digit1, "Digit1", 0x02, "1"}, {Key::digit2, "Digit2", 0x03, "2"}, {Key::digit3, "Digit3", 0x04, "3"},
    {Key::digit4, "Digit4", 0x05, "4"}, {Key::digit5, "Digit5", 0x06, "5"}, {Key::digit6, "Digit6", 0x07, "6"},
    {Key::digit7, "Digit7", 0x08, "7"}, {Key::digit8, "Digit8", 0x09, "8"}, {Key::digit9, "Digit9", 0x0A, "9"},
    {Key::digit0, "Digit0", 0x0B, "0"},
    {Key::enter, "Enter", 0x1C, "Enter"}, {Key::escape, "Escape", 0x01, "Esc"},
    {Key::backspace, "Backspace", 0x0E, "Backspace"}, {Key::tab, "Tab", 0x0F, "Tab"},
    {Key::space, "Space", 0x39, "Space"}, {Key::minus, "Minus", 0x0C, "-"}, {Key::equal, "Equal", 0x0D, "="},
    {Key::leftBracket, "BracketLeft", 0x1A, "["}, {Key::rightBracket, "BracketRight", 0x1B, "]"},
    {Key::backslash, "Backslash", 0x2B, "\\"}, {Key::semicolon, "Semicolon", 0x27, ";"},
    {Key::quote, "Quote", 0x28, "'"}, {Key::backtick, "Backquote", 0x29, "`"}, {Key::comma, "Comma", 0x33, ","},
    {Key::period, "Period", 0x34, "."}, {Key::slash, "Slash", 0x35, "/"},
    {Key::capsLock, "CapsLock", 0x3A, "Caps Lock"},
    {Key::f1, "F1", 0x3B, "F1"}, {Key::f2, "F2", 0x3C, "F2"}, {Key::f3, "F3", 0x3D, "F3"}, {Key::f4, "F4", 0x3E, "F4"},
    {Key::f5, "F5", 0x3F, "F5"}, {Key::f6, "F6", 0x40, "F6"}, {Key::f7, "F7", 0x41, "F7"}, {Key::f8, "F8", 0x42, "F8"},
    {Key::f9, "F9", 0x43, "F9"}, {Key::f10, "F10", 0x44, "F10"}, {Key::f11, "F11", 0x57, "F11"},
    {Key::f12, "F12", 0x58, "F12"}, {Key::f13, "F13", 0x64, "F13"}, {Key::f14, "F14", 0x65, "F14"},
    {Key::f15, "F15", 0x66, "F15"}, {Key::f16, "F16", 0x67, "F16"}, {Key::f17, "F17", 0x68, "F17"},
    {Key::f18, "F18", 0x69, "F18"}, {Key::f19, "F19", 0x6A, "F19"}, {Key::f20, "F20", 0x6B, "F20"},
    {Key::f21, "F21", 0x6C, "F21"}, {Key::f22, "F22", 0x6D, "F22"}, {Key::f23, "F23", 0x6E, "F23"},
    {Key::f24, "F24", 0x76, "F24"},
    {Key::printScreen, "PrintScreen", 0xE037, "Print Screen"}, {Key::scrollLock, "ScrollLock", 0x46, "Scroll Lock"},
    {Key::pause, "Pause", 0x45, "Pause"}, {Key::insert, "Insert", 0xE052, "Insert"},
    {Key::home, "Home", 0xE047, "Home"}, {Key::pageUp, "PageUp", 0xE049, "Page Up"},
    {Key::del, "Delete", 0xE053, "Delete"}, {Key::end, "End", 0xE04F, "End"},
    {Key::pageDown, "PageDown", 0xE051, "Page Down"}, {Key::right, "ArrowRight", 0xE04D, "Right"},
    {Key::left, "ArrowLeft", 0xE04B, "Left"}, {Key::down, "ArrowDown", 0xE050, "Down"},
    {Key::up, "ArrowUp", 0xE048, "Up"},
    {Key::numLock, "NumLock", 0xE045, "Num Lock"}, {Key::padDivide, "NumpadDivide", 0xE035, "Num /"},
    {Key::padMultiply, "NumpadMultiply", 0x37, "Num *"}, {Key::padSubtract, "NumpadSubtract", 0x4A, "Num -"},
    {Key::padAdd, "NumpadAdd", 0x4E, "Num +"}, {Key::padEnter, "NumpadEnter", 0xE01C, "Num Enter"},
    {Key::pad1, "Numpad1", 0x4F, "Num 1"}, {Key::pad2, "Numpad2", 0x50, "Num 2"}, {Key::pad3, "Numpad3", 0x51, "Num 3"},
    {Key::pad4, "Numpad4", 0x4B, "Num 4"}, {Key::pad5, "Numpad5", 0x4C, "Num 5"}, {Key::pad6, "Numpad6", 0x4D, "Num 6"},
    {Key::pad7, "Numpad7", 0x47, "Num 7"}, {Key::pad8, "Numpad8", 0x48, "Num 8"}, {Key::pad9, "Numpad9", 0x49, "Num 9"},
    {Key::pad0, "Numpad0", 0x52, "Num 0"}, {Key::padDecimal, "NumpadDecimal", 0x53, "Num ."},
    {Key::padEqual, "NumpadEqual", 0x59, "Num ="}, {Key::padComma, "NumpadComma", 0x7E, "Num ,"},
    {Key::intlBackslash, "IntlBackslash", 0x56, "\\"}, {Key::menu, "ContextMenu", 0xE05D, "Menu"},
    {Key::intlRo, "IntlRo", 0x73, "Ro"}, {Key::kana, "KanaMode", 0x70, "Kana"}, {Key::intlYen, "IntlYen", 0x7D, "Yen"},
    {Key::convert, "Convert", 0x79, "Convert"}, {Key::nonConvert, "NonConvert", 0x7B, "Non Convert"},
    {Key::lang1, "Lang1", 0x72, "Han/Yeong"}, {Key::lang2, "Lang2", 0x71, "Hanja"},
    {Key::leftControl, "ControlLeft", 0x1D, "Left Ctrl"}, {Key::leftShift, "ShiftLeft", 0x2A, "Left Shift"},
    {Key::leftAlt, "AltLeft", 0x38, "Left Alt"}, {Key::leftMeta, "MetaLeft", 0xE05B, "Left Meta"},
    {Key::rightControl, "ControlRight", 0xE01D, "Right Ctrl"}, {Key::rightShift, "ShiftRight", 0x36, "Right Shift"},
    {Key::rightAlt, "AltRight", 0xE038, "Right Alt"}, {Key::rightMeta, "MetaRight", 0xE05C, "Right Meta"},
});

[[nodiscard]] constexpr const KeyInfo* info(Key key) {
    for (const auto& entry : keys)
        if (entry.key == key)
            return &entry;
    return nullptr;
}
// From the name in a saved file or in a browser's event. Key::none when nothing has this name.
[[nodiscard]] constexpr Key keyFromCode(std::string_view code) {
    for (const auto& entry : keys)
        if (entry.code == code)
            return entry.key;
    return Key::none;
}
// From the scan code of a Windows key message, with 0xE000 added for an extended key. Print Screen and Pause
// report other codes while Alt or Ctrl is down, and are the same keys here. Raw input swaps two of them: there
// 0x45 is Num Lock, and Pause is 0x1D with the E1 flag.
[[nodiscard]] constexpr Key keyFromScan(std::uint16_t scan) {
    if (scan == 0x54)
        return Key::printScreen;
    if (scan == 0xE046)
        return Key::pause;
    for (const auto& entry : keys)
        if (entry.scan == scan)
            return entry.key;
    return Key::none;
}
} // namespace engine::input
