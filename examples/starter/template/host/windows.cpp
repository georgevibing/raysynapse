// Window, keyboard, mouse and frame loop for Windows. Your game is in main.cpp.
#include "game.hpp"
#include "live.hpp"
#include "resolution.hpp"
#include "script.hpp"
#include "state.hpp"
#ifdef RS_TIER_REPLAY
#include <tier-replay.hpp>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <windows.h>
#include <windowsx.h>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char* usage = R"(Options
  --size WxH      Window size. Default 1280x720
  --smoke N       Draw N scripted frames without a window, then exit
  --tour N        Play N scripted frames in the window at its own pace, then exit
  --capture FILE  Save the last scripted frame as PNG. Uses --smoke 180 if absent
  --frames DIR    With --smoke, also save every scripted frame as DIR/N.png
  --state FILE    Write the last scripted frame's JSON state to FILE
  --script FILE   Play a compiled input schedule from FILE (overrides Game::script)
  --out DIR       Output directory for --script screenshots and state files
  --report FILE   Write a JSON summary (adapter, frame timings or failure) to FILE
  --locale TAG    Pin capture locale tag (default en-US)
  --quality NAME  auto, low, medium or high. F5 through F8 change it during play
  --no-vsync      Do not wait for the display
  --uncompressed-textures  Transcode universal textures to RGBA8 instead of BC7
  --debug         Enable the D3D12 debug layer from Windows Graphics Tools
  --hdr-probe N   Play N scripted frames in the window, press 5 at a third and two thirds
                  of them and print the output state every 30 frames and after each press
)";

