// Sends synthetic messages to a real window.
#include "input.hpp"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cmath>
#include <cstdio>

namespace {
using namespace raysynapse::input;
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok)
        ++failures, std::fprintf(stderr, "FAILED: %s\n", what);
}
enum class Do { move, look, jump, fire, zoom, crouch, back, alt };

void pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}
LPARAM key(unsigned scan, bool extended = false, bool again = false, bool up = false) {
    return LPARAM(1u | scan << 16 | unsigned(extended) << 24 | unsigned(again || up) << 30 | unsigned(up) << 31);
}
int heard = 0;
LRESULT CALLBACK game(HWND handle, UINT message, WPARAM first, LPARAM second) {
    heard += message == WM_KEYDOWN;
    return DefWindowProcW(handle, message, first, second);
}
} // namespace

int main() {
    WNDCLASSW type{};
    type.lpfnWndProc = game;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"InputTest";
    RegisterClassW(&type);
    const HWND window = CreateWindowW(type.lpszClassName, L"Input test", WS_OVERLAPPEDWINDOW, 100, 100, 640, 480, nullptr, nullptr, type.hInstance, nullptr);
    check(window != nullptr, "a window");
    {
        Devices devices({.window = window});
        Actions input(devices, {{Do::move, "move", Type::stick, {wasd, arrows, Pad::leftStick}},
                                {Do::look, "look", Type::look, {Mouse::move, Mouse::drag, Touch::look}},
                                {Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap}},
                                {Do::fire, "fire", Type::button, {Mouse::left}},
                                {Do::zoom, "zoom", Type::axis, {Mouse::wheel}},
                                {Do::crouch, "crouch", Type::button, {Key::leftControl, Key::rightControl}},
                                {Do::back, "back", Type::button, {Mouse::back}},
                                {Do::alt, "alt", Type::button, {Key::rightAlt}}});
        const auto frame = [&] { pump(), devices.poll(), input.update(); };
        frame();
        SendMessageW(window, WM_CHAR, 'x', 1);
        frame();
        check(devices.typed().empty(), "nobody asked for text");
        devices.write(true);
        for (const WPARAM unit : {WPARAM('a'), WPARAM(0xE9), WPARAM(0xD83D), WPARAM(0xDE00), WPARAM('\b'), WPARAM('\r'), WPARAM(27)})
            SendMessageW(window, WM_CHAR, unit, 1);
        frame();
        check(devices.typed() == "a\xC3\xA9\xF0\x9F\x98\x80\b\n", "text as the keyboard makes it");
        frame();
        check(devices.typed().empty(), "each letter once");
        devices.write(false);
        SendMessageW(window, WM_KEYDOWN, 'W', key(0x11));
        SendMessageW(window, WM_KEYDOWN, VK_RIGHT, key(0x4D, true));
        frame();
        check(std::abs(input.stick(Do::move).x - .7071f) < .001f && input.stick(Do::move).y > .7f, "W and the right arrow walk");
        check(heard == 2, "the game hears its messages too");
        SendMessageW(window, WM_KEYUP, 'W', key(0x11, false, false, true));
        SendMessageW(window, WM_KEYUP, VK_RIGHT, key(0x4D, true, false, true));
        SendMessageW(window, WM_KEYDOWN, VK_SPACE, key(0x39));
        SendMessageW(window, WM_KEYDOWN, VK_SPACE, key(0x39, false, true));
        SendMessageW(window, WM_KEYUP, VK_SPACE, key(0x39, false, false, true));
        frame();
        check(input.presses(Do::jump) == 1 && input.released(Do::jump) && input.stick(Do::move) == glm::vec2(0), "a short press is heard once");
        SendMessageW(window, WM_KEYDOWN, VK_CONTROL, key(0x1D, true));
        frame();
        check(input.down(Do::crouch), "the right Ctrl");
        SendMessageW(window, WM_KILLFOCUS, 0, 0);
        frame();
        check(!input.down(Do::crouch) && input.cancelled(Do::crouch) && !input.released(Do::crouch), "another window lets go");
        SendMessageW(window, WM_KEYDOWN, VK_CONTROL, key(0x1D, true, true));
        frame();
        check(!input.down(Do::crouch), "a key that is still held from another window starts nothing");
        SendMessageW(window, WM_KEYUP, VK_CONTROL, key(0x1D, true, false, true));

        // AltGr as Windows sends it. The two have the same time, or almost.
        PostMessageW(window, WM_KEYDOWN, VK_CONTROL, key(0x1D));
        PostMessageW(window, WM_SYSKEYDOWN, VK_MENU, key(0x38, true));
        frame();
        check(input.down(Do::alt) && !input.down(Do::crouch), "AltGr is no left Ctrl");
        SendMessageW(window, WM_SYSKEYUP, VK_MENU, key(0x38, true, false, true));
        check(SendMessageW(window, WM_SYSCOMMAND, SC_KEYMENU, 0) == 0, "Alt opens no menu");

        SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(100, 100));
        devices.poll(), input.update(); // Without the messages: the real pointer is elsewhere, and Windows says so.
        check(devices.pointer() == glm::vec2(100, 100) && input.look(Do::look) == glm::vec2(0), "the mouse points");
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 100));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(150, 75));
        frame();
        const auto turned = input.look(Do::look);
        check(input.down(Do::fire) && turned.x > .05f && std::abs(turned.y / turned.x - .5f) < .001f, "and drags");
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(150, 75));
        SendMessageW(window, WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON1, XBUTTON1), MAKELPARAM(150, 75));
        SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, 60), 0);
        frame();
        check(input.released(Do::fire) && input.down(Do::back) && std::abs(input.change(Do::zoom)) > 0, "the back button and half a notch");
        SendMessageW(window, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), MAKELPARAM(150, 75));
        frame();

        check(!devices.label(Key::w).empty() && devices.label(Key::leftShift) == "Left Shift", "labels");
        std::printf("The key right of Tab shows %s\n", devices.label(Key::q).c_str());
        for (const auto& device : devices.list())
            std::printf("Found %s\n", device.name.c_str());

        // The capture needs the foreground window, which a CI machine does not always grant.
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        SetFocus(window);
        devices.capture(true);
        frame();
        if (devices.captured()) {
            Sleep(100);
            for (int i = 0; i < 10; ++i) {
                INPUT step{.type = INPUT_MOUSE};
                step.mi.dx = 7, step.mi.dy = -3, step.mi.dwFlags = MOUSEEVENTF_MOVE;
                SendInput(1, &step, sizeof(step));
            }
            Sleep(100);
            glm::vec2 moved{0};
            frame();
            for (const auto& event : devices.events())
                if (event.control == Control(Mouse::move))
                    moved += event.value;
            std::printf("Raw mouse: %g %g\n", double(moved.x), double(moved.y));
            check(moved.x > 0 && moved.y > 0 && !devices.pointer(), "the held mouse turns the camera");
            devices.capture(false);
            check(!devices.captured(), "and is given back");
        } else
            std::puts("The window did not come to the front, so the held mouse was not tried");
        DestroyWindow(window); // Before the devices, which is a valid order for an application.
        devices.poll();
    }
    {
        const Devices none({.window = nullptr});
        check(none.list().size() == 3, "without a window there are still devices to post to");
    }
    if (failures)
        return std::fprintf(stderr, "%d window checks failed\n", failures), 1;
    std::puts("Window checks passed");
}
