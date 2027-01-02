// Window and frame loop for Windows. The game is in main.cpp.
#include "game.hpp"
#include "input.hpp"
#include "live.hpp"
#include "record.hpp"
#include "resolution.hpp"
#include "script.hpp"
#include "state.hpp"
#include "upscaling.hpp"

#include <raysynapse/device/capture-tool.hpp>
#include <raysynapse/device/no-memory.hpp>
#include <raysynapse/render/console.hpp>
#ifdef RS_TIER_REPLAY
#include <tier-replay.hpp>
#endif

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <chrono>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <windows.h>
// Included last: the Windows headers define near and far as macros.
#include "keep.hpp"

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char* usage = R"(Options
  --size WxH      Window size. Default 1280x720
  --smoke N       Draw N scripted frames without a window, then exit
  --tour N        Play N scripted frames in the window at the rate of the display, then exit
  --capture FILE  Save the last scripted frame as PNG. Uses --smoke 180 if absent
  --frames DIR    With --smoke, also save every scripted frame as DIR/N.png
  --state FILE    Write the last scripted frame's JSON state to FILE
  --script FILE   Play a compiled input schedule from FILE (overrides Game::script)
  --out DIR       Output directory for --script screenshots and state files
  --report FILE   Write a JSON summary (adapter, frame timings or failure) to FILE
  --record DIR    With --smoke or --script, write the time of every frame to DIR as frames.csv,
                  profile.json and trace.json, which opens in Perfetto
  --warm N        Leave the first N frames out of the sums of --record. Default 60
  --locale TAG    Pin capture locale tag (default en-US)
  --quality NAME  auto, low, medium or high. F5 through F8 change it during play
  --no-vsync      Do not wait for the display
  --uncompressed-textures  Transcode universal textures to RGBA8 instead of BC7
  --console LINES Run lines of the game's console before the first frame and print the answers
  --debug         Enable the D3D12 debug layer from Windows Graphics Tools
  --debug-shaders The same, and check what shaders read and write. Very slow
  --software      Draw with the processor, for a test without a graphics card. Very slow
  --gpu-capture FILE  With --smoke, let RenderDoc or PIX record the last frame to FILE
  --capture-tool  Load PIX, so that `capture` in the console can record a frame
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
    fs::path capture, frames, state, script, outDir, report, record;
    unsigned warm = 60;
    fs::path live, resume; // Given by ./dev. See live.hpp.
    std::string locale = "en-US", console;
    fs::path gpuCapture;
    bool captureTool = false;
    bool vsync = true, debug = false, debugShaders = false, software = false, help = false, uncompressedTextures = false;
    std::optional<host::Preset> quality;
    bool qualitySet = false; // Scripted captures keep their original size unless explicitly overridden.
};
unsigned number(std::wstring_view option, std::wstring_view text) {
    const auto digits = narrow(text);
    unsigned value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
        throw std::invalid_argument(narrow(option) + " needs a whole number, received \"" + digits + '"');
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
        else if (arg == L"--debug-shaders")
            out.debug = out.debugShaders = true;
        else if (arg == L"--software")
            out.software = true;
        else if (arg == L"--smoke")
            out.smoke = number(arg, next());
        else if (arg == L"--tour")
            out.tour = number(arg, next());
        else if (arg == L"--hdr-probe")
            out.tour = number(arg, next()), out.hdrProbe = true;
        else if (arg == L"--capture")
            out.capture = fs::path(next());
        else if (arg == L"--gpu-capture")
            out.gpuCapture = fs::path(next()), out.captureTool = true;
        else if (arg == L"--capture-tool")
            out.captureTool = true;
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
        else if (arg == L"--record")
            out.record = fs::path(next());
        else if (arg == L"--warm")
            out.warm = number(arg, next());
        else if (arg == L"--locale")
            out.locale = narrow(next());
        else if (arg == L"--console")
            out.console = narrow(next());
        else if (arg == L"--live")
            out.live = fs::path(next());
        else if (arg == L"--resume")
            out.resume = fs::path(next());
        else if (arg == L"--size") {
            const auto size = next();
            const auto x = size.find(L'x');
            if (x == size.npos)
                throw std::invalid_argument("Use --size WIDTHxHEIGHT, for example 1280x720");
            out.width = number(arg, size.substr(0, x));
            out.height = number(arg, size.substr(x + 1));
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
    raysynapse::gpu::Config config{.width = options.width,
                               .height = options.height,
                               .shaderDirectory = folder / "shaders",
                               .window = window};
    config.vsync = options.vsync;
    config.debug = options.debug;
    config.debugShaders = options.debugShaders;
    config.softwareAdapter = options.software;
    config.markPasses = true; // Lets a crash report name the active pass.
    config.forceUncompressedTextures = options.uncompressedTextures;
    host::preset = options.quality.value_or(host::Preset::high);
    host::sceneScale = host::steps[host::firstStep(host::preset)].scene;
    host::locale = options.locale.empty() ? "en-US" : options.locale;
    host::quiet = options.smoke || options.tour || !options.script.empty();
    std::unique_ptr<host::Game> game;
    try {
        game = host::createGame(config, folder / "content");
    } catch (const raysynapse::gpu::NoMemory& error) {
        if (options.quality || host::quiet)
            throw;
        std::cerr << error.what() << ". Auto tries Medium.\n";
    }
    if (!game) {
        host::preset = host::Preset::medium;
        host::sceneScale = host::steps[host::firstStep(host::preset)].scene;
        game = host::createGame(config, folder / "content");
    }
    if (!options.resume.empty())
        game->restore(host::Live::saved(options.resume));
    std::cout << game->renderer().adapter() << std::endl;
    if (!options.console.empty()) {
        const auto console = raysynapse::render::Console::active();
        if (!console)
            throw std::invalid_argument("--console needs a game that has a console. See docs/console.md");
        std::cout << console->run(options.console) << std::endl;
    }
    return game;
}

struct Window {
    std::optional<host::Preset> quality;
    HWND handle = nullptr;
    bool closing = false;
    unsigned upscaleCommand = 0;
    std::string upscaleProblem;
};
// host::Listener receives every window message first. Handle only messages without an action here.
LRESULT CALLBACK onMessage(HWND handle, UINT message, WPARAM key, LPARAM data) {
    auto* w = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!w)
        return DefWindowProcW(handle, message, key, data);
    switch (message) {
    case WM_COMMAND:
        if ((LOWORD(key) >= 300 && LOWORD(key) < 306) || (LOWORD(key) >= 310 && LOWORD(key) < 315)) {
            w->upscaleCommand = LOWORD(key);
            return 0;
        }
        break;
    case WM_CLOSE: // Only set a flag: the renderer must be destroyed before its window.
        w->closing = true;
        return 0;
    case WM_KEYDOWN:
        if (key < VK_F5 || key > VK_F8)
            break;
        if (key == VK_F5)
            w->quality.reset();
        else
            w->quality = static_cast<host::Preset>(key - VK_F6);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(handle, message, key, data);
}

// Refresh rate in Hz of a display. 60 where Windows does not report one.
float refreshRate(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    const bool known = GetMonitorInfoW(monitor, &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode);
    return known && mode.dmDisplayFrequency > 1 ? float(mode.dmDisplayFrequency) : 60.f; // 0 and 1 mean the default rate.
}

const wchar_t* tierName(host::Preset choice) {
    switch (choice) {
    case host::Preset::low: return L"Low";
    case host::Preset::medium: return L"Medium";
    case host::Preset::high: return L"High";
    default: return L"Auto";
    }
}
// The quality in use, for example "Medium 3840x2160, scene at 67%". An upscaler has a size of its own.
std::wstring describe(const raysynapse::gpu::Pipeline& renderer, unsigned width, unsigned height) {
    const bool sized = renderer.viewProfile().temporalScale != host::Scale::off && !host::upscales(renderer);
    const auto scene = sized ? host::percent(host::sceneScale) : 100;
    return std::wstring(tierName(host::preset)) + L" " + std::to_wstring(width) + L"x" + std::to_wstring(height) +
           (scene < 100 ? L", scene at " + std::to_wstring(scene) + L"%" : L"");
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
        throw std::runtime_error("Cannot create the game window. Windows error " + std::to_string(GetLastError()));
    SetWindowLongPtrW(window.handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
    struct Guard { // Declared before the game, so the renderer is released first.
        HWND handle;
        ~Guard() {
            SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
            DestroyWindow(handle);
        }
    } guard{window.handle};

    // A tour replays the script of the game instead of reading devices.
    host::Listener listener(options.tour ? std::nullopt : std::optional(raysynapse::input::Window{.window = window.handle}));
    host::detail::window = options.tour ? nullptr : window.handle;
    const auto game = start(options, window.handle);
#ifdef GAME_UPSCALING
    const auto menu = CreateMenu(), modes = CreatePopupMenu(), techniques = CreatePopupMenu();
    for (unsigned i = 0; i < host::upscaling::modes.size(); ++i)
        AppendMenuW(modes, MF_STRING, 300 + i, widen(host::upscaling::modes[i]).c_str());
    unsigned upscaleTechniqueMask = 0;
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(modes), L"Upscaling mode");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(techniques), L"Upscaling technique");
    SetMenu(window.handle, menu);
#endif
    window.quality = options.quality;
    const auto headroom = game->renderer().localMemoryHeadroom();
    const double most = host::mostPixels(headroom);
    const auto suggested = std::max(host::firstStep(host::chooseResolution(headroom)), host::firstStep(host::preset));
    std::optional<host::Pace> pace; // Automatic quality. Empty while the player has chosen a preset.
    std::tuple<HMONITOR, unsigned, unsigned> area{};
    std::wstring lastTitle;
    host::Live live(options.live);
    // After a restart by ./dev, restore the window placement without taking the focus from the
    // editor.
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
        GetClientRect(window.handle, &rect);
        const auto now = Clock::now();
        const float seconds = std::chrono::duration<float>(now - std::exchange(previous, now)).count();
        const auto width = unsigned(rect.right), height = unsigned(rect.bottom);
        if (std::min(width, height) < host::minimumSize) {
            WaitMessage(); // Minimized.
            if (pace)
                pace->pause();
            continue;
        }
        const auto monitor = MonitorFromWindow(window.handle, MONITOR_DEFAULTTONEAREST);
        const bool moved = std::exchange(area, {monitor, width, height}) != std::tuple{monitor, width, height};
        if (window.quality)
            pace.reset();
        else if (!pace)
            pace.emplace(suggested, refreshRate(monitor));
        else if (moved)
            pace->resize(refreshRate(monitor));
        if (pace)
            pace->upscaling(host::upscales(game->renderer()));
        if (pace && game->renderer().compiling())
            pace->pause();
        else if (pace && !options.tour) // A tour draws every frame at the same step.
            pace->frame(seconds * 1000);
        auto quality = window.quality ? host::firstStep(*window.quality) : pace->step();
        host::apply(*game, host::steps[quality]);
#ifdef GAME_UPSCALING
        if (const auto command = std::exchange(window.upscaleCommand, 0u)) {
            auto request = game->renderer().upscaleState().requested;
            if (command < 306) request.mode = raysynapse::gpu::UpscaleMode(command - 300);
            else if (command >= 310) request.technique = raysynapse::gpu::UpscaleTechnique(command - 310);
            try {
                game->renderer().setUpscale(request);
                window.upscaleProblem.clear();
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                window.upscaleProblem = host::upscaling::changeFailed;
            }
        }
        const auto upscale = game->renderer().upscaleState();
        const auto mask = host::upscaling::techniqueMask(upscale.support);
        if (mask != upscaleTechniqueMask) {
            while (GetMenuItemCount(techniques) > 0) DeleteMenu(techniques, 0, MF_BYPOSITION);
            for (unsigned i = 0; i < host::upscaling::techniques.size(); ++i)
                if (mask & (1u << i)) AppendMenuW(techniques, MF_STRING, 310 + i,
                                               widen(host::upscaling::techniques[i]).c_str());
            upscaleTechniqueMask = mask;
        }
        CheckMenuRadioItem(modes, 300, 305, 300 + unsigned(upscale.requested.mode), MF_BYCOMMAND);
        CheckMenuRadioItem(techniques, 310, 314, 310 + unsigned(upscale.requested.technique), MF_BYCOMMAND);
        const auto upscaleText = host::upscaling::summary(upscale) +
                                 (window.upscaleProblem.empty() ? "" : ". " + window.upscaleProblem);
#else
        const std::string upscaleText;
#endif
        const float step = std::min(seconds, .1f);
        if (options.tour) {
            auto played = game->script(frame);
            if (options.hdrProbe && (frame == options.tour / 3 || frame == 2 * options.tour / 3))
                played.edges |= 1u << unsigned(host::Key::digit5);
            game->update(listener.play(played, step), step);
        } else {
            const auto& input = listener.read();
            if ((listener.escaped() || listener.asked()) && !game->escape() && listener.escaped())
                window.closing = true;
            game->update(input, step);
        }
        // The game may change the preset itself or refuse this one. Keep its choice, like F5-F8.
        if (host::preset != host::steps[quality].preset) {
            window.quality = host::preset;
            quality = host::firstStep(host::preset);
        }
        const auto [w, h] = host::renderSize(width, height, host::pictureShare(host::steps[quality], game->renderer()), most);
        const auto title = widen(GAME_TITLE) + (window.quality ? L" | " : L" | Auto ") + describe(game->renderer(), w, h) + L" | F5-F8" +
                           (upscaleText.empty() ? L"" : L" | " + widen(upscaleText));
        if (title != lastTitle)
            SetWindowTextW(window.handle, title.c_str());
        lastTitle = title;
        game->draw(w, h);
        live.drawn();
        host::keepSettings();
        if (options.hdrProbe && (frame % 30 == 0 || frame == options.tour / 3 + 2 || frame == 2 * options.tour / 3 + 2)) {
            const auto state = game->renderer().output();
            std::cout << "hdr-probe frame=" << frame << " hdr=" << state.hdr << " format=" << state.format
                      << " peak=" << state.peak << " displayPeak=" << state.displayPeak
                      << " paperWhite=" << state.paperWhite << " reason=\"" << state.reason << '"' << std::endl;
        }
        if (options.tour && ++frame == options.tour)
            break;
    }
    game->leave();
}
void writeFileText(const fs::path& file, std::string_view text) {
    if (file.has_parent_path())
        fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("Cannot open " + file.string() + " for writing. Check the path and the access rights.");
    out.write(text.data(), std::streamsize(text.size()));
    if (!out)
        throw std::runtime_error("Cannot write all of " + file.string() + ". Check the free space on the disk.");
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

// After the last frame.
void writeRecording(const fs::path& folder, std::optional<host::Recording>& recording) {
    if (!recording)
        return;
    recording->frame();
    writeFileText(folder / "profile.json", recording->json());
    writeFileText(folder / "frames.csv", recording->csv());
    writeFileText(folder / "trace.json", recording->trace());
}

void smoke(const Options& options, std::string& stage, std::string& phase, unsigned& framesDone) {
    stage = "start";
    phase = "createGame";
    host::Listener listener(std::nullopt); // Declared before the game and destroyed after it.
    const auto game = start(options, nullptr);
    const std::string adapter = game->renderer().adapter();
    // Fixed captures preserve the requested dimensions unless a preset is explicitly tested.
    auto size = std::pair{options.width, options.height};
    if (options.qualitySet) {
        const auto choice = options.quality.value_or(host::chooseResolution(game->renderer().localMemoryHeadroom()));
        const auto& step = host::steps[host::firstStep(choice)];
        host::apply(*game, step);
        size = host::renderSize(options.width, options.height, host::pictureShare(step, game->renderer()));
        std::wcout << describe(game->renderer(), size.first, size.second) << std::endl;
    }
    if (!options.frames.empty())
        fs::create_directories(options.frames);
    stage = "run";
    std::vector<double> times;
    times.reserve(options.smoke);
    const bool wantState = !options.state.empty();
    const bool trackFrames = !options.report.empty();
    std::optional<host::Recording> recording;
    if (!options.record.empty())
        recording.emplace(options.smoke, options.warm);
    for (unsigned i = 0; i < options.smoke; ++i) {
        if (recording)
            recording->frame();
        game->observeState(wantState && i + 1 == options.smoke);
        const bool forTool = !options.gpuCapture.empty() && i + 1 == options.smoke;
        if (forTool)
            if (const auto answer = raysynapse::gpu::beginCapture(options.gpuCapture); !answer)
                throw std::runtime_error(answer.text);
        const auto t0 = Clock::now();
        phase = "Game::update";
#ifdef RS_TIER_REPLAY
        host::tierReplay(*game, i, size.first, size.second);
#else
        game->update(listener.play(game->script(i), 1.f / 60), 1.f / 60);
        phase = "Game::draw";
        game->draw(size.first, size.second);
#endif
        if (!options.frames.empty())
            game->renderer().capture(options.frames / (std::to_string(i) + ".png"));
        if (forTool)
            std::cout << raysynapse::gpu::endCapture().text << std::endl;
        framesDone = i + 1;
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (trackFrames)
            std::cout << "RS_FRAME " << framesDone << '\n' << std::flush;
    }
    game->observeState(false);
    phase = "record";
    writeRecording(options.record, recording);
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
              << " preferred=" << raysynapse::render::formatName(tex.preferredFormat)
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
    host::Listener listener(std::nullopt);
    const auto game = start(runOpts, nullptr);
    const std::string adapter = game->renderer().adapter();
    auto size = std::pair{runOpts.width, runOpts.height};
    if (options.qualitySet) {
        const auto choice = options.quality.value_or(host::chooseResolution(game->renderer().localMemoryHeadroom()));
        const auto& step = host::steps[host::firstStep(choice)];
        host::apply(*game, step);
        size = host::renderSize(runOpts.width, runOpts.height, host::pictureShare(step, game->renderer()));
    }
    const fs::path outDir = options.outDir.empty() ? fs::current_path() : options.outDir;
    fs::create_directories(outDir);
    stage = "run";
    const float dt = 1.f / schedule.fps;
    std::vector<double> times;
    times.reserve(schedule.frames.size());
    const bool trackFrames = !options.report.empty();
    std::optional<host::Recording> recording;
    if (!options.record.empty())
        recording.emplace(schedule.frames.size(), options.warm);
    for (std::size_t i = 0; i < schedule.frames.size(); ++i) {
        if (recording)
            recording->frame();
        const auto& step = schedule.frames[i];
        const bool capture = !step.shots.empty();
        game->observeState(capture);
        const auto t0 = Clock::now();
        phase = "Game::update";
        game->update(listener.play(step.input, dt), dt);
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
    phase = "record";
    writeRecording(options.record, recording);
    writeReport(options.report, true, "done", adapter, unsigned(schedule.frames.size()), times, size.first, size.second);
    std::cout << "Drew " << schedule.frames.size() << " frames" << std::endl;
}

// The program has no console window. When started from a terminal, its output is attached to that
// terminal.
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
        if (options.captureTool)
            std::cout << "Records frames: " << raysynapse::gpu::captureToolName(raysynapse::gpu::prepareCapture()) << std::endl;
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
        std::string text = error.what();
        if (dynamic_cast<const raysynapse::gpu::NoMemory*>(&error))
            text += "\nClose other programs that use the graphics card, or start with --quality low.";
        std::cerr << text << std::endl;
        if (window)
            MessageBoxW(nullptr, widen(text).c_str(), widen(GAME_TITLE).c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
}
