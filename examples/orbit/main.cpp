// SPDX-License-Identifier: MIT
// Tidal Relay hosts. Owns the window or canvas bridge, input, timing, smoke
// runs and captures. Play lives in rules.hpp and drawing in tidal.hpp.
#include "tidal.hpp"
#include "soak.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#include <windows.h>
#include <windowsx.h>
#endif

namespace host {
namespace fs = std::filesystem;
constexpr unsigned minExtent = 16, maxExtent = 8192, maxSmoke = 100000, scoringSmoke = 900;
constexpr std::uint32_t defaultSeed = 0x71de1;

// Shared with web/orbit.mjs. Steer is held and touch lasts. All other bits are press edges.
enum Press : unsigned { dash = 1, start = 2, restart = 4, pause = 8, fly = 16, steer = 32, touch = 64 };

float finite(float v, float fallback = 0) {
    return std::isfinite(v) ? v : fallback;
}
tidal::Controls makeControls(glm::vec2 move, float rise, glm::vec2 look, glm::vec2 cursor, unsigned bits) {
    tidal::Controls out;
    out.input.move = {std::clamp(finite(move.x), -1.f, 1.f), std::clamp(finite(move.y), -1.f, 1.f)};
    out.input.dash = (bits & dash) != 0;
    out.input.start = (bits & start) != 0;
    out.input.restart = (bits & restart) != 0;
    out.input.pause = (bits & pause) != 0;
    out.fly = (bits & fly) != 0;
    out.steer = (bits & steer) != 0;
    out.touch = (bits & touch) != 0;
    out.rise = std::clamp(finite(rise), -1.f, 1.f);
    out.look = {std::clamp(finite(look.x), -3.f, 3.f), std::clamp(finite(look.y), -3.f, 3.f)};
    out.cursor = {std::clamp(finite(cursor.x, .5f), 0.f, 1.f), std::clamp(finite(cursor.y, .5f), 0.f, 1.f)};
    return out;
}
void checkExtent(unsigned width, unsigned height) {
    if (width < minExtent || height < minExtent || width > maxExtent || height > maxExtent)
        throw std::invalid_argument("Choose a size from 16 to 8192 pixels per side. Received " + std::to_string(width) +
                                    "x" + std::to_string(height));
}
raysynapse::gpu::Config makeConfig(unsigned width, unsigned height, fs::path shaders, void* window, bool vsync,
                               bool debug) {
    raysynapse::gpu::Config config{
        .width = width, .height = height, .shaderDirectory = std::move(shaders), .window = window};
    config.canvas = "#view";
    config.vsync = vsync;
    config.debug = debug;
    return config;
}
// Frame 0 shows the title. The pilot then uses ordinary input at 1/60 second.
void smokeFrame(tidal::Game& game, unsigned index, unsigned width, unsigned height) {
    tidal::Controls controls;
    controls.autopilot = index > 0;
    game.frame(controls, 1.f / 60, width, height);
}
// Empty unless a run long enough to score never delivered a buoy.
std::string smokeProblem(const tidal::Game& game, unsigned total) {
    if (total < scoringSmoke || game.rules().totalRescued > 0)
        return {};
    return "The scripted tug delivered no buoy in " + std::to_string(total) + " frames. " + game.status();
}
int soakFrame(Soak& run, tidal::Game& game) {
    return run.step([&](float dt, unsigned width, unsigned height) {
        tidal::Controls controls;
        controls.autopilot = true;
        game.frame(controls, dt, width, height);
    });
}
} // namespace host

