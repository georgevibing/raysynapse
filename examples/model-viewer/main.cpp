#ifdef MODEL_VIEWER_RUN_TESTS

#include "tests.hpp"

int main() {
    return model_viewer::runTests();
}

#elif defined(__EMSCRIPTEN__)

#include "viewer.hpp"
#include <emscripten/emscripten.h>
#include <exception>
#include <string>

namespace {

std::string g_fallbackError;

model_viewer::Viewer& webViewer() {
    static model_viewer::Viewer viewer("/shaders");
    return viewer;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE int rs_load(int useExample) {
    try {
        g_fallbackError.clear();
        const char* path = useExample != 0 ? "/example.pack" : "/input.pack";
        return webViewer().load(path) ? 1 : 0;
    } catch (const std::exception& e) {
        g_fallbackError = e.what();
        return 0;
    } catch (...) {
        g_fallbackError = "Unexpected error in rs_load";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE const char* rs_error() {
    try {
        if (!g_fallbackError.empty())
            return g_fallbackError.c_str();
        return webViewer().error().c_str();
    } catch (...) {
        return g_fallbackError.c_str();
    }
}

EMSCRIPTEN_KEEPALIVE int rs_draw(int widthPx, int heightPx, float yawRad, float pitchRad, float zoomFactor,
                                 float lightAzimuthRad, int qualityIndex) {
    try {
        g_fallbackError.clear();
        return webViewer().drawWeb(widthPx, heightPx, yawRad, pitchRad, zoomFactor, lightAzimuthRad,
                                   qualityIndex)
                   ? 1
                   : 0;
    } catch (const std::exception& e) {
        g_fallbackError = e.what();
        return 0;
    } catch (...) {
        g_fallbackError = "Unexpected error in rs_draw";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE void rs_fly(float dx, float dy, float dz) {
    try {
        webViewer().camera.webFly(dx, dy, dz);
    } catch (...) {
    }
}

} // extern "C"

#else

#include "viewer.hpp"
#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

std::filesystem::path executableDirectory() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        throw std::runtime_error("Cannot locate model-viewer executable directory");
    return std::filesystem::path(path.data()).parent_path();
}

void printUsage() {
    std::puts(
        "Usage: model-viewer.exe [optional.pack] [--capture path.png] [--quality low|standard|high]\n"
        "                        [--no-shadows] [--benchmark]\n"
        "\n"
        "Options:\n"
        "  --capture path.png          Render offscreen at default pose and save PNG\n"
        "  --quality low|standard|high Select render edge and shadow budget (default: standard)\n"
        "  --no-shadows                Disable directional shadows as a matched-lighting control\n"
        "  --benchmark                 Requires --capture; run 12 warm + 60 timed CPU submission draws\n"
        "\n"
        "Controls:\n"
        "  Left drag       Orbit model\n"
        "  Right drag      Rotate key light\n"
        "  Mouse wheel     Zoom (or adjust speed in free flight)\n"
        "  Space           Toggle key light animation\n"
        "  R               Reset camera and light\n"
        "  Backtick (`)    Toggle free flight (mouse look, WASD, E/Q, Shift fast, C slow, Tab cursor)\n"
        "  Escape          Quit");
}

class NativeWindow {
  public:
    static constexpr unsigned kDefaultWidth = 1280u;
    static constexpr unsigned kDefaultHeight = 720u;

    HWND handle = nullptr;
    bool done = false;

    NativeWindow() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW wc{};
        wc.lpfnWndProc = &NativeWindow::windowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"RaySynapseModelViewer";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            throw std::runtime_error("Cannot register viewer window class");

        RECT rect{0, 0, static_cast<LONG>(kDefaultWidth), static_cast<LONG>(kDefaultHeight)};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        handle = CreateWindowExW(0, wc.lpszClassName, L"RaySynapse Model Viewer", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                 nullptr, nullptr, wc.hInstance, this);
        if (!handle)
            throw std::runtime_error("Cannot create viewer window");
    }

    ~NativeWindow() {
        releaseFlightCursor();
        if (handle)
            DestroyWindow(handle);
    }

    NativeWindow(const NativeWindow&) = delete;
    NativeWindow& operator=(const NativeWindow&) = delete;

    [[nodiscard]] model_viewer::RenderExtent clientExtent() const noexcept {
        RECT r{};
        if (!handle || !GetClientRect(handle, &r) || r.right <= 0 || r.bottom <= 0)
            return {0u, 0u};
        return {static_cast<unsigned>(r.right), static_cast<unsigned>(r.bottom)};
    }

    void run(model_viewer::Viewer& targetViewer) {
        viewer = &targetViewer;
        updateTitle();
        ShowWindow(handle, SW_SHOW);
        UpdateWindow(handle);

        const auto startTime = Clock::now();
        auto lastFrame = startTime;

        while (!done) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    done = true;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (done)
                break;

            const auto ext = clientExtent();
            if (IsIconic(handle) || ext.width == 0 || ext.height == 0) {
                WaitMessage();
                lastFrame = Clock::now();
                continue;
            }

            if (clipped) {
                const LONG w = static_cast<LONG>(ext.width);
                const LONG h = static_cast<LONG>(ext.height);
                if (mousePos.x < w / 4 || mousePos.x >= (3 * w) / 4 || mousePos.y < h / 4 ||
                    mousePos.y >= (3 * h) / 4) {
                    recenterCursor();
                }
            }

            const auto now = Clock::now();
            const float dt =
                skipDelta ? 0.0f : std::min(0.05f, std::chrono::duration<float>(now - lastFrame).count());
            skipDelta = false;
            lastFrame = now;

            auto axis = [&](int posKey, int negKey) -> float {
                return static_cast<float>(held[static_cast<size_t>(posKey)] ? 1 : 0) -
                       static_cast<float>(held[static_cast<size_t>(negKey)] ? 1 : 0);
            };
            const float rightAxis = axis('D', 'A');
            const float upAxis = axis('E', 'Q');
            const float forwardAxis = axis('W', 'S');
            viewer->camera.stepNative(dt, viewer->modelBounds(), rightAxis, upAxis, forwardAxis,
                                      held[VK_SHIFT], held['C'] || held[VK_CONTROL]);

            const float elapsed = std::chrono::duration<float>(now - startTime).count();
            viewer->drawNative(ext.width, ext.height, elapsed);
        }

        releaseFlightCursor();
        viewer = nullptr;
    }

  private:
    model_viewer::Viewer* viewer = nullptr;
    std::array<bool, 256> held{};
    POINT mousePos{};
    bool draggingOrbit = false;
    bool draggingLight = false;
    bool trackingMouse = false;
    bool clipped = false;
    bool cursorReleased = false;
    bool skipDelta = false;

    void updateTitle() const {
        if (!handle || !viewer)
            return;
        if (viewer->camera.isFlying()) {
            const auto speed = viewer->camera.flightSpeedScale();
            const std::wstring title =
                cursorReleased
                    ? L"RaySynapse Model Viewer  |  Free flight (cursor free: click or Tab to look, ` orbit)"
                    : std::format(L"RaySynapse Model Viewer  |  Free flight ({:.2f}x)  |  "
                                  L"` orbit, mouse look, WASD/EQ, wheel speed, Tab cursor, R reset, Esc quit",
                                  speed);
            SetWindowTextW(handle, title.c_str());
            return;
        }
        const std::wstring title =
            viewer->camera.animateKey
                ? L"RaySynapse Model Viewer  |  Drag orbit, wheel zoom, Space stop light, R reset, ` fly"
                : L"RaySynapse Model Viewer  |  Drag orbit, wheel zoom, Space light, R reset, ` fly, Esc "
                  L"quit";
        SetWindowTextW(handle, title.c_str());
    }

    [[nodiscard]] bool flightLooking() const noexcept {
        return handle && viewer && viewer->camera.isFlying() && !cursorReleased && GetFocus() == handle &&
               !IsIconic(handle);
    }

    void releaseFlightCursor() noexcept {
        trackingMouse = false;
        if (clipped) {
            ClipCursor(nullptr);
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            clipped = false;
        }
    }

    void recenterCursor() noexcept {
        RECT area{};
        if (!handle || !GetClientRect(handle, &area) || area.right <= 0 || area.bottom <= 0)
            return;
        const POINT center{area.right / 2, area.bottom / 2};
        POINT screen = center;
        if (ClientToScreen(handle, &screen) && SetCursorPos(screen.x, screen.y)) {
            mousePos = center;
            trackingMouse = true;
        }
    }

    void engageFlightCursor() noexcept {
        releaseFlightCursor();
        if (!flightLooking())
            return;
        RECT area{};
        if (!GetClientRect(handle, &area) || area.right <= 0 || area.bottom <= 0)
            return;
        RECT bounds = area;
        MapWindowPoints(handle, nullptr, reinterpret_cast<POINT*>(&bounds), 2);
        if (!ClipCursor(&bounds))
            return;
        clipped = true;
        SetCursor(nullptr);
        recenterCursor();
    }

    void clearInput() noexcept {
        held.fill(false);
        draggingOrbit = false;
        draggingLight = false;
        trackingMouse = false;
        skipDelta = true;
        if (GetCapture() == handle)
            ReleaseCapture();
    }

    void onKeyDown(WPARAM key, LPARAM data) {
        if (!viewer)
            return;
        const bool repeated = (data & (1u << 30)) != 0;
        const bool isBacktick = (key == VK_OEM_3) || (((data >> 16) & 0xff) == 0x29);

        if (key == VK_ESCAPE) {
            done = true;
            return;
        }
        if (isBacktick) {
            if (repeated)
                return;
            const auto ext = clientExtent();
            const float aspect = (ext.width > 0 && ext.height > 0)
                                     ? static_cast<float>(ext.width) / static_cast<float>(ext.height)
                                     : 16.0f / 9.0f;
            viewer->camera.toggleNativeFlight(viewer->modelBounds(), aspect);
            cursorReleased = false;
            clearInput();
            if (viewer->camera.isFlying())
                engageFlightCursor();
            else
                releaseFlightCursor();
            updateTitle();
            return;
        }
        if (key == VK_TAB && viewer->camera.isFlying()) {
            if (repeated)
                return;
            cursorReleased = !cursorReleased;
            clearInput();
            if (cursorReleased)
                releaseFlightCursor();
            else
                engageFlightCursor();
            updateTitle();
            return;
        }
        if (key == 'R') {
            if (repeated)
                return;
            viewer->camera.resetAll();
            cursorReleased = false;
            clearInput();
            releaseFlightCursor();
            updateTitle();
            return;
        }
        if (key == VK_SPACE) {
            if (repeated)
                return;
            viewer->camera.animateKey = !viewer->camera.animateKey;
            updateTitle();
            return;
        }
        if (key < held.size())
            held[key] = true;
    }

    void onMouseMove(POINT next) {
        if (!viewer)
            return;
        if (viewer->camera.isFlying()) {
            if (!flightLooking())
                return;
            if (trackingMouse) {
                const float dx = static_cast<float>(next.x - mousePos.x);
                const float dy = static_cast<float>(next.y - mousePos.y);
                if (dx != 0.0f || dy != 0.0f)
                    viewer->camera.lookFlight(dx, dy);
            }
            mousePos = next;
            trackingMouse = true;
            return;
        }
        if (draggingOrbit || draggingLight) {
            const float dx = static_cast<float>(next.x - mousePos.x);
            const float dy = static_cast<float>(next.y - mousePos.y);
            if (draggingOrbit)
                viewer->camera.orbitDrag(dx, dy);
            if (draggingLight)
                viewer->camera.dragLight(dx);
            mousePos = next;
        }
    }

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<NativeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(hwnd, msg, wParam, lParam);

        switch (msg) {
        case WM_CLOSE:
            self->done = true;
            return 0;
        case WM_KEYDOWN:
            self->onKeyDown(wParam, lParam);
            return 0;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (wParam < self->held.size())
                self->held[wParam] = false;
            return 0;
        case WM_LBUTTONDOWN:
            if (self->viewer) {
                if (self->viewer->camera.isFlying()) {
                    if (self->cursorReleased) {
                        self->cursorReleased = false;
                        self->engageFlightCursor();
                        self->updateTitle();
                    }
                } else {
                    self->draggingOrbit = true;
                    self->mousePos = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_LBUTTONUP:
            self->draggingOrbit = false;
            if (!self->draggingLight && GetCapture() == hwnd)
                ReleaseCapture();
            return 0;
        case WM_RBUTTONDOWN:
            if (self->viewer && !self->viewer->camera.isFlying()) {
                self->draggingLight = true;
                self->mousePos = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                SetCapture(hwnd);
            }
            return 0;
        case WM_RBUTTONUP:
            self->draggingLight = false;
            if (!self->draggingOrbit && GetCapture() == hwnd)
                ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            self->draggingOrbit = false;
            self->draggingLight = false;
            return 0;
        case WM_MOUSEMOVE:
            self->onMouseMove({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            return 0;
        case WM_MOUSEWHEEL:
            if (self->viewer) {
                const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / static_cast<float>(WHEEL_DELTA);
                self->viewer->camera.adjustZoom(notches);
                if (self->viewer->camera.isFlying())
                    self->updateTitle();
            }
            return 0;
        case WM_SETFOCUS:
        case WM_EXITSIZEMOVE:
        case WM_EXITMENULOOP:
            self->engageFlightCursor();
            return 0;
        case WM_KILLFOCUS:
        case WM_ENTERSIZEMOVE:
        case WM_ENTERMENULOOP:
            self->clearInput();
            self->releaseFlightCursor();
            return 0;
        case WM_SETCURSOR:
            if (self->clipped && LOWORD(lParam) == HTCLIENT) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
};

} // namespace

int main(int argc, char** argv) try {
    const auto opts = model_viewer::parseCli(argc, argv);
    if (opts.showHelp) {
        printUsage();
        return 0;
    }

    const auto exeDir = executableDirectory();
    const auto packPath = opts.packPath.empty() ? (exeDir / "example.pack") : opts.packPath;
    const auto shaderDir = exeDir / "shaders";

    if (!opts.capturePath.empty()) {
        const auto profile = model_viewer::budgetProfile(opts.qualityIndex);
        const unsigned captureWidth = profile.maxRenderEdge;
        const unsigned captureHeight = (profile.maxRenderEdge * 9u) / 16u;
        model_viewer::Viewer viewer(shaderDir, nullptr, opts.qualityIndex, captureWidth, captureHeight);
        viewer.setShadows(opts.shadows);
        if (!viewer.load(packPath))
            throw std::runtime_error(viewer.error());
        if (opts.benchmark) {
            constexpr unsigned kWarmFrames = 12u;
            constexpr unsigned kTimedFrames = 60u;
            constexpr float kStepRad = (2.0f * std::numbers::pi_v<float>) / static_cast<float>(kTimedFrames);
            const float originalLight = viewer.camera.lightAzimuth;
            std::cout << "Adapter: " << viewer.adapter() << '\n';
            for (unsigned i = 0; i < kWarmFrames; ++i) {
                viewer.camera.lightAzimuth = originalLight + static_cast<float>(i) * kStepRad;
                viewer.drawNative(captureWidth, captureHeight, 0.0f);
            }
            std::vector<double> frameMs;
            frameMs.reserve(kTimedFrames);
            for (unsigned i = 0; i < kTimedFrames; ++i) {
                viewer.camera.lightAzimuth = originalLight + static_cast<float>(i) * kStepRad;
                const auto t0 = Clock::now();
                viewer.drawNative(captureWidth, captureHeight, 0.0f);
                const auto t1 = Clock::now();
                frameMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            }
            const auto stats = model_viewer::summarizeBenchmarkMs(frameMs);
            std::cout << std::format(
                "CPU submission elapsed wall time ({} frames, {}x{}, quality={}, shadows={}): "
                "p50={:.3f} ms p95={:.3f} ms p99={:.3f} ms\n",
                kTimedFrames, viewer.width(), viewer.height(), profile.name, opts.shadows ? "on" : "off",
                stats.p50Ms, stats.p95Ms, stats.p99Ms);
            viewer.camera.lightAzimuth = originalLight;
            viewer.drawNative(captureWidth, captureHeight, 0.0f);
            viewer.capture(opts.capturePath);
            return 0;
        }
        viewer.drawNative(captureWidth, captureHeight, 0.0f);
        viewer.capture(opts.capturePath);
        std::cout << "Adapter: " << viewer.adapter() << '\n';
        return 0;
    }

    NativeWindow window;
    const auto initialExtent = window.clientExtent();
    const unsigned startW = initialExtent.width > 0 ? initialExtent.width : NativeWindow::kDefaultWidth;
    const unsigned startH = initialExtent.height > 0 ? initialExtent.height : NativeWindow::kDefaultHeight;

    // Declare Viewer after NativeWindow so Pipeline (swap chain) is destroyed before HWND.
    model_viewer::Viewer viewer(shaderDir, window.handle, opts.qualityIndex, startW, startH);
    viewer.setShadows(opts.shadows);
    if (!viewer.load(packPath))
        throw std::runtime_error(viewer.error());
    std::cout << "Adapter: " << viewer.adapter() << '\n';
    window.run(viewer);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "model-viewer: " << e.what() << '\n';
    return 1;
}

#endif
