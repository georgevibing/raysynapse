#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "relay.hpp"
#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <windows.h>
#include <windowsx.h>

namespace {
using Clock = std::chrono::steady_clock;

std::filesystem::path exeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0)
            throw std::runtime_error("Cannot locate Relay");
        if (n < buf.size()) {
            buf.resize(n);
            return std::filesystem::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring toWide(const std::string& s) {
    int n = s.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n > 0 ? static_cast<size_t>(n) : 0u, L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

int mapKey(WPARAM wp, LPARAM lp) {
    const UINT sc = (static_cast<UINT>(lp) >> 16) & 0xFFu;
    if (wp == VK_OEM_3 || (sc == 0x29u && !(lp & (1LL << 24))))
        return 192;
    if (wp == VK_SPACE || wp == VK_TAB || (wp >= 'A' && wp <= 'Z') || (wp >= '0' && wp <= '9'))
        return static_cast<int>(wp);
    return 0;
}

bool clientRect(HWND hwnd, RECT& rc) {
    return GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top;
}

struct Host {
    HWND hwnd = nullptr;
    Relay* app = nullptr;
    std::filesystem::path rigs[2];
    int active = 0, lastX = 0, lastY = 0;
    bool focused = false, dragging = false, flightLocked = false, cursorHidden = false, quit = false;
    std::string notice, lastTitle;
    Clock::time_point noticeUntil{};
    bool resetClock = false;

    void setNotice(const std::string& msg) noexcept {
        try {
            notice = msg.empty() ? "Load rejected" : msg;
            noticeUntil = Clock::now() + std::chrono::seconds(3);
        } catch (...) {
        }
    }
    template <class F> void safe(F&& f) noexcept {
        try {
            f();
        } catch (const std::exception& e) {
            setNotice(e.what());
        } catch (...) {
            setNotice("Relay error");
        }
    }
    bool flying() noexcept {
        bool v = false;
        safe([&] { v = app && app->flying(); });
        return v;
    }
    void unlockFlight() noexcept {
        if (flightLocked) {
            ClipCursor(nullptr);
            flightLocked = false;
        }
        if (cursorHidden) {
            ShowCursor(TRUE);
            cursorHidden = false;
        }
    }
    void endDrag() noexcept {
        if (dragging) {
            dragging = false;
            ReleaseCapture();
        }
    }
    void onBlur() noexcept {
        endDrag();
        unlockFlight();
        safe([&] {
            if (app)
                app->blur();
        });
    }
    void syncFlight(bool force) noexcept {
        RECT rc{};
        if (!focused || !clientRect(hwnd, rc) || !flying()) {
            unlockFlight();
            return;
        }
        if (flightLocked && !force)
            return;
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom},
            c{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
        ClientToScreen(hwnd, &tl);
        ClientToScreen(hwnd, &br);
        ClientToScreen(hwnd, &c);
        RECT sr{tl.x, tl.y, br.x, br.y};
        if (!flightLocked && !force) {
            POINT cur{};
            if (!GetCursorPos(&cur) || !PtInRect(&sr, cur))
                return;
        }
        endDrag();
        ClipCursor(&sr);
        if (!cursorHidden) {
            ShowCursor(FALSE);
            cursorHidden = true;
        }
        const bool entering = !flightLocked;
        flightLocked = true;
        SetCursorPos(c.x, c.y);
        if (entering) {
            MSG m{};
            while (PeekMessageW(&m, hwnd, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE)) {
            }
        }
    }
    void updateTitle() noexcept {
        safe([&] {
            const std::string st = app ? app->status() : std::string{};
            std::string head = st;
            if (!notice.empty() && Clock::now() < noticeUntil)
                head = (st.empty() || st == notice) ? notice : (notice + " | " + st);
            const std::string title = "Relay | " + (head.empty() ? "" : head + " | ") +
                                      "Space:Blend P:Pause J/L:Step U:Reload Shift+U:Keep Tab:Rig "
                                      "C:Cache R:Reset B:Lamp 1/2:Preset `:Fly WASD/QE Esc:Quit";
            if (title != lastTitle) {
                lastTitle = title;
                SetWindowTextW(hwnd, toWide(title).c_str());
            }
        });
    }
    void loadRig(int idx, bool keepPlayback) noexcept {
        safe([&] {
            if (app->load(rigs[idx], keepPlayback)) {
                active = idx;
                notice.clear();
            } else
                setNotice(app->status());
        });
        resetClock = true; // A synchronous upload or a rejected edit must not advance the old clock.
        syncFlight(false);
        updateTitle();
    }
    void onMouseMove(int x, int y, WPARAM wp) noexcept {
        if (flightLocked) {
            RECT rc{};
            if (!clientRect(hwnd, rc))
                return;
            const int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
            if (x == cx && y == cy)
                return;
            POINT c{cx, cy};
            ClientToScreen(hwnd, &c);
            SetCursorPos(c.x, c.y);
            safe([&] { app->look(static_cast<float>(x - cx), static_cast<float>(y - cy)); });
        } else if (focused && flying()) {
            syncFlight(true);
        } else if (dragging) {
            if (!(wp & MK_LBUTTON)) {
                endDrag();
                return;
            }
            if (x != lastX || y != lastY) {
                const int dx = x - lastX, dy = y - lastY;
                lastX = x;
                lastY = y;
                safe([&] { app->look(static_cast<float>(dx), static_cast<float>(dy)); });
            }
        }
    }
};

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return TRUE;
    }
    auto* h = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT) {
        ValidateRect(hwnd, nullptr);
        return 0;
    }
    if (msg == WM_CLOSE) {
        if (h) {
            h->quit = true;
            h->unlockFlight();
            h->endDrag();
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        if (h) {
            h->quit = true;
            h->unlockFlight();
            h->dragging = false;
        }
        PostQuitMessage(0);
        return 0;
    }
    if (!h || !h->app)
        return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:
        h->focused = true;
        h->syncFlight(false);
        return 0;
    case WM_KILLFOCUS:
        h->focused = false;
        h->onBlur();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            h->focused = false;
            h->onBlur();
        }
        break;
    case WM_CANCELMODE:
    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP:
        h->onBlur();
        break;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lp) != hwnd)
            h->dragging = false;
        return 0;
    case WM_SIZE:
    case WM_MOVE:
        if (h->flightLocked)
            h->syncFlight(true);
        break;
    case WM_KEYDOWN: {
        if (lp & (1LL << 30))
            return 0;
        if (wp == VK_ESCAPE) {
            h->quit = true;
            h->unlockFlight();
            h->endDrag();
            return 0;
        }
        const bool mod = ((GetKeyState(VK_CONTROL) | GetKeyState(VK_MENU)) & 0x8000) != 0;
        if (mod)
            break;
        if (wp == 'U' || wp == VK_TAB) {
            const bool keepPlayback = wp == 'U' && (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            h->loadRig(wp == 'U' ? h->active : 1 - h->active, keepPlayback);
            return 0;
        }
        if (int vk = mapKey(wp, lp); vk && vk != 'U' && vk != VK_TAB) {
            h->safe([&] { h->app->key(vk, true); });
            h->syncFlight(vk == 192);
            h->updateTitle();
            return 0;
        }
        break;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (int vk = mapKey(wp, lp); vk && vk != 'U' && vk != VK_TAB) {
            h->safe([&] { h->app->key(vk, false); });
            h->syncFlight(false);
            if (msg == WM_KEYUP)
                return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (h->flying()) {
            if (h->focused)
                h->syncFlight(true);
            return 0;
        }
        h->dragging = true;
        h->lastX = GET_X_LPARAM(lp);
        h->lastY = GET_Y_LPARAM(lp);
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP:
        h->endDrag();
        return 0;
    case WM_MOUSEMOVE:
        h->onMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), wp);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

int main() try {
    const auto base = exeDir();
    Host host{nullptr, nullptr, {base / L"relay.rig", base / L"spare.rig"}};
    WNDCLASSEXW wc{sizeof(wc),
                   0,
                   wndProc,
                   0,
                   0,
                   GetModuleHandleW(nullptr),
                   nullptr,
                   LoadCursorW(nullptr, IDC_ARROW),
                   nullptr,
                   nullptr,
                   L"RelayHostWindow",
                   nullptr};
    if (!RegisterClassExW(&wc)) {
        std::cerr << "Relay: RegisterClassExW failed\n";
        return 1;
    }
    RECT rc{0, 0, 1440, 810};
    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
    HWND hwnd =
        CreateWindowExW(0, wc.lpszClassName, L"Relay", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                        rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, &host);
    if (!hwnd) {
        std::cerr << "Relay: CreateWindowExW failed\n";
        return 1;
    }
    host.hwnd = hwnd;
    int exitCode = 0;
    try {
        const bool ok = clientRect(hwnd, rc);
        Relay app(base / L"shaders", static_cast<void*>(hwnd),
                  ok ? static_cast<unsigned>(rc.right - rc.left) : 1440u,
                  ok ? static_cast<unsigned>(rc.bottom - rc.top) : 810u);
        host.app = &app;
        struct Detach {
            Host& h;
            ~Detach() {
                h.app = nullptr;
                h.unlockFlight();
                h.endDrag();
            }
        } detach{host};
        if (!app.load(host.rigs[0]))
            throw std::runtime_error(app.status());
        ShowWindow(hwnd, SW_SHOW);
        host.focused = (GetFocus() == hwnd);
        for (auto prev = Clock::now(); !host.quit;) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    host.quit = true;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (host.quit)
                break;
            if (host.flying() != host.flightLocked)
                host.syncFlight(false);
            if (!clientRect(hwnd, rc)) {
                Sleep(16);
                prev = Clock::now();
                continue;
            }
            const auto now = Clock::now();
            const double dt = host.resetClock ? 0. : std::chrono::duration<double>(now - prev).count();
            host.resetClock = false;
            prev = now;
            app.frame(dt > 0.0 ? dt : 0.0, static_cast<unsigned>(rc.right - rc.left),
                      static_cast<unsigned>(rc.bottom - rc.top));
            host.updateTitle();
        }
    } catch (const std::exception& e) {
        std::cerr << "Relay: " << e.what() << "\n";
        exitCode = 1;
    } catch (...) {
        std::cerr << "Relay: unknown error\n";
        exitCode = 1;
    }
    if (IsWindow(hwnd))
        DestroyWindow(hwnd);
    return exitCode;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