#ifdef __EMSCRIPTEN__
// Every call returns -1 on failure and leaves the message in orbitFailure().
namespace {
std::unique_ptr<tidal::Game> game;
std::string failure, text, summary;
std::unique_ptr<host::Soak> soak;

template <class Body> int guarded(Body&& body) {
    try {
        return body();
    } catch (const std::exception& e) {
        failure = e.what();
    } catch (...) {
        failure = "Unknown failure";
    }
    std::cerr << "Tidal Relay. " << failure << '\n';
    game.reset();
    return -1;
}
tidal::Game& active() {
    if (!game)
        throw std::logic_error("Start the game before drawing frames");
    return *game;
}
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE int startOrbit(unsigned width, unsigned height, unsigned seed, int flex, int samples) {
    game.reset();
    failure.clear();
    summary.clear();
    soak.reset();
    return guarded([&] {
        host::checkExtent(width, height);
        game = std::make_unique<tidal::Game>(host::makeConfig(width, height, "/shaders", nullptr, true, false),
                                             seed ? seed : host::defaultSeed,
                                             tidal::Setup{"/assets", flex != 0, samples == 1 ? 1u : 4u});
        return 0;
    });
}
EMSCRIPTEN_KEEPALIVE int stepOrbit(double dt, unsigned width, unsigned height, float moveX, float moveY, float rise,
                                   float lookX, float lookY, float cursorX, float cursorY, unsigned bits) {
    return guarded([&] {
        host::checkExtent(width, height);
        active().frame(host::makeControls({moveX, moveY}, rise, {lookX, lookY}, {cursorX, cursorY}, bits), float(dt),
                       width, height);
        return 0;
    });
}
EMSCRIPTEN_KEEPALIVE int smokeOrbit(unsigned index, unsigned total, unsigned width, unsigned height) {
    return guarded([&] {
        if (!total || total > host::maxSmoke || index >= total)
            throw std::invalid_argument("Use 1 to 100000 smoke frames");
        host::checkExtent(width, height);
        host::smokeFrame(active(), index, width, height);
        if (index + 1 == total)
            if (const auto problem = host::smokeProblem(*game, total); !problem.empty())
                throw std::runtime_error(problem);
        return 0;
    });
}
EMSCRIPTEN_KEEPALIVE int soakOrbit(unsigned seconds, unsigned width, unsigned height) {
    return guarded([&] {
        if (!soak) {
            host::checkExtent(width, height);
            soak = std::make_unique<host::Soak>(seconds, width, height);
            active().stress(true);
        }
        const int result = host::soakFrame(*soak, active());
        if (result == 2 && summary.empty())
            summary = soak->report(active().status());
        return result;
    });
}
EMSCRIPTEN_KEEPALIVE const char* orbitSoakReport() {
    return summary.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* orbitStatus() {
    text = game ? game->status() : "{}";
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* orbitAdapter() {
    text = game ? game->adapter() : "";
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* orbitFailure() {
    return failure.c_str();
}
EMSCRIPTEN_KEEPALIVE void stopOrbit() {
    soak.reset();
    game.reset();
}
}

#else
namespace host {
using Clock = std::chrono::steady_clock;

constexpr std::string_view usage = R"(Tidal Relay for Windows D3D12

  orbit.exe [options]

  --size WxH      Initial client or smoke size. Default 1280x720
  --seed N        Replayable tide from 1 to 4294967295
  --smoke N       Play N scripted frames at 1/60 s, print a JSON status and exit
                  From 900 frames on, exit with 1 unless a buoy was delivered
  --soak SECONDS  Stream at up to 60 Hz for 1 to 1800 s, offscreen, then print JSON
  --capture FILE  Save the last smoke frame as PNG. Uses --smoke 600 if absent
  --flex          Bend marked manta wings while the reef streams
  --msaa4         Use four coverage samples per pixel, the default
  --msaa1         Use one sample. Faster, but rails and ropes show steps
  --no-vsync      Present without waiting for vertical sync
  --debug         Enable the D3D12 debug layer from Windows Graphics Tools
  --help          Show this text

  WASD or arrows steer, or hold the left mouse button toward a place
  Space dashes, Enter starts, P pauses, R restarts, Escape quits
  Backtick enters or leaves free flight. There WASD moves, Q and E change
  height and dragging looks
)";

std::string narrow(std::wstring_view value) {
    if (value.empty())
        return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(std::max(count, 0)), '\0');
    if (count > 0)
        WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count, nullptr, nullptr);
    return out;
}
std::wstring widen(std::string_view value) {
    if (value.empty())
        return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0);
    std::wstring out(std::size_t(std::max(count, 0)), L'\0');
    if (count > 0)
        MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count);
    return out;
}
fs::path playerDirectory() {
    std::wstring buffer(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
    if (!size || size >= buffer.size())
        throw std::runtime_error("Cannot locate orbit.exe");
    buffer.resize(size);
    auto path = fs::path(buffer).parent_path();
    for (const auto* folder : {"shaders", "assets"})
        if (!fs::is_directory(path / folder))
            throw std::runtime_error(std::string("Missing the ") + folder + " folder beside orbit.exe. "
                                     "Rebuild the orbit target");
    return path;
}

struct Options {
    fs::path capture;
    unsigned width = 1280, height = 720, smoke = 0, soak = 0;
    std::uint32_t seed = defaultSeed;
    bool vsync = true, debug = false, help = false, flex = false;
    unsigned samples = 4;
};
std::uint32_t parseCount(std::wstring_view value, std::wstring_view option) {
    const auto digits = narrow(value);
    std::uint32_t result = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), result);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
        throw std::invalid_argument("Expected a whole number after " + narrow(option) + ", received " + digits);
    return result;
}
Options parse(const std::vector<std::wstring>& args) {
    Options out;
    bool smokeSet = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::wstring_view arg = args[i];
        const auto next = [&]() -> std::wstring_view {
            if (++i >= args.size())
                throw std::invalid_argument("Missing value after " + narrow(arg));
            return args[i];
        };
        if (arg == L"--help" || arg == L"-h" || arg == L"/?")
            out.help = true;
        else if (arg == L"--flex")
            out.flex = true;
        else if (arg == L"--msaa4")
            out.samples = 4;
        else if (arg == L"--msaa1")
            out.samples = 1;
        else if (arg == L"--no-vsync")
            out.vsync = false;
        else if (arg == L"--debug")
            out.debug = true;
        else if (arg == L"--capture")
            out.capture = fs::path(next());
        else if (arg == L"--seed") {
            out.seed = parseCount(next(), arg);
            if (!out.seed)
                throw std::invalid_argument("Use --seed with a number from 1");
        } else if (arg == L"--soak") {
            out.soak = parseCount(next(), arg);
            (void)Soak::capacity(out.soak);
        } else if (arg == L"--smoke") {
            out.smoke = parseCount(next(), arg);
            smokeSet = true;
        } else if (arg == L"--size") {
            const auto value = next();
            const auto x = value.find_first_of(L"xX");
            if (x == std::wstring_view::npos)
                throw std::invalid_argument("Use --size WIDTHxHEIGHT, for example 1280x720");
            out.width = parseCount(value.substr(0, x), arg);
            out.height = parseCount(value.substr(x + 1), arg);
        } else
            throw std::invalid_argument("Unknown option " + narrow(arg) + ". Run orbit.exe --help");
    }
    if (out.help)
        return out;
    checkExtent(out.width, out.height);
    if (out.soak && (smokeSet || !out.capture.empty()))
        throw std::invalid_argument("Run --soak separately from --smoke and --capture");
    if (smokeSet && (!out.smoke || out.smoke > maxSmoke))
        throw std::invalid_argument("Use --smoke with 1 to 100000 frames");
    if (!out.capture.empty()) {
        if (out.capture.extension() != L".png" && out.capture.extension() != L".PNG")
            throw std::invalid_argument("Use a .png file name for --capture");
        if (!smokeSet)
            out.smoke = 600;
    }
    return out;
}

