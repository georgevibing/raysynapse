// What a new game keeps on the player's computer, on Windows: settings, where saves go, and the small picture.
#include <cstdio>
#include <string>
#define GAME_TITLE "Kept: \"a test\"?"
#include <windows.h>

#include "../examples/starter/template/host/keep.hpp"

#include <cstdlib>
#include <random>

int main() {
    int failures = 0;
    const auto check = [&](bool good, const char* what) {
        if (!good)
            std::fprintf(stderr, "FAILED: %s\n", what), ++failures;
    };
    // A scripted run keeps nothing.
    host::quiet = true;
    host::settings().set("volume", .5f);
    check(host::settings().write() && host::settings().get("volume", 1.f) == .5f, "a scripted run has settings");
    host::detail::chosen.reset();
    check(!host::settings().has("volume"), "and forgets them");
    check(host::saveOptions().memory && host::picture().pixels.empty(), "it saves nowhere and has no picture");
    host::detail::chosen.reset();
    host::quiet = false;
    // The player's folder.
    host::settings().set("volume", .25f);
    check(host::settings().write(), "the settings are written");
    host::detail::chosen.reset();
    check(host::settings().get("volume", 1.f) == .25f, "and found again");
    host::settings().clear();
    check(host::settings().write(), "and cleared");
    engine::save::Store saves(host::saveOptions());
    const auto folder = saves.folder();
    check(folder.filename() == L"Kept_ _a test__" && folder.parent_path().filename() == L"Saved Games", "a name that Windows takes");
    std::error_code error;
    for (const char* file : {"settings.json", "settings.json.old"})
        std::filesystem::remove(folder / file, error);
    std::filesystem::remove(folder, error); // Only when it is empty.

    // A window with a red left and a blue right half. The picture is wider, so it loses the top and the bottom.
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr), type.lpszClassName = L"KeepTest";
    type.lpfnWndProc = [](HWND window, UINT message, WPARAM w, LPARAM l) -> LRESULT {
        if (message != WM_PAINT && message != WM_PRINTCLIENT)
            return DefWindowProcW(window, message, w, l);
        PAINTSTRUCT paint{};
        const HDC to = message == WM_PAINT ? BeginPaint(window, &paint) : reinterpret_cast<HDC>(w);
        RECT rect{};
        GetClientRect(window, &rect);
        RECT left = rect, right = rect;
        left.right = right.left = rect.right / 2;
        const HBRUSH red = CreateSolidBrush(RGB(255, 0, 0)), blue = CreateSolidBrush(RGB(0, 0, 255));
        FillRect(to, &left, red), FillRect(to, &right, blue);
        DeleteObject(red), DeleteObject(blue);
        if (message == WM_PAINT)
            EndPaint(window, &paint);
        return 0;
    };
    RegisterClassW(&type);
    const HWND window = CreateWindowW(L"KeepTest", L"", WS_POPUP | WS_VISIBLE, 0, 0, 400, 400, nullptr, nullptr, type.hInstance, nullptr);
    UpdateWindow(window);
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        DispatchMessageW(&message);
    host::detail::window = window;
    auto picture = host::picture(32, 18);
    // Windows shows a new window a few frames later, and until then its picture is black.
    for (int i = 0; i < 100 && picture.pixels.size() > 2 && !picture.pixels[0]; ++i)
        Sleep(20), picture = host::picture(32, 18);
    check(picture.width == 32 && picture.height == 18 && picture.pixels.size() == 32 * 18 * 4, "a small picture");
    if (picture.pixels.size() == 32 * 18 * 4) {
        const auto* left = &picture.pixels[(9 * 32 + 4) * 4];
        const auto* right = &picture.pixels[(9 * 32 + 28) * 4];
        check(left[0] > 200 && left[2] < 50 && left[3] == 255, "red on the left");
        check(right[0] < 50 && right[2] > 200 && right[3] == 255, "blue on the right");
    }
    DestroyWindow(window);
    if (!failures)
        std::puts("Kept things passed");
    return failures;
}
