// Persistent data on the device of the player: host::settings, host::saveOptions and host::picture. Only the file
// with the main loop includes this, after all other headers.
#pragma once

#include "game.hpp"

#include <optional>
#ifdef _WIN32
#include <windows.h>
#else
#include <emscripten/em_js.h>
#endif

#ifndef GAME_ID // "id" in raysynapse.json. Without one the title identifies the saves and must not change.
#define GAME_ID GAME_TITLE
#endif

namespace host {
namespace detail {
inline std::optional<raysynapse::save::Settings> chosen;
inline Game* running = nullptr; // Set by the file with the main loop after createGame.
#ifdef _WIN32
inline HWND window = nullptr; // Null in scripted runs.
#endif
} // namespace detail

raysynapse::save::Settings& settings() {
    if (!detail::chosen)
        detail::chosen.emplace(raysynapse::save::Settings::Options{.game = GAME_ID, .memory = quiet});
    return *detail::chosen;
}
raysynapse::save::Store::Options saveOptions() {
    raysynapse::save::Store::Options out{.game = GAME_ID, .memory = quiet};
#ifndef _WIN32 // On Windows the main loop calls Game::leave when it ends.
    out.leaving = [] {
        if (detail::running)
            detail::running->leave();
    };
#endif
    return out;
}
// Call once per frame.
inline void keepSettings() {
    if (detail::chosen)
        detail::chosen->update();
}
} // namespace host

#ifdef _WIN32
namespace host {
raysynapse::save::Picture picture(unsigned width, unsigned height) {
    raysynapse::save::Picture out;
    RECT rect{};
    if (!detail::window || !GetClientRect(detail::window, &rect) || rect.right <= 0 || rect.bottom <= 0 || !width || !height)
        return out;
    const HDC screen = GetDC(nullptr), whole = CreateCompatibleDC(screen), small = CreateCompatibleDC(screen);
    const HBITMAP all = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
    BITMAPINFO info{};
    info.bmiHeader = {.biSize = sizeof(info.bmiHeader), .biWidth = LONG(width), .biHeight = -LONG(height), .biPlanes = 1, .biBitCount = 32};
    void* bits = nullptr;
    const HBITMAP shrunk = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (screen && whole && small && all && shrunk) {
        const auto before = SelectObject(whole, all), beforeSmall = SelectObject(small, shrunk);
        constexpr UINT clientOnly = 1, withGraphicsCard = 2; // PW_CLIENTONLY and PW_RENDERFULLCONTENT.
        // Crop to the target aspect ratio instead of stretching.
        const LONG w = LONG(std::min<LONGLONG>(rect.right, LONGLONG(rect.bottom) * width / height));
        const LONG h = LONG(std::min<LONGLONG>(rect.bottom, LONGLONG(rect.right) * height / width));
        SetStretchBltMode(small, HALFTONE);
        if (PrintWindow(detail::window, whole, clientOnly | withGraphicsCard) &&
            StretchBlt(small, 0, 0, int(width), int(height), whole, (rect.right - w) / 2, (rect.bottom - h) / 2, w, h, SRCCOPY)) {
            GdiFlush();
            const auto* from = static_cast<const std::uint8_t*>(bits);
            out = {.width = width, .height = height, .pixels = std::vector<std::uint8_t>(std::size_t(width) * height * 4)};
            for (std::size_t i = 0; i < out.pixels.size(); i += 4) // BGRA to RGBA.
                out.pixels[i] = from[i + 2], out.pixels[i + 1] = from[i + 1], out.pixels[i + 2] = from[i], out.pixels[i + 3] = 255;
        }
        SelectObject(whole, before), SelectObject(small, beforeSmall);
    }
    DeleteObject(all), DeleteObject(shrunk);
    DeleteDC(whole), DeleteDC(small), ReleaseDC(nullptr, screen);
    return out;
}
} // namespace host
#else
// clang-format off
EM_JS(int, shrinkView, (unsigned width, unsigned height, unsigned char* to), {
  const view = document.getElementById('view');
  if (!view?.width || !view.height) return 0;
  const context = new OffscreenCanvas(width, height).getContext('2d');
  const scale = Math.max(width / view.width, height / view.height), w = view.width * scale, h = view.height * scale;
  context.imageSmoothingQuality = 'high';
  context.drawImage(view, (width - w) / 2, (height - h) / 2, w, h);
  HEAPU8.set(context.getImageData(0, 0, width, height).data, to);
  return 1;
});
// clang-format on

namespace host {
raysynapse::save::Picture picture(unsigned width, unsigned height) {
    raysynapse::save::Picture out{.width = width, .height = height, .pixels = std::vector<std::uint8_t>(std::size_t(width) * height * 4)};
    return !quiet && width && height && shrinkView(width, height, out.pixels.data()) ? out : raysynapse::save::Picture{};
}
} // namespace host
#endif