tidal::Setup makeSetup(const Options& options) {
    return {playerDirectory() / "assets", options.flex, options.samples};
}

int runSoak(const Options& options) {
    tidal::Game game(makeConfig(options.width, options.height, playerDirectory() / "shaders", nullptr, false, options.debug),
                     options.seed, makeSetup(options));
    std::cerr << "Adapter " << game.adapter() << '\n';
    game.stress(true);
    Soak run(options.soak, options.width, options.height);
    SoakWait timer;
    std::cerr << "Soak timer " << (timer.highResolutionTimer() ? "high resolution" : "standard") << '\n';
    while (soakFrame(run, game) != 2)
        timer.until(run.due());
    std::cout << run.report(game.status(), options.seed) << '\n';
    return 0;
}

int runSmoke(const Options& options) {
    if (options.capture.has_parent_path())
        fs::create_directories(options.capture.parent_path());
    tidal::Game game(
        makeConfig(options.width, options.height, playerDirectory() / "shaders", nullptr, options.vsync, options.debug),
        options.seed, makeSetup(options));
    const auto begin = Clock::now();
    for (unsigned i = 0; i < options.smoke; ++i)
        smokeFrame(game, i, options.width, options.height);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    if (!options.capture.empty())
        game.capture(options.capture);
    std::cout << "{\"frames\":" << options.smoke << ",\"width\":" << options.width << ",\"height\":" << options.height
              << ",\"seed\":" << options.seed << ",\"meanFrameMs\":" << ms / options.smoke
              << ",\"game\":" << game.status() << "}\n";
    std::cerr << "Adapter " << game.adapter() << '\n';
    const auto problem = smokeProblem(game, options.smoke);
    if (problem.empty())
        return 0;
    std::cerr << "Tidal Relay. " << problem << '\n';
    return 1;
}