std::string narrow(std::wstring_view text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(std::max(size, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}
std::wstring widen(std::string_view text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(std::size_t(std::max(size, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
    return out;
}
fs::path playerFolder() {
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), DWORD(name.size())));
    return fs::path(name).parent_path();
}

struct Options {
    unsigned width = 1280, height = 720, smoke = 0, tour = 0;
    bool sizeSet = false;
    bool hdrProbe = false; // The tour presses 5 twice and reports Pipeline::output().
    fs::path capture, frames, state, script, outDir, report;
    fs::path live, resume; // Given by ./dev. See live.hpp.
    std::string locale = "en-US";
    bool vsync = true, debug = false, help = false, uncompressedTextures = false;
    std::optional<host::Preset> quality;
    bool qualitySet = false; // Scripted captures keep their original size unless explicitly overridden.
};
unsigned number(std::wstring_view text) {
    const auto digits = narrow(text);
    unsigned value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
        throw std::invalid_argument("Expected a whole number, received " + digits);
    return value;
}
Options parse(int argc, wchar_t** argv) {
    Options out;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        const auto next = [&]() -> std::wstring_view {
            if (++i >= argc)
                throw std::invalid_argument("Missing value after " + narrow(arg));
            return argv[i];
        };
        if (arg == L"--help" || arg == L"-h")
            out.help = true;
        else if (arg == L"--quality") {
            out.quality = host::parseQuality(next());
            out.qualitySet = true;
        } else if (arg == L"--no-vsync")
            out.vsync = false;
        else if (arg == L"--uncompressed-textures")
            out.uncompressedTextures = true;
        else if (arg == L"--debug")
            out.debug = true;
        else if (arg == L"--smoke")
            out.smoke = number(next());
        else if (arg == L"--tour")
            out.tour = number(next());
        else if (arg == L"--hdr-probe")
            out.tour = number(next()), out.hdrProbe = true;
        else if (arg == L"--capture")
            out.capture = fs::path(next());
        else if (arg == L"--frames")
            out.frames = fs::path(next());
        else if (arg == L"--state")
            out.state = fs::path(next());
        else if (arg == L"--script")
            out.script = fs::path(next());
        else if (arg == L"--out")
            out.outDir = fs::path(next());
        else if (arg == L"--report")
            out.report = fs::path(next());
        else if (arg == L"--locale")
            out.locale = narrow(next());
        else if (arg == L"--live")
            out.live = fs::path(next());
        else if (arg == L"--resume")
            out.resume = fs::path(next());
        else if (arg == L"--size") {
            const auto size = next();
            const auto x = size.find(L'x');
            if (x == size.npos)
                throw std::invalid_argument("Use --size WIDTHxHEIGHT, for example 1280x720");
            out.width = number(size.substr(0, x));
            out.height = number(size.substr(x + 1));
            out.sizeSet = true;
        } else
            throw std::invalid_argument("Unknown option " + narrow(arg) + "\n" + usage);
    }
    if (std::min(out.width, out.height) < host::minimumSize || std::max(out.width, out.height) > host::maximumSize)
        throw std::invalid_argument("Use a size from 16 to 8192 pixels per side");
    if ((!out.capture.empty() || !out.state.empty()) && !out.smoke && out.script.empty())
        out.smoke = 180;
    return out;
}
std::unique_ptr<host::Game> start(const Options& options, HWND window) {
    const auto folder = playerFolder();
    engine::gpu::Config config{.width = options.width,
                               .height = options.height,
                               .shaderDirectory = folder / "shaders",
                               .window = window};
    config.vsync = options.vsync;
    config.debug = options.debug;
    config.forceUncompressedTextures = options.uncompressedTextures;
    host::preset = options.quality.value_or(host::Preset::high);
    host::locale = options.locale.empty() ? "en-US" : options.locale;
    host::quiet = options.smoke || options.tour || !options.script.empty();
    auto game = host::createGame(config, folder / "content");
    if (!options.resume.empty())
        game->restore(host::Live::saved(options.resume));
    std::cout << game->renderer().adapter() << std::endl;
    return game;
}

// Physical scan codes in the order of host::Key. Extended keys are offset by 0x100.
constexpr std::array<unsigned, 21> scans{0x11, 0x1E, 0x1F, 0x20, 0x148, 0x14B, 0x150, 0x14D, 0x10, 0x12, 0x39,
                                         0x1C, 0x2A, 0x29,  0x02,  0x03,  0x04,  0x05,  0x06,  0x07, 0x2E};
static_assert(scans.size() == unsigned(host::Key::c) + 1);

struct Window {
    std::optional<host::Preset> quality;
    HWND handle = nullptr;
    host::Input input;
    POINT last{};
    bool dragging = false, closing = false;
    bool escape = false; // Pressed since the last frame. The game is asked before the window closes.

    host::Input take() {
        const auto out = input;
        input.edges = 0;
        input.look = {0, 0};
        return out;
    }
    void key(unsigned scan, bool down, bool repeat) {
        const auto found = std::ranges::find(scans, scan);
        if (found == scans.end())
            return;
        const auto bit = 1u << unsigned(found - scans.begin());
        input.held = down ? input.held | bit : input.held & ~bit;
        if (down && !repeat)
            input.edges |= bit;
    }
};
LRESULT CALLBACK onMessage(HWND handle, UINT message, WPARAM key, LPARAM data) {
    auto* w = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!w)
        return DefWindowProcW(handle, message, key, data);
    const POINT at{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
    switch (message) {
    case WM_CLOSE: // Only raise a flag. The renderer must go before its window.
        w->closing = true;
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
        if (message == WM_KEYDOWN && key >= VK_F5 && key <= VK_F8) {
            if (key == VK_F5)
                w->quality.reset();
            else
                w->quality = static_cast<host::Preset>(key - VK_F6);
            return 0;
        }
        if (key == VK_ESCAPE && message == WM_KEYDOWN && !(data >> 30 & 1)) // Not again while it is held.
            w->escape = true;
        w->key((unsigned(data >> 16) & 0xFF) | (data >> 24 & 1 ? 0x100u : 0u), message == WM_KEYDOWN, data >> 30 & 1);
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(handle);
        w->dragging = true;
        w->last = at;
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        w->dragging = false;
        return 0;
    case WM_MOUSEMOVE:
        if (w->dragging)
            w->input.look += glm::vec2(float(at.x - w->last.x), float(w->last.y - at.y)) * .004f;
        w->last = at;
        return 0;
    case WM_KILLFOCUS:
        w->input.held = 0;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(handle, message, key, data);
}

// Only switch when the effective preset changes.
void selectQuality(host::Game& game, host::Preset choice) {
    if (host::preset != choice) {
        host::preset = choice;
        game.choose();
    }
}

const wchar_t* tierName(host::Preset choice) {
    switch (choice) {
    case host::Preset::low: return L"Low";
    case host::Preset::medium: return L"Medium";
    case host::Preset::high: return L"High";
    default: return L"Auto";
    }
}

void play(const Options& options) {
    Window window;
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = onMessage;
    type.lpszClassName = L"GameWindow";
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&type);
    RECT rect{0, 0, LONG(options.width), LONG(options.height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    window.handle = CreateWindowW(type.lpszClassName, widen(GAME_TITLE).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                  CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                                  type.hInstance, nullptr);
    if (!window.handle)
        throw std::runtime_error("Cannot create the game window");
    SetWindowLongPtrW(window.handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
    struct Guard { // Declared before the game, so the renderer is released first.
        HWND handle;
        ~Guard() {
            SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
            DestroyWindow(handle);
        }
    } guard{window.handle};

    const auto game = start(options, window.handle);
    window.quality = options.quality;
    const auto suggested = host::chooseResolution(game->renderer().localMemoryHeadroom());
    unsigned lastWidth = 0, lastHeight = 0;
    auto lastChoice = window.quality;
    host::Live live(options.live);
    // After a restart by ./dev the window returns to its place and leaves the editor in front.
    const auto placement = options.live.wstring() + L".window";
    if (std::ifstream place(placement); !options.resume.empty() && place >> rect.left >> rect.top >> rect.right >> rect.bottom) {
        SetWindowPos(window.handle, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(window.handle, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(window.handle, SW_SHOW);
        SetForegroundWindow(window.handle);
    }
    auto previous = Clock::now();
    unsigned frame = 0;
    while (!window.closing) {
        if (!live.poll(*game)) {
            if (GetWindowRect(window.handle, &rect))
                std::ofstream(placement) << rect.left << ' ' << rect.top << ' ' << rect.right << ' ' << rect.bottom;
            break;
        }
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (std::exchange(window.escape, false) && !game->escape())
            window.closing = true;
        GetClientRect(window.handle, &rect);
        const auto now = Clock::now();
        const float seconds = std::chrono::duration<float>(now - std::exchange(previous, now)).count();
        const auto width = unsigned(rect.right), height = unsigned(rect.bottom);
        if (std::min(width, height) < host::minimumSize) {
            WaitMessage(); // Minimized.
            continue;
        }
        auto choice = window.quality.value_or(suggested);
        selectQuality(*game, choice);
        // A tour plays the game's own script in place of the keyboard.
        const auto input = window.take();
        auto played = options.tour ? game->script(frame) : input;
        const bool press = options.hdrProbe && (frame == options.tour / 3 || frame == 2 * options.tour / 3);
        if (press)
            played.edges |= 1u << unsigned(host::Key::digit5);
        game->update(played, std::min(seconds, .1f));
        // The game may change the preset itself or refuse this one. Keep its choice, like F5-F8.
        if (host::preset != choice)
            window.quality = choice = host::preset;
        const auto [w, h] = host::renderSize(width, height, choice);
        if (w != lastWidth || h != lastHeight || window.quality != lastChoice) {
            const auto title = widen(GAME_TITLE) + (window.quality ? L" | " : L" | Auto ") + tierName(choice) +
                               L" " + std::to_wstring(w) + L"x" + std::to_wstring(h) + L" | F5-F8";
            SetWindowTextW(window.handle, title.c_str());
            lastWidth = w;
            lastHeight = h;
            lastChoice = window.quality;
        }
        game->draw(w, h);
        live.drawn();
        if (options.hdrProbe && (frame % 30 == 0 || frame == options.tour / 3 + 2 || frame == 2 * options.tour / 3 + 2)) {
            const auto state = game->renderer().output();
            std::cout << "hdr-probe frame=" << frame << " hdr=" << state.hdr << " format=" << state.format
                      << " peak=" << state.peak << " displayPeak=" << state.displayPeak
                      << " paperWhite=" << state.paperWhite << " reason=\"" << state.reason << '"' << std::endl;
        }
        if (options.tour && ++frame == options.tour)
            break;
    }
}
void writeFileText(const fs::path& file, std::string_view text) {
    if (file.has_parent_path())
        fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("Cannot write " + file.string());
    out.write(text.data(), std::streamsize(text.size()));
    if (!out)
        throw std::runtime_error("Failed writing " + file.string());
}

void writeReport(const fs::path& file, bool ok, std::string_view stage, std::string_view adapter, unsigned frames,
                 const std::vector<double>& times, unsigned width, unsigned height, std::string_view error = {},
                 std::string_view phase = {}) {
    if (file.empty())
        return;
    double medianMs = 0, worstMs = 0;
    if (!times.empty()) {
        auto sorted = times;
        std::ranges::sort(sorted);
        medianMs = sorted[sorted.size() / 2];
        worstMs = sorted.back();
    }
    std::string out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"stage\":";
    host::appendJsonString(out, stage);
    out += ",\"adapter\":";
    host::appendJsonString(out, adapter);
    out += ",\"frames\":";
    out += std::to_string(frames);
    out += ",\"medianMs\":";
    host::appendJsonNumber(out, medianMs);
    out += ",\"worstMs\":";
    host::appendJsonNumber(out, worstMs);
    out += ",\"quality\":";
    host::appendJsonString(out, host::presetName(host::preset));
    out += ",\"width\":";
    out += std::to_string(width);
    out += ",\"height\":";
    out += std::to_string(height);
    if (!phase.empty()) {
        out += ",\"phase\":";
        host::appendJsonString(out, phase);
    }
    if (!error.empty()) {
        out += ",\"error\":";
        host::appendJsonString(out, error);
    }
    out += "}\n";
    writeFileText(file, out);
}

void smoke(const Options& options, std::string& stage, std::string& phase, unsigned& framesDone) {
    stage = "start";
    phase = "createGame";
    const auto game = start(options, nullptr);
    const std::string adapter = game->renderer().adapter();
    // Fixed captures preserve the requested dimensions unless a preset is explicitly tested.
    auto size = std::pair{options.width, options.height};
    if (options.qualitySet) {
        const auto choice = options.quality.value_or(host::chooseResolution(game->renderer().localMemoryHeadroom()));
        selectQuality(*game, choice);
        size = host::renderSize(options.width, options.height, choice);
        std::wcout << tierName(choice) << " " << size.first << "x" << size.second << std::endl;
    }
    if (!options.frames.empty())
        fs::create_directories(options.frames);
    stage = "run";
    std::vector<double> times;
    times.reserve(options.smoke);
    const bool wantState = !options.state.empty();
    const bool trackFrames = !options.report.empty();
    for (unsigned i = 0; i < options.smoke; ++i) {
        game->observeState(wantState && i + 1 == options.smoke);
        const auto t0 = Clock::now();
        phase = "Game::update";
#ifdef RS_TIER_REPLAY
        host::tierReplay(*game, i, size.first, size.second);
#else
        game->update(game->script(i), 1.f / 60);
        phase = "Game::draw";
        game->draw(size.first, size.second);
#endif
        if (!options.frames.empty())
            game->renderer().capture(options.frames / (std::to_string(i) + ".png"));
        framesDone = i + 1;
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (trackFrames)
            std::cout << "RS_FRAME " << framesDone << '\n' << std::flush;
    }
    game->observeState(false);
    phase = "capture";
    if (!options.capture.empty())
        game->renderer().capture(options.capture);
    if (wantState)
        writeFileText(options.state,
                      host::serializeStateJson(*game, options.smoke, double(options.smoke) / 60.0, size.first,
                                               size.second) + "\n");
    writeReport(options.report, true, "done", adapter, options.smoke, times, size.first, size.second);
    const auto tex = game->renderer().textureStats();
    std::cout << "textures uploaded=" << tex.uploadedFormats()
              << " preferred=" << engine::render::formatName(tex.preferredFormat)
              << " gpuBytes=" << tex.gpuBytes << " sourceBytes=" << tex.sourceBytes
              << " count=" << tex.count << " compressed=" << tex.compressedCount
              << " transcoded=" << tex.transcodedCount
              << " forced=" << (tex.support.forceUncompressed ? 1 : 0);
    if (!tex.fallbackReason.empty())
        std::cout << " fallback=\"" << tex.fallbackReason << "\"";
    std::cout << std::endl;
    std::cout << "Drew " << options.smoke << " frames" << std::endl;
}

void runScript(const Options& options, std::string& stage, std::string& phase, unsigned& framesDone) {
    stage = "start";
    phase = "readScriptSchedule";
    const auto schedule = host::readScriptSchedule(options.script);
    Options runOpts = options;
    if (!options.sizeSet) {
        runOpts.width = schedule.width;
        runOpts.height = schedule.height;
    }
    phase = "createGame";
    const auto game = start(runOpts, nullptr);
    const std::string adapter = game->renderer().adapter();
    auto size = std::pair{runOpts.width, runOpts.height};
    if (options.qualitySet) {
        const auto choice = options.quality.value_or(host::chooseResolution(game->renderer().localMemoryHeadroom()));
        selectQuality(*game, choice);
        size = host::renderSize(runOpts.width, runOpts.height, choice);
    }
    const fs::path outDir = options.outDir.empty() ? fs::current_path() : options.outDir;
    fs::create_directories(outDir);
    stage = "run";
    const float dt = 1.f / schedule.fps;
    std::vector<double> times;
    times.reserve(schedule.frames.size());
    const bool trackFrames = !options.report.empty();
    for (std::size_t i = 0; i < schedule.frames.size(); ++i) {
        const auto& step = schedule.frames[i];
        const bool capture = !step.shots.empty();
        game->observeState(capture);
        const auto t0 = Clock::now();
        phase = "Game::update";
        game->update(step.input, dt);
        phase = "Game::draw";
        game->draw(size.first, size.second);
        if (!step.picture.empty())
            host::settle(*game, step.input, size.first, size.second);
        framesDone = unsigned(i + 1);
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (trackFrames)
            std::cout << "RS_FRAME " << framesDone << '\n' << std::flush;
        if (capture) {
            phase = "capture";
            const double elapsed = double(framesDone) / double(schedule.fps);
            const auto json = host::serializeStateJson(*game, framesDone, elapsed, size.first, size.second) + "\n";
            for (const auto& name : step.shots) {
                game->renderer().capture(outDir / (name + ".png"));
                writeFileText(outDir / (name + ".json"), json);
            }
            game->observeState(false);
        }
        if (!step.picture.empty()) {
            phase = "capture";
            const auto file = outDir / (step.picture + ".png");
            fs::create_directories(file.parent_path());
            game->renderer().capture(file);
        }
    }
    writeReport(options.report, true, "done", adapter, unsigned(schedule.frames.size()), times, size.first, size.second);
    std::cout << "Drew " << schedule.frames.size() << " frames" << std::endl;
}

// The game opens no console window. Started from a terminal, its text still goes there.
void useTerminal() {
    const DWORD kind = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (kind == FILE_TYPE_DISK || kind == FILE_TYPE_PIPE || !AttachConsole(ATTACH_PARENT_PROCESS))
        return; // Already redirected, or started by a double click.
    FILE* stream = nullptr;
    (void)freopen_s(&stream, "CONOUT$", "w", stdout);
    (void)freopen_s(&stream, "CONOUT$", "w", stderr);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    bool window = false;
    fs::path reportFile;
    std::string stage = "start", phase = "parse";
    unsigned framesDone = 0;
    useTerminal();
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto options = parse(argc, argv);
        reportFile = options.report;
        if (options.help)
            std::cout << usage;
        else if (!options.script.empty())
            runScript(options, stage, phase, framesDone);
        else if (options.smoke)
            smoke(options, stage, phase, framesDone);
        else {
            window = true;
            play(options);
        }
        return 0;
    } catch (const std::exception& error) {
        try {
            writeReport(reportFile, false, stage, {}, framesDone, {}, 0, 0, error.what(), phase);
        } catch (...) {}
        std::cerr << error.what() << std::endl;
        if (window)
            MessageBoxW(nullptr, widen(error.what()).c_str(), widen(GAME_TITLE).c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
}