// Physical key positions, extended keys offset by 0x100.
enum Scan : unsigned {
    scanEscape = 0x01,
    scanQ = 0x10,
    scanW = 0x11,
    scanE = 0x12,
    scanR = 0x13,
    scanP = 0x19,
    scanEnter = 0x1C,
    scanA = 0x1E,
    scanS = 0x1F,
    scanD = 0x20,
    scanBacktick = 0x29,
    scanSpace = 0x39,
    scanPadEnter = 0x11C,
    scanUp = 0x148,
    scanLeft = 0x14B,
    scanRight = 0x14D,
    scanDown = 0x150,
};
struct Window {
    HWND handle = nullptr;
    std::array<bool, 512> held{};
    unsigned edges = 0;
    glm::vec2 look{0}, cursor{.5f};
    POINT last{};
    bool pressed = false, closing = false, blurred = false;

    float axis(unsigned a, unsigned b, unsigned c, unsigned d) const {
        return float(held[a] || held[b]) - float(held[c] || held[d]);
    }
    void release() {
        held.fill(false);
        if (std::exchange(pressed, false))
            ReleaseCapture();
    }
    void point(LPARAM data) {
        const POINT now{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        if (pressed)
            look += glm::vec2(float(now.x - last.x), float(last.y - now.y)) * .004f;
        last = now;
        RECT rect{};
        GetClientRect(handle, &rect);
        cursor = {float(now.x) / float(std::max(1L, rect.right)), float(now.y) / float(std::max(1L, rect.bottom))};
    }
    tidal::Controls take() {
        const auto out = makeControls({axis(scanD, scanRight, scanA, scanLeft), axis(scanS, scanDown, scanW, scanUp)},
                                      axis(scanE, scanE, scanQ, scanQ), look, cursor, edges | (pressed ? steer : 0u));
        look = {0, 0};
        edges = 0;
        return out;
    }
};
unsigned edgeFor(unsigned code) {
    switch (code) {
    case scanSpace:
        return dash | start;
    case scanEnter:
    case scanPadEnter:
        return start;
    case scanR:
        return restart;
    case scanP:
        return pause;
    case scanBacktick:
        return fly;
    default:
        return 0;
    }
}
LRESULT CALLBACK events(HWND handle, UINT message, WPARAM key, LPARAM data) {
    auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!window)
        return DefWindowProcW(handle, message, key, data);
    auto& w = *window;
    const auto code = [&] {
        unsigned scan = unsigned(data >> 16) & 0xFF;
        if (!scan)
            scan = MapVirtualKeyW(UINT(key), MAPVK_VK_TO_VSC) & 0xFF;
        return scan | (((data >> 24) & 1) ? 0x100u : 0u);
    };
    switch (message) {
    case WM_CLOSE: // Only raise a flag. The device must go before its window.
        w.closing = true;
        return 0;
    case WM_KEYDOWN:
        if (code() == scanEscape)
            w.closing = true;
        w.held[code()] = true;
        if (!(data & (LPARAM(1) << 30)))
            w.edges |= edgeFor(code());
        return 0;
    case WM_KEYUP:
        w.held[code()] = false;
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(handle);
        SetCapture(handle);
        w.point(data);
        w.pressed = true;
        w.edges |= start;
        return 0;
    case WM_LBUTTONUP:
        w.pressed = false;
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        w.pressed = false;
        return 0;
    case WM_MOUSEMOVE:
        w.point(data);
        return 0;
    case WM_KILLFOCUS:
        w.release();
        w.blurred = true;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(handle, message, key, data);
}

void play(const Options& options) {
    const auto shaders = playerDirectory() / "shaders";
    Window window;
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = events;
    type.lpszClassName = L"RaySynapseTidalRelay";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type))
        throw std::runtime_error("Cannot register the window class. Windows error " + std::to_string(GetLastError()));
    RECT rect{0, 0, LONG(options.width), LONG(options.height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    window.handle =
        CreateWindowW(type.lpszClassName, L"Tidal Relay", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                      rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, type.hInstance, nullptr);
    if (!window.handle)
        throw std::runtime_error("Cannot create the game window. Windows error " + std::to_string(GetLastError()));
    SetWindowLongPtrW(window.handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
    struct Guard { // Declared before the game, so the device is released first.
        Window& window;
        ~Guard() {
            SetWindowLongPtrW(window.handle, GWLP_USERDATA, 0);
            DestroyWindow(window.handle);
        }
    } guard{window};

    std::unique_ptr<tidal::Game> game;
    const auto build = [&](unsigned width, unsigned height) {
        game.reset();
        game = std::make_unique<tidal::Game>(
            makeConfig(width, height, shaders, window.handle, options.vsync, options.debug), options.seed, makeSetup(options));
        std::cout << "Adapter " << game->adapter() << '\n';
    };
    build(options.width, options.height);
    ShowWindow(window.handle, SW_SHOW);
    SetForegroundWindow(window.handle);

    auto previous = Clock::now(), rated = previous;
    unsigned frames = 0, rebuilds = 0;
    while (!window.closing) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        GetClientRect(window.handle, &rect);
        const auto width = unsigned(std::max(0L, rect.right)), height = unsigned(std::max(0L, rect.bottom));
        const auto now = Clock::now();
        const float dt = std::chrono::duration<float>(now - previous).count();
        previous = now;
        if (IsIconic(window.handle) || width < minExtent || height < minExtent) {
            WaitMessage();
            continue;
        }
        try {
            auto controls = window.take();
            if (std::exchange(window.blurred, false) && game->rules().running() && !game->rules().paused)
                controls.input.pause = true;
            game->frame(controls, dt, std::min(width, maxExtent), std::min(height, maxExtent));
        } catch (const std::exception& e) {
            if (++rebuilds > 2)
                throw std::runtime_error(std::string("Rendering failed again after two rebuilds. ") + e.what());
            std::cerr << "Rendering failed. " << e.what() << "\nRebuilding the device. The run restarts\n";
            build(std::min(width, maxExtent), std::min(height, maxExtent));
        }
        ++frames;
        if (const double elapsed = std::chrono::duration<double>(now - rated).count(); elapsed >= 1) {
            const auto title = "Tidal Relay  |  " + std::to_string(int(frames / elapsed + .5)) + " fps  |  " +
                               std::to_string(game->actors()) + " actors";
            SetWindowTextW(window.handle, widen(title).c_str());
            frames = 0;
            rated = now;
        }
    }
}
} // namespace host

int wmain(int argc, wchar_t** argv) {
    bool interactive = false;
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto options = host::parse(std::vector<std::wstring>(argv + std::min(argc, 1), argv + argc));
        if (options.help) {
            std::cout << host::usage;
            return 0;
        }
        if (options.soak)
            return host::runSoak(options);
        if (options.smoke)
            return host::runSmoke(options);
        interactive = true;
        host::play(options);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Tidal Relay. " << e.what() << '\n';
        if (interactive)
            MessageBoxW(nullptr, (host::widen(e.what()) + L"\n\nRun orbit.exe --help for options.").c_str(),
                        L"Tidal Relay", MB_OK | MB_ICONERROR);
        return 1;
    }
}
#endif
