// Night Shift host. Owns the window or canvas, input, frame pacing, smoke runs
// and captures. Gameplay, scene content and rendering live in game.hpp.
#include "game.hpp"

#include <raysynapse/device/device.hpp>
#include <raysynapse/device/pacing.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#include "measure/frames.hpp"
#include <windows.h>
#include <windowsx.h>
#endif

namespace host {
namespace fs = std::filesystem;
using namespace raysynapse;

constexpr float pi = 3.14159265358979f;
constexpr float maxStep = .1f;        // Longest simulated step in seconds after a stall.
constexpr float smokeStep = 1.f / 60; // Fixed step for deterministic smoke runs.
constexpr unsigned maxSmokeFrames = 100000;
constexpr unsigned smokeWinFrames = 180; // Runs at least this long must clear the shift.
constexpr unsigned warmupFrames = 192;   // Measurement only. Restart after reaching the portrait.
constexpr unsigned measureFrames = warmupFrames + 720;
constexpr unsigned minExtent = 16, maxExtent = 8192;
constexpr double minScale = .25, maxScale = 2; // Render scale. game.mjs checks the same range.

// Bit layout shared with input.mjs. Zoom is held. All other bits are edges.
enum Press : unsigned {
    pressInteract = 1u << 0,
    pressFlashlight = 1u << 1,
    pressSpawn = 1u << 2,
    pressRemove = 1u << 3,
    pressFly = 1u << 4,
    pressReset = 1u << 5,
    pressSplit = 1u << 6,
    pressWeather = 1u << 7,
    pressLow = 1u << 8,
    pressNative = 1u << 9,
    pressHigh = 1u << 10,
    pressStartup = 1u << 11,
    holdZoom = 1u << 12,
    pressPortrait = 1u << 13,
    pressFreeze = 1u << 14,
    pressStats = 1u << 15,
    pressKeep = 1u << 16,
    pressGrade = 1u << 17,
    pressLayers = 1u << 18,
    pressHelp = 1u << 19, // The browser page shows its own list.
};
constexpr unsigned scaleMask = pressLow | pressNative | pressHigh | pressStartup;

float finite(float value) {
    return std::isfinite(value) ? value : 0.f;
}

// Clamp every axis to the game contract. Non-finite values become zero.
shift::Input makeInput(float forward, float right, float up, float yaw, float pitch, unsigned buttons) {
    shift::Input input;
    input.forward = std::clamp(finite(forward), -1.f, 1.f);
    input.right = std::clamp(finite(right), -1.f, 1.f);
    input.up = std::clamp(finite(up), -1.f, 1.f);
    input.yaw = std::clamp(finite(yaw), -pi, pi);
    input.pitch = std::clamp(finite(pitch), -pi, pi);
    input.interact = (buttons & pressInteract) != 0;
    input.flashlight = (buttons & pressFlashlight) != 0;
    input.spawn = (buttons & pressSpawn) != 0;
    input.remove = (buttons & pressRemove) != 0;
    input.fly = (buttons & pressFly) != 0;
    input.reset = (buttons & pressReset) != 0;
    input.split = (buttons & pressSplit) != 0;
    input.weather = (buttons & pressWeather) != 0;
    input.zoom = (buttons & holdZoom) != 0;
    input.portrait = (buttons & pressPortrait) != 0;
    input.freeze = (buttons & pressFreeze) != 0;
    input.stats = (buttons & pressStats) != 0;
    input.keep = (buttons & pressKeep) != 0;
    input.grade = (buttons & pressGrade) != 0;
    input.layers = (buttons & pressLayers) != 0;
    input.help = (buttons & pressHelp) != 0;
    if (buttons & pressLow)
        input.resolution = shift::Resolution::low;
    else if (buttons & pressNative)
        input.resolution = shift::Resolution::native;
    else if (buttons & pressHigh)
        input.resolution = shift::Resolution::high;
    else if (buttons & pressStartup)
        input.resolution = shift::Resolution::startup;
    return input;
}

float clampStep(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0)
        return 0.f;
    return float(std::min(seconds, double(maxStep)));
}

// Deterministic smoke input, shared by native and browser runs. Frame 0 shows
// the untouched start view. The first second walks up to the counter and looks
// over it through the zoom. The autopilot then plays the shift with ordinary
// look and E input. F, V and T each switch on and back off at fixed frames, so
// a shorter run is a prefix of a longer one. All three are off again before the
// win near frame 175, which leaves the last message and final view to the game.
constexpr unsigned counterFrames = 57, splitOpen = 90, splitClose = 126;
shift::Input scripted(const shift::Game& game, unsigned frame, bool ticketRun = false) {
    if (frame == 0)
        return {};
    // Follow a real parcel instead, then rejoin the ordinary run in time for the win.
    if (ticketRun && frame < counterFrames) {
        shift::Input in;
        in.spawn = frame == 1;
        in.pitch = frame >= 9 && frame < 32 ? -.03f : 0.f;
        in.zoom = frame >= 34;
        in.flashlight = frame == 12 || frame == 28;
        return in;
    }
    if (frame < counterFrames) {
        auto in = game.steer({.36f, 1.90f}, {.455f, 1.325f, .60f});
        in.zoom = frame >= 22;
        in.flashlight = frame == 8 || frame == 24;
        return in;
    }
    auto input = game.autopilot();
    input.split = frame == splitOpen || frame == splitClose;
    input.weather = frame == 130 || frame == 154;
    // Longer takes visit the clerk, then turn to see the last sleeper depart.
    input.portrait = frame == 180 || frame == 282;
    if (frame >= 283 && frame < 343) {
        const auto lever = shift::layout::lever - game.eye();
        input.yaw = (pi - std::atan2(lever.x, -lever.z)) / 60;
        input.pitch = .005f;
    }
    return input;
}

// Empty when the run met its goal. Runs too short to finish have no goal.
std::string smokeProblem(unsigned total, bool won, bool measuring) {
    if (measuring && total >= warmupFrames)
        total -= warmupFrames;
    if (won || total < smokeWinFrames)
        return {};
    return "The scripted shift was not cleared after " + std::to_string(total) + " frames";
}

void checkExtent(unsigned width, unsigned height) {
    if (width < minExtent || height < minExtent || width > maxExtent || height > maxExtent)
        throw std::invalid_argument("Choose a size from " + std::to_string(minExtent) + " to " +
                                    std::to_string(maxExtent) + " pixels per side. Received " +
                                    std::to_string(width) + "x" + std::to_string(height));
}

float checkScale(double scale) {
    if (!(scale >= minScale && scale <= maxScale)) // NaN fails
        throw std::invalid_argument("Use a render scale from 0.25 to 2");
    return float(scale);
}

std::string text(const fs::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

gpu::Config makeConfig(unsigned width, unsigned height, fs::path shaders, void* window, bool vsync,
                       bool debug, bool lowPower = false) {
    gpu::Config config{
        .width = width, .height = height, .shaderDirectory = std::move(shaders), .window = window};
    config.canvas = "#view";
    config.debug = debug;
    config.preferLowPower = lowPower;
    config.vsync = vsync;
    config.offscreenClear = {0, 0, 0, 1};
    return config;
}

// Owns one game and its device. The game holds the scene, so it is declared
// first and destroyed last. Neither object moves after construction.
struct Display {
    bool pipeline = false, probes = true, lens = false, volumes = false, keepSplit = false;
    std::optional<shift::Grade> grade{};
    bool varnish = false, ticketRun = false, layers = false;
    bool localShadows = false;
    gpu::PageFilter shadowFilter = gpu::PageFilter::soft;
    bool emitterFilter = true, activeOnly = false;
    bool mirror = true; // The floor mirrors the hall. Without it the floor shows the room bake.
    bool simple = false; // The lighter look that the page picks on a slow device.
};
class Session {
  public:
    Session(const fs::path& pack, const fs::path& models, const gpu::Config& config, float scale, Display display,
            [[maybe_unused]] bool gpuProbe = false)
        : game_(pack, models, display.varnish), width_(config.width), height_(config.height), scale_(scale), startupScale_(scale),
          ticketRun_(display.ticketRun) {
        game_.showVolumes(display.volumes);
        if (!display.pipeline) {
            if (display.layers)
                throw std::invalid_argument("Add --pipeline to select --layers");
            if (display.grade)
                throw std::invalid_argument("Colour grading requires --pipeline");
            device_ = std::make_unique<gpu::Device>(game_.scene(), config);
            return;
        }
        gpu::Quality quality{.shadowResolution = 1024, .photometric = true};
        quality.layerInspection = display.layers;
        if (display.localShadows) {
            quality.shadowPages = shift::Game::shadowPages;
            quality.pageSize = shift::Game::shadowPageSize;
            quality.pageFilter = display.shadowFilter;
        }
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
        quality.benchmark = gpuProbe;
#endif
        // The polished floor mirrors the hall. Contact shade needs the soft page filter.
        quality.screenReflections = display.mirror;
        if (display.mirror)
            quality.reflectionPlanes = shift::Game::mirrors;
        // Smooth edges. The scene draws at two thirds of the image and earlier frames fill in the
        // rest. A full-size scene cannot be rebuilt together with a mirror, and four samples per
        // pixel do not fit in memory at 3840 x 2160. Game::detail gives the pixels back.
        quality.temporalScale = gpu::TemporalScale::percent67;
        quality.ambientOcclusion = quality.pageFilter == gpu::PageFilter::soft;
        raysynapse::materials::Environment atlas;
        if (display.probes) {
            atlas = night_probe::bake();
            quality.environment = &atlas;
        }
        game_.configureLighting(display.probes, display.lens, display.layers, display.localShadows,
                                display.emitterFilter, quality.screenReflections, quality.ambientOcclusion);
        if (display.grade && !game_.setGrade(*display.grade))
            throw std::invalid_argument("Invalid colour grade. See night-shift.exe --help for ranges");
        if (display.activeOnly)
            game_.setKeepSplit(false);
        else if (display.keepSplit)
            game_.setKeepSplit(true);
#ifdef SHIFT_AUTO_SPLIT_TARGETS
        else if (!config.preferLowPower)
            game_.prepareSmallViews();
#endif
        pipeline_ = std::make_unique<gpu::Pipeline>(game_.scene(), config, quality);
        simplify(display.simple);
    }
    const char* renderer() const { return pipeline_ ? "pipeline" : "forward"; }
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
    gpu::BenchmarkSample benchmarkSample() const { return pipeline_->benchmarkSample(); }
#endif
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Returns true once the shift is complete. Zero extents skip the frame.
    bool frame(const shift::Input& input, float dt, unsigned width, unsigned height) {
        if (!width || !height)
            return game_.won();
        if (width != width_ || height != height_) {
            if (pipeline_)
                pipeline_->resize(width, height);
            else
                device_->resize(width, height);
            width_ = width;
            height_ = height;
        }
        switch (input.resolution) {
        case shift::Resolution::low:
            scale_ = .75f;
            break;
        case shift::Resolution::native:
            scale_ = 1;
            break;
        case shift::Resolution::high:
            scale_ = 1.5f;
            break;
        case shift::Resolution::startup:
            scale_ = startupScale_;
            break;
        case shift::Resolution::keep:
            break;
        }
        game_.step(input, dt);
        if (pipeline_)
            game_.draw(*pipeline_, width_, height_, scale_);
        else
            game_.draw(*device_, width_, height_, scale_);
        return game_.won();
    }
    // Advance the scripted run by one fixed step.
    bool smoke(unsigned index, unsigned width, unsigned height, bool measuring, bool switchScale) {
        if (measuring && index + 1 == warmupFrames)
            return frame(shift::Input{.reset = true}, smokeStep, width, height);
        if (measuring && index >= warmupFrames)
            index -= warmupFrames;
        auto input = scripted(game_, index, ticketRun_);
        if (switchScale && input.split)
            input.resolution = index == splitOpen ? shift::Resolution::low : shift::Resolution::native;
        return frame(input, smokeStep, width, height);
    }
    [[nodiscard]] std::string adapter() const { return pipeline_ ? pipeline_->adapter() : device_->adapter(); }
    [[nodiscard]] float scale() const { return scale_; }
    void setKeepSplit(bool enabled) {
        if (pipeline_)
            game_.setKeepSplit(enabled);
    }
    [[nodiscard]] bool keepSplit() const { return pipeline_ && game_.keepSplit(); }
    [[nodiscard]] bool setGrade(shift::Grade value) { return game_.setGrade(value); }
    // Off the timing path, confirm the route actually spawned a parcel and
    // inspect the material bound to its draw, rather than echoing the option.
    [[nodiscard]] int ticketSurface() const {
        if (!ticketRun_ || !game_.status().parcels)
            return 0;
        const auto& scene = game_.scene();
        for (const auto& draw : scene.draws) {
            const auto& material = scene.materials[draw.material];
            if (material.name == "Night Shift parcel label")
                return material.orm >= 0 ? 2 : 1;
        }
        return 0;
    }
    [[nodiscard]] bool gradeEnabled() const { return game_.gradeEnabled(); }
    [[nodiscard]] bool layersEnabled() const { return game_.layersEnabled(); }
    // Resident local shadow pages after the last view. Zero with the option off.
    [[nodiscard]] unsigned shadowPages() const { return pipeline_ ? pipeline_->shadowStats().pages : 0; }
    [[nodiscard]] bool emitterFilter() const { return game_.emitterFilter(); }
    void simplify(bool enabled) {
        if (!pipeline_ || game_.simple() == enabled)
            return;
        game_.simplify(enabled);
        pipeline_->selectViews(game_.views());
    }
    [[nodiscard]] const char* shade() const { return game_.shade(); }
    [[nodiscard]] const char* floorTechnique() const { return game_.floorTechnique(); }
    bool toggleGrade() { return game_.toggleGrade(); }
    [[nodiscard]] bool splitReady() const { return pipeline_ && game_.splitReady(); }
    [[nodiscard]] double targetBytes(unsigned index) const { return game_.targetBytes(index); }
    [[nodiscard]] unsigned layoutChanges() const { return game_.layoutChanges(); }
    [[nodiscard]] unsigned viewWidth() const { return game_.viewWidth(); }
    [[nodiscard]] unsigned viewHeight() const { return game_.viewHeight(); }
    // How the last main view smoothed its edges, and the size its scene was drawn at.
    [[nodiscard]] const gpu::TemporalState& smoothing() const { return game_.smoothing(); }
    [[nodiscard]] const char* smoothingName() const {
        if (!pipeline_)
            return "off";
        switch (smoothing().technique) {
        case gpu::TemporalTechnique::supersampled:
            return "supersampled";
        case gpu::TemporalTechnique::shared:
            return "shared";
        case gpu::TemporalTechnique::stock:
            return "stock";
        default:
            return "off";
        }
    }
    [[nodiscard]] float zoom() const { return game_.zoom(); }
    [[nodiscard]] bool frozen() const { return game_.status().frozen; }
    [[nodiscard]] bool counting() const { return game_.counting(); }
    [[nodiscard]] double counter(unsigned view, unsigned metric) const {
        const auto* t = game_.counters(view);
        if (!t)
            return -1;
        switch (metric) {
        case 0:
            return double(t->pixels);
        case 1:
            return double(t->opaque.calls + t->transparent.calls);
        case 2:
            return double(t->opaque.instances + t->transparent.instances);
        case 3:
            return double(t->opaque.triangles + t->transparent.triangles);
        default:
            return -1;
        }
    }
    // Fallbacks the game took while loading the station.
    [[nodiscard]] std::span<const std::string> notes() const { return game_.notes(); }
    // Compare against the same nearest-pixel request as scaledTarget. Rounding
    // an odd half-window alone does not mean that a resource limit was hit.
    [[nodiscard]] std::optional<double> limitedScale() const {
        const unsigned mainWidth = game_.status().split && width_ >= 64 ? width_ / 2 : width_;
        const auto asked = [&](unsigned shown, unsigned size) {
            return std::abs(shown - size * double(scale_)) <= 1 + size * .001;
        };
        if (!viewWidth() || !viewHeight() || (asked(viewWidth(), mainWidth) && asked(viewHeight(), height_)))
            return {};
        return std::sqrt((double(viewWidth()) * viewHeight()) / (double(mainWidth) * height_));
    }
#ifndef __EMSCRIPTEN__
    void capture(const fs::path& path) const { pipeline_ ? pipeline_->capture(path) : device_->capture(path); }
#endif

  private:

    shift::Game game_;
    std::unique_ptr<gpu::Device> device_;
    std::unique_ptr<gpu::Pipeline> pipeline_;
    unsigned width_, height_;
    float scale_;
    const float startupScale_;
    const bool ticketRun_;
};
} // namespace host

#ifdef __EMSCRIPTEN__
// Browser entry points. game.mjs owns the canvas, input and animation frames.
// Every call returns -1 on failure and leaves the message in gameFailure().
namespace {
std::unique_ptr<host::Session> session;
std::string failure, adapterText, notesText;

template <class Body> int guarded(Body&& body) {
    try {
        return body();
    } catch (const std::exception& e) {
        failure = e.what();
    } catch (...) {
        failure = "Unknown failure";
    }
    std::cerr << "Night Shift: " << failure << '\n';
    session.reset();
    return -1;
}

// Draws one frame through body, which returns the win state.
template <class Body> int drive(unsigned width, unsigned height, Body&& body) {
    if (!session) {
        failure = "Start the game before drawing frames";
        return -1;
    }
    return guarded([&] {
        host::checkExtent(width, height);
        return body(*session) ? 1 : 0;
    });
}
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE int startGame(unsigned width, unsigned height, double scale, int flags) {
    session.reset();
    failure.clear();
    notesText.clear();
    return guarded([&] {
        host::checkExtent(width, height);
        const float renderScale = host::checkScale(scale);
        const host::fs::path pack = "/night-line.pack";
        if (!host::fs::exists(pack))
            throw std::runtime_error("The page is missing night-line.pack. Rebuild with -DSTATION_PACK");
        session = std::make_unique<host::Session>(
            pack, "/", host::makeConfig(width, height, "/shaders", nullptr, true, false), renderScale,
            host::Display{.pipeline = bool(flags & 1), .probes = !(flags & 2), .lens = bool(flags & 4),
                          .volumes = bool(flags & 8), .varnish = bool(flags & 16), .ticketRun = bool(flags & 32),
                          .layers = bool(flags & 64),
                          .localShadows = bool(flags & (128 | 256 | 512)),
                          .shadowFilter = flags & 512   ? raysynapse::gpu::PageFilter::hard
                                          : flags & 256 ? raysynapse::gpu::PageFilter::compact
                                                        : raysynapse::gpu::PageFilter::soft,
                          .emitterFilter = !(flags & 1024), .mirror = !(flags & 2048), .simple = bool(flags & 4096)});
        adapterText = session->adapter();
        for (const auto& note : session->notes())
            notesText += (notesText.empty() ? "" : "\n") + note;
        return 0;
    });
}
EMSCRIPTEN_KEEPALIVE float gameRenderScale() {
    return session ? session->scale() : 0;
}
EMSCRIPTEN_KEEPALIVE unsigned gameLayoutChanges() {
    return session ? session->layoutChanges() : 0;
}
EMSCRIPTEN_KEEPALIVE double gameEffectiveScale() {
    return session ? session->limitedScale().value_or(session->scale()) : 0;
}
EMSCRIPTEN_KEEPALIVE unsigned gameViewWidth() {
    return session ? session->viewWidth() : 0;
}
EMSCRIPTEN_KEEPALIVE unsigned gameViewHeight() {
    return session ? session->viewHeight() : 0;
}
EMSCRIPTEN_KEEPALIVE void setKeepSplit(int enabled) {
    if (session)
        session->setKeepSplit(enabled != 0);
}
EMSCRIPTEN_KEEPALIVE int gameKeepSplit() { return session && session->keepSplit(); }
EMSCRIPTEN_KEEPALIVE int gameSetGrade(float ev, float temperature, float contrast, float saturation) {
    return session && session->setGrade({ev, temperature, contrast, saturation});
}
EMSCRIPTEN_KEEPALIVE int gameTicketSurface() { return session ? session->ticketSurface() : 0; }
EMSCRIPTEN_KEEPALIVE unsigned gameShadowPages() { return session ? session->shadowPages() : 0; }
EMSCRIPTEN_KEEPALIVE int gameGradeEnabled() { return session && session->gradeEnabled(); }
EMSCRIPTEN_KEEPALIVE int gameLayers() { return session && session->layersEnabled(); }
EMSCRIPTEN_KEEPALIVE int gameEmitterFilter() { return session && session->emitterFilter(); }
// The page picks the lighter look on a slow device. gameFloor names what the floor shows and
// gameShade how finely contact shade is sampled.
EMSCRIPTEN_KEEPALIVE void gameSimplify(int enabled) {
    if (session)
        session->simplify(enabled != 0);
}
EMSCRIPTEN_KEEPALIVE const char* gameShade() { return session ? session->shade() : "off"; }
EMSCRIPTEN_KEEPALIVE const char* gameFloor() { return session ? session->floorTechnique() : "off"; }
// How edges are smoothed, and how wide or high the scene behind the main view is.
EMSCRIPTEN_KEEPALIVE const char* gameSmoothing() { return session ? session->smoothingName() : "off"; }
EMSCRIPTEN_KEEPALIVE unsigned gameSceneSize(int high) {
    return !session ? 0 : high ? session->smoothing().height : session->smoothing().width;
}
EMSCRIPTEN_KEEPALIVE int gameToggleGrade() { return session && session->toggleGrade(); }
EMSCRIPTEN_KEEPALIVE int gameSplitReady() { return session && session->splitReady(); }
EMSCRIPTEN_KEEPALIVE double gameTargetBytes(unsigned index) {
    return session ? session->targetBytes(index) : -1;
}
EMSCRIPTEN_KEEPALIVE int gameFrozen() { return session && session->frozen(); }
EMSCRIPTEN_KEEPALIVE int gameStats() { return session && session->counting(); }
EMSCRIPTEN_KEEPALIVE double gameCounter(unsigned view, unsigned metric) {
    return session ? session->counter(view, metric) : -1;
}
EMSCRIPTEN_KEEPALIVE float gameZoom() {
    return session ? session->zoom() : 0;
}

EMSCRIPTEN_KEEPALIVE int stepGame(double dt, unsigned width, unsigned height, float forward, float right,
                                  float up, float yaw, float pitch, unsigned buttons) {
    const auto input = host::makeInput(forward, right, up, yaw, pitch, buttons);
    return drive(width, height,
                 [&](host::Session& game) { return game.frame(input, host::clampStep(dt), width, height); });
}
// Call with frame from 0 to total - 1 on a fresh game. The last frame fails
// when a run long enough to win has not cleared the shift.
EMSCRIPTEN_KEEPALIVE int smokeGame(unsigned frame, unsigned total, unsigned width, unsigned height,
                                   int measuring, int switchScale) {
    if (!total || total > host::maxSmokeFrames || frame >= total) {
        failure = "Smoke frame outside 1 to 100000 frames";
        return -1;
    }
    if (measuring && total > host::measureFrames) {
        failure = "Use up to 912 frames with ?measure";
        return -1;
    }
    const int code = drive(width, height, [&](host::Session& game) {
        return game.smoke(frame, width, height, measuring != 0, switchScale != 0);
    });
    if (code < 0 || frame + 1 < total)
        return code;
    const auto problem = host::smokeProblem(total, code == 1, measuring != 0);
    if (problem.empty())
        return code;
    failure = problem;
    return -1;
}
EMSCRIPTEN_KEEPALIVE const char* gameFailure() {
    return failure.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* gameAdapter() {
    return adapterText.c_str();
}
// Loading fallbacks, one per line. Empty when the station loaded in full.
EMSCRIPTEN_KEEPALIVE const char* gameNotes() {
    return notesText.c_str();
}
EMSCRIPTEN_KEEPALIVE void stopGame() {
    session.reset();
}
}

#else
namespace host {
using Clock = std::chrono::steady_clock;

constexpr float mouseSensitivity = .0025f; // Radians per mouse count.
constexpr float turnRate = 1.8f;           // Radians per second for arrow keys.

// Physical key positions as scan codes, extended keys offset by 0x100. Layout
// independent like KeyboardEvent.code in the browser.
enum Scan : unsigned {
    scanEscape = 0x01,
    scan1 = 0x02,
    scan2 = 0x03,
    scan3 = 0x04,
    scan0 = 0x0B,
    scanQ = 0x10,
    scanW = 0x11,
    scanE = 0x12,
    scanR = 0x13,
    scanT = 0x14,
    scanI = 0x17,
    scanP = 0x19,
    scanA = 0x1E,
    scanS = 0x1F,
    scanD = 0x20,
    scanF = 0x21,
    scanG = 0x22,
    scanH = 0x23,
    scanJ = 0x24,
    scanK = 0x25,
    scanBacktick = 0x29,
    scanZ = 0x2C,
    scanX = 0x2D,
    scanC = 0x2E,
    scanV = 0x2F,
    scanN = 0x31,
    scanSpace = 0x39,
    scanUp = 0x148,
    scanLeft = 0x14B,
    scanRight = 0x14D,
    scanDown = 0x150,
};

unsigned edgeFor(unsigned code) {
    switch (code) {
    case scan1:
        return pressLow;
    case scan2:
        return pressNative;
    case scan3:
        return pressHigh;
    case scan0:
        return pressStartup;
    case scanE:
        return pressInteract;
    case scanF:
        return pressFlashlight;
    case scanN:
        return pressSpawn;
    case scanX:
        return pressRemove;
    case scanBacktick:
        return pressFly;
    case scanR:
        return pressReset;
    case scanC:
        return pressPortrait;
    case scanP:
        return pressFreeze;
    case scanH:
        return pressHelp;
    case scanG:
        return pressStats;
    case scanI:
        return pressLayers;
    case scanJ:
        return pressGrade;
    case scanK:
        return pressKeep;
    case scanV:
        return pressSplit;
    case scanT:
        return pressWeather;
    default:
        return 0;
    }
}

std::wstring widen(std::string_view value) {
    if (value.empty())
        return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0);
    std::wstring out(size_t(std::max(count, 0)), L'\0');
    if (count > 0)
        MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count);
    return out;
}

std::string narrow(std::wstring_view value) {
    if (value.empty())
        return {};
    const int count =
        WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(count, 0)), '\0');
    if (count > 0)
        WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count, nullptr, nullptr);
    return out;
}

fs::path executableDirectory() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
        if (!length)
            throw std::runtime_error("Cannot locate the executable");
        if (length < buffer.size()) {
            buffer.resize(length);
            return fs::path(buffer).parent_path();
        }
        if (buffer.size() > 32768)
            throw std::runtime_error("Executable path too long");
        buffer.resize(buffer.size() * 2);
    }
}

struct Options {
    fs::path pack, capture;
    unsigned width = 1280, height = 720, smoke = 0;
    unsigned limit = 0; // Frames per second. 0 is uncapped.
    float scale = 1;
    bool vsync = true, fps = false, visible = false, debug = false, help = false;
    bool measure = false, switchScale = false, gpuProbe = false, lowPower = false;
    Display display;
};

constexpr std::string_view usage = R"(Night Shift player for Windows D3D12

Usage
  night-shift.exe [options]

Options
  --pipeline       Photometric lights, shadows, probes and temporal anti-aliasing
  --keep-split     Reserve both camera layouts at startup with --pipeline
  --active-only    Skip the automatic 1080p camera reservation with --pipeline
  --layers         Inspect camera coverage before depth testing with --pipeline
  --no-emitter-filter  Use the original route signal mesh at every distance
  --exposure EV    Pipeline exposure offset from -4 to 4 stops (default 0)
  --temperature T  Pipeline white balance from -1 cool to 1 warm (default 0)
  --contrast C     Pipeline contrast from 0.5 to 1.8 (default 1.13)
  --saturation S   Pipeline saturation from 0 to 2 (default 1.07)
  --low-power      Prefer a low-power GPU. Check the printed adapter name
  --forward        Simple forward rendering (default)
  --no-probes      Disable the room bake with --pipeline
  --no-mirror      Reflect the room bake in the floor instead of the live hall
                   with --pipeline. Faster on a small graphics card
  --simple         Draw the lighter look that the browser page picks on a slow
                   device, with --pipeline
  --varnish        Give the printed ink on spawned tickets a glossy finish
  --lines          Show debug bounds, axes and Tally’s lantern
  --lens           Focus falloff and shutter blur with --pipeline
  --local-shadows  Cast shadows from the marquee, ticket grille and flashlight
                   with --pipeline
  --compact-shadows, --hard-shadows
                   The same shadows with cheaper edges. Hard costs least
  --pack PATH      Station pack compiled by examples/night-line/build.mjs
                   Default <executable folder>/night-line.pack
  --size WxH       Initial client or smoke size in pixels. Default 1280x720
  --scale S        Render the 3D views at 0.25 to 2 times the window size
                   The HUD stays at window resolution. Default 1
  --limit HZ       Cap interactive play at 1 to 1000 frames per second
                   Default uncapped. Smoke runs ignore it
  --no-vsync       Present without waiting for vertical sync
  --fps            Print frame rate and CPU frame time once per second
  --smoke N        Play N scripted frames at 1/60 s without a person, then exit
                   From 180 frames on, exit with 1 unless the shift is cleared
  --measure        Warm up, restart at tick 191 and report per-frame samples
                   Defaults to 912 frames. Use --smoke N for a shorter prefix
  --ticket-run     Start a smoke run looking at a parcel. Pair with --varnish to compare
  --measure-switch Run --measure with V+1 at tick 90 and V+2 at tick 126
  --gpu-probe      Serialize Pipeline timestamps with --measure (GAME_GPU_PROBE build)
  --capture FILE   Save the last smoke frame as PNG. Uses --smoke 120 if absent
  --visible        Show the window during --smoke. Cannot be combined with --capture
  --debug          Enable the D3D12 debug layer from Windows Graphics Tools
  --help           Show this text

Controls
  WASD move, mouse or arrow keys look, Space up, Q down
  E interact, H all keys, F flashlight, N spawn, X remove, backtick fly, C face the clerk or return
  R reset, V overhead counter camera, T evening dust
  P freeze and fly or resume, G camera counts and storage
  K keep or release the spare camera layout with --pipeline
  J compare a supplied Pipeline grade with the original look, even while frozen
  I toggle coverage in --layers mode, including while frozen
  Hold Z for 2x zoom. Keys 1/2/3 select 0.75x/1x/1.5x render scale
  0 restores the startup scale without restarting the shift
  Click locks the mouse. Right-drag looks without locking
  Escape releases the mouse, a second Escape quits
)";

unsigned parseCount(std::wstring_view value, std::wstring_view option) {
    const auto digits = narrow(value);
    unsigned result = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), result);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
        throw std::invalid_argument("Expected a whole number after " + narrow(option) + ", received " +
                                    digits);
    return result;
}

float parseScale(std::wstring_view value, std::wstring_view option) {
    const auto digits = narrow(value);
    double result = 0; // from_chars also reads nan and inf. checkScale rejects both.
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), result);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
        throw std::invalid_argument("Expected a number after " + narrow(option) + ", received " + digits);
    return checkScale(result);
}

Options parse(const std::vector<std::wstring>& args) {
    Options options;
    bool smokeSet = false, forward = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring_view arg = args[i];
        const auto next = [&]() -> std::wstring_view {
            if (++i >= args.size())
                throw std::invalid_argument("Missing value after " + narrow(arg));
            return args[i];
        };
        if (arg == L"--help" || arg == L"-h" || arg == L"/?")
            options.help = true;
        else if (arg == L"--keep-split")
            options.display.keepSplit = true;
        else if (arg == L"--active-only")
            options.display.activeOnly = true;
        else if (arg == L"--layers")
            options.display.layers = true;
        else if (arg == L"--no-emitter-filter")
            options.display.emitterFilter = false;
        else if (arg == L"--pipeline")
            options.display.pipeline = true;
        else if (arg == L"--low-power")
            options.lowPower = true;
        else if (arg == L"--forward")
            forward = true;
        else if (arg == L"--ticket-run")
            options.display.ticketRun = true;
        else if (arg == L"--varnish")
            options.display.varnish = true;
        else if (arg == L"--lines")
            options.display.volumes = true;
        else if (arg == L"--lens")
            options.display.lens = true;
        else if (arg == L"--local-shadows")
            options.display.localShadows = true;
        else if (arg == L"--compact-shadows" || arg == L"--hard-shadows") {
            options.display.localShadows = true;
            options.display.shadowFilter =
                arg == L"--hard-shadows" ? gpu::PageFilter::hard : gpu::PageFilter::compact;
        } else if (arg == L"--no-probes")
            options.display.probes = false;
        else if (arg == L"--no-mirror")
            options.display.mirror = false;
        else if (arg == L"--simple")
            options.display.simple = true;
        else if (arg == L"--pack")
            options.pack = fs::path(next());
        else if (arg == L"--capture")
            options.capture = fs::path(next());
        else if (arg == L"--smoke") {
            options.smoke = parseCount(next(), arg);
            smokeSet = true;
        } else if (arg == L"--size") {
            const auto value = next();
            const auto x = value.find_first_of(L"xX");
            if (x == std::wstring_view::npos)
                throw std::invalid_argument("Use --size WIDTHxHEIGHT, for example 1280x720");
            options.width = parseCount(value.substr(0, x), arg);
            options.height = parseCount(value.substr(x + 1), arg);
        } else if (arg == L"--limit") {
            options.limit = parseCount(next(), arg);
            if (options.limit < 1 || options.limit > 1000)
                throw std::invalid_argument(
                    "Use --limit with 1 to 1000 frames per second, or omit it to run uncapped");
        } else if (arg == L"--scale")
            options.scale = parseScale(next(), arg);
        else if (arg == L"--no-vsync")
            options.vsync = false;
        else if (arg == L"--fps")
            options.fps = true;
        else if (arg == L"--measure" || arg == L"--measure-switch") {
            options.measure = true;
            options.switchScale = options.switchScale || arg == L"--measure-switch";
        }
        else if (arg == L"--gpu-probe")
            options.gpuProbe = true;
        else if (arg == L"--visible")
            options.visible = true;
        else if (arg == L"--debug")
            options.debug = true;
        else if (const auto option = std::ranges::find(shift::gradeOptions, arg, &shift::GradeOption::flag);
                 option != shift::gradeOptions.end()) {
            auto grade = options.display.grade.value_or(shift::Grade{});
            const auto digits = narrow(next());
            if (!option->parse(grade, digits))
                throw std::invalid_argument(std::format("Expected {} to {} after {}, received '{}'",
                                                        option->low, option->high, narrow(arg), digits));
            options.display.grade = grade;
        } else
            throw std::invalid_argument("Unknown option " + narrow(arg) + ". Run night-shift.exe --help");
    }
    if (options.help)
        return options;
    checkExtent(options.width, options.height);
    if (smokeSet && (options.smoke == 0 || options.smoke > maxSmokeFrames))
        throw std::invalid_argument("Use --smoke with 1 to 100000 frames");
    if (options.gpuProbe) {
        if (!options.measure || !options.capture.empty())
            throw std::invalid_argument("Use --gpu-probe with --measure and without --capture");
#ifndef RAYSYNAPSE_STUDIO_BENCHMARK
        throw std::invalid_argument("Rebuild with -DGAME_GPU_PROBE=ON to use --gpu-probe");
#endif
    }
    if (options.measure) {
        if (!smokeSet)
            options.smoke = measureFrames;
        smokeSet = true;
        if (options.smoke > measureFrames)
            throw std::invalid_argument("Use up to 912 frames with --measure");
    }
    if (options.display.ticketRun && !options.smoke)
        throw std::invalid_argument("Use --ticket-run with --smoke or --measure");
    if (!options.capture.empty()) {
        auto extension = options.capture.extension().wstring();
        for (auto& c : extension)
            c = wchar_t(std::towlower(c));
        if (extension != L".png")
            throw std::invalid_argument("Use a .png file name for --capture");
        if (options.visible)
            throw std::invalid_argument("--capture renders offscreen. Remove --visible");
        if (!smokeSet)
            options.smoke = 120;
    }
    if (options.visible && !smokeSet)
        throw std::invalid_argument("--visible only applies to --smoke");
    if (forward && options.display.pipeline)
        throw std::invalid_argument("Choose either --forward or --pipeline");
    if (options.display.activeOnly && (!options.display.pipeline || options.display.keepSplit))
        throw std::invalid_argument("Use --active-only with --pipeline and without --keep-split");
    if (!options.display.pipeline && options.display.keepSplit)
        throw std::invalid_argument("Add --pipeline to select --keep-split");
    if (!options.display.pipeline && options.display.layers)
        throw std::invalid_argument("Add --pipeline to select --layers");
    if (!options.display.pipeline && options.display.grade)
        throw std::invalid_argument("Add --pipeline to apply a colour grade");
    if (!options.display.pipeline &&
        (!options.display.probes || !options.display.mirror || options.display.simple || options.display.lens ||
         options.display.localShadows))
        throw std::invalid_argument(
            "Add --pipeline to select --lens, a shadow option, --no-probes, --no-mirror or --simple");
    return options;
}

// Window state shared with the message procedure. Closing only raises a flag
// so the device can be destroyed before its borrowed window.
struct Window {
    HWND handle = nullptr;
    std::array<bool, 512> held{};
    unsigned edges = 0;
    float lookX = 0, lookY = 0; // Accumulated counts, x right and y down.
    bool locked = false, dragging = false, rawMouse = false, closing = false;
    POINT last{};
    bool ticking = false;
    void (*tick)(void*) = nullptr; // Draws during the modal size loop.
    void* tickData = nullptr;
    std::exception_ptr failure;

    float key(unsigned code) const { return held[code] ? 1.f : 0.f; }

    void clip() const {
        RECT rect{};
        GetClientRect(handle, &rect);
        MapWindowPoints(handle, nullptr, reinterpret_cast<POINT*>(&rect), 2);
        ClipCursor(&rect);
    }
    void lock() {
        if (locked || !rawMouse)
            return;
        locked = true;
        dragging = false;
        clip();
        SetCursor(nullptr);
    }
    void unlock() {
        if (!locked)
            return;
        locked = false;
        ClipCursor(nullptr);
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    }
    void release() {
        held.fill(false);
        if (dragging)
            ReleaseCapture();
        dragging = false;
        unlock();
    }

    shift::Input take(float dt) {
        const float yaw = lookX * mouseSensitivity + (key(scanRight) - key(scanLeft)) * turnRate * dt;
        const float pitch = -lookY * mouseSensitivity + (key(scanUp) - key(scanDown)) * turnRate * dt;
        const auto input =
            makeInput(key(scanW) - key(scanS), key(scanD) - key(scanA), key(scanSpace) - key(scanQ), yaw,
                      pitch, edges | (key(scanZ) ? holdZoom : 0u));
        lookX = lookY = 0;
        edges = 0;
        return input;
    }
};

unsigned scanCode(WPARAM key, LPARAM data) {
    unsigned scan = unsigned(data >> 16) & 0xFF;
    if (!scan)
        scan = MapVirtualKeyW(UINT(key), MAPVK_VK_TO_VSC) & 0xFF;
    return scan | (((data >> 24) & 1) ? 0x100u : 0u);
}

LRESULT CALLBACK events(HWND handle, UINT message, WPARAM key, LPARAM data) {
    auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!window)
        return DefWindowProcW(handle, message, key, data);
    auto& w = *window;
    switch (message) {
    case WM_CLOSE:
        w.release();
        w.closing = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_KEYDOWN: {
        const unsigned code = scanCode(key, data);
        if (code == scanEscape) {
            if (w.locked)
                w.unlock();
            else
                PostMessageW(handle, WM_CLOSE, 0, 0);
            return 0;
        }
        const bool repeat = (data & (LPARAM(1) << 30)) != 0;
        w.held[code] = true;
        if (!repeat) {
            const unsigned edge = edgeFor(code);
            if (edge & scaleMask)
                w.edges &= ~scaleMask;
            w.edges |= edge;
        }
        return 0;
    }
    case WM_KEYUP:
        w.held[scanCode(key, data)] = false;
        return 0;
    case WM_KILLFOCUS:
        w.release();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(key) == WA_INACTIVE)
            w.release();
        break; // DefWindowProc assigns keyboard focus on activation.
    case WM_LBUTTONDOWN:
        SetFocus(handle);
        w.lock();
        return 0;
    case WM_RBUTTONDOWN:
        if (!w.locked) {
            w.dragging = true;
            w.last = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
            SetCapture(handle);
        }
        return 0;
    case WM_RBUTTONUP:
        if (w.dragging)
            ReleaseCapture();
        w.dragging = false;
        return 0;
    case WM_CAPTURECHANGED:
        w.dragging = false;
        return 0;
    case WM_MOUSEMOVE:
        if (w.dragging && !w.locked) {
            const POINT point{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
            w.lookX += float(point.x - w.last.x);
            w.lookY += float(point.y - w.last.y);
            w.last = point;
        }
        return 0;
    case WM_INPUT:
        if (w.locked) {
            RAWINPUT raw{};
            UINT size = sizeof(raw);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(data), RID_INPUT, &raw, &size,
                                sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                w.lookX += float(raw.data.mouse.lLastX);
                w.lookY += float(raw.data.mouse.lLastY);
            }
        }
        return DefWindowProcW(handle, message, key, data);
    case WM_SETCURSOR:
        if (w.locked && LOWORD(data) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_SIZE:
    case WM_MOVE:
        if (w.locked)
            w.clip();
        return 0;
    case WM_ENTERSIZEMOVE:
        SetTimer(handle, 1, 15, nullptr);
        return 0;
    case WM_EXITSIZEMOVE:
        KillTimer(handle, 1);
        return 0;
    case WM_TIMER:
        // Keep drawing while Windows runs its modal size loop. Exceptions
        // must not cross the system callback, so they wait for the main loop.
        if (key == 1 && w.tick && !w.ticking && !w.failure && !w.closing) {
            w.ticking = true;
            try {
                w.tick(w.tickData);
            } catch (...) {
                w.failure = std::current_exception();
            }
            w.ticking = false;
        }
        return 0;
    }
    return DefWindowProcW(handle, message, key, data);
}

// Creates a hidden window bound to state. The caller destroys it after the
// device that borrows it.
HWND createWindow(Window& state, unsigned width, unsigned height) {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = events;
    cls.lpszClassName = L"RaySynapseNightShift";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("Cannot register the window class. Windows error " + std::to_string(GetLastError()));
    RECT rect{0, 0, LONG(width), LONG(height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND handle = CreateWindowW(cls.lpszClassName, L"Night Shift", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr,
                                nullptr, cls.hInstance, nullptr);
    if (!handle)
        throw std::runtime_error("Cannot create the game window. Windows error " + std::to_string(GetLastError()));
    state.handle = handle;
    SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    const RAWINPUTDEVICE mouse{0x01, 0x02, 0, handle};
    state.rawMouse = RegisterRawInputDevices(&mouse, 1, sizeof(mouse)) != FALSE;
    if (!state.rawMouse)
        std::cerr << "Raw mouse input unavailable. Right-drag or arrow keys still look around\n";
    return handle;
}

// Detaches the procedure state before destroying the window.
void destroyWindow(Window& state) {
    if (!state.handle)
        return;
    state.release();
    if (IsWindow(state.handle)) {
        SetWindowLongPtrW(state.handle, GWLP_USERDATA, 0);
        DestroyWindow(state.handle);
    }
    state.handle = nullptr;
}

// Returns false after a request to close the window.
bool pump(const Window& window) {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT)
            return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !window.closing;
}

// Blocks until a frame is due or a message arrives, so a low cap never delays
// input or closing. An ordinary timer takes over before Windows 10 1803, and a
// millisecond timeout if neither timer is available.
class FrameWait {
  public:
    FrameWait() {
        constexpr DWORD highResolution = 2; // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, absent from older SDKs.
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, highResolution, TIMER_ALL_ACCESS);
        if (!timer_)
            timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }
    ~FrameWait() {
        if (timer_)
            CloseHandle(timer_);
    }
    FrameWait(const FrameWait&) = delete;
    FrameWait& operator=(const FrameWait&) = delete;

    void wait(double seconds) const {
        if (!(seconds > 0))
            return;
        LARGE_INTEGER due{};
        due.QuadPart = -LONGLONG(std::ceil(seconds * 1e7)); // Relative, in 100 ns units.
        const bool armed = timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
        const DWORD timeout = armed ? INFINITE : DWORD(std::ceil(seconds * 1000));
        if (MsgWaitForMultipleObjectsEx(armed ? 1 : 0, armed ? &timer_ : nullptr, timeout, QS_ALLINPUT,
                                        MWMO_INPUTAVAILABLE) == WAIT_FAILED)
            Sleep(1);
    }

  private:
    HANDLE timer_ = nullptr;
};

struct Paths {
    fs::path pack, shaders, models;
};

Paths locate(const Options& options) {
    const auto directory = executableDirectory();
    Paths paths{options.pack.empty() ? directory / "night-line.pack" : fs::absolute(options.pack),
                directory / "shaders", directory};
    if (!fs::is_regular_file(paths.pack))
        throw std::runtime_error(
            "Missing station pack " + text(paths.pack) +
            ". Build it with node examples/night-line/build.mjs --out out/night-line and "
            "rebuild the game, or pass --pack PATH");
    if (!fs::is_directory(paths.shaders))
        throw std::runtime_error("Missing shader folder " + text(paths.shaders) +
                                 ". Rebuild the game target");
    return paths;
}

void warn(const Session& session) {
    if (std::string_view(session.renderer()) == "pipeline")
        std::cout << "EmitterFilter " << int(session.emitterFilter()) << '\n';
    for (const auto& note : session.notes())
        std::cerr << "Night Shift warning. " << note << '\n';
}

// Empty at the default scale, so default output stays the same.
std::string scaleText(float scale) {
    return scale == 1 ? std::string{} : std::format(" | scale {}", scale);
}

// Fit the client uniformly to the swap chain. Independent axis clamps stretch
// the camera and HUD when the player spans multiple monitors.
constexpr std::pair<unsigned, unsigned> fitClient(unsigned width, unsigned height) {
    const unsigned longest = std::max(width, height);
    if (longest <= maxExtent)
        return {width, height};
    const auto fit = [longest](unsigned side) {
        const auto rounded = (std::uint64_t(side) * maxExtent + longest / 2) / longest;
        return std::max(minExtent, unsigned(rounded));
    };
    return {fit(width), fit(height)};
}
static_assert(fitClient(3841, 2160) == std::pair{3841u, 2160u});
static_assert(fitClient(11520, 2160) == std::pair{8192u, 1536u});
static_assert(fitClient(2160, 11520) == std::pair{1536u, 8192u});

int runSmoke(const Options& options) {
    measure::Frames samples(options.measure ? options.smoke : 0);
    const auto paths = locate(options);
    if (options.limit)
        std::cerr
            << "Night Shift warning. --limit applies to interactive play only. This smoke run ignores it\n";
    if (!options.capture.empty() && options.capture.has_parent_path())
        fs::create_directories(options.capture.parent_path());
    Window window;
    struct Guard {
        Window& window;
        ~Guard() { destroyWindow(window); }
    } guard{window};
    if (options.visible) {
        createWindow(window, options.width, options.height);
        ShowWindow(window.handle, SW_SHOW);
    }
    unsigned frames = 0;
    bool won = false;
    double cpu = 0;
    auto scaleReport = scaleText(options.scale);
    {
        Session session(paths.pack, paths.models,
                        makeConfig(options.width, options.height, paths.shaders, window.handle, options.vsync,
                                   options.debug, options.lowPower),
                        options.scale, options.display, options.gpuProbe);
        std::cout << "Adapter " << session.adapter() << '\n';
        std::cout << "Renderer " << session.renderer() << '\n';
        if (options.gpuProbe && std::string_view(session.renderer()) != "pipeline")
            throw std::invalid_argument("--gpu-probe needs the Pipeline renderer");
        warn(session);
        for (; frames < options.smoke; ++frames) {
            if (window.handle && !pump(window)) {
                std::cerr << "Window closed before the smoke run finished\n";
                break;
            }
            const auto start = Clock::now();
            won = session.smoke(frames, options.width, options.height, options.measure, options.switchScale);
            const auto elapsed = Clock::now() - start;
            cpu += std::chrono::duration<double, std::milli>(elapsed).count();
            if (options.measure) {
                samples.next(start, elapsed, session.viewWidth(), session.viewHeight(), won);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
                if (options.gpuProbe)
                    samples.gpu(session.benchmarkSample());
#endif
            }
        }
        if (options.measure) {
            if (options.display.ticketRun) {
                const auto surface = session.ticketSurface();
                std::cout << "TicketSurface " << (surface == 2 ? "gloss" : surface == 1 ? "matte" : "missing") << '\n';
            }
            if (options.display.localShadows)
                std::cout << "LocalShadows " << session.shadowPages() << '\n';
            if (options.display.grade)
                std::cout << "GradeEnabled " << int(session.gradeEnabled()) << '\n';
            std::cout << "Layouts " << session.layoutChanges() << '\n';
            std::cout << "KeepSplit " << int(session.keepSplit()) << ' ' << int(session.splitReady()) << ' '
                      << std::int64_t(session.targetBytes(0)) << ' ' << std::int64_t(session.targetBytes(1)) << ' '
                      << std::int64_t(session.targetBytes(2)) << '\n';
        }
        if (options.display.layers)
            std::cout << "Layers " << int(session.layersEnabled()) << '\n';
        if (options.display.pipeline)
            std::cout << "Floor " << session.floorTechnique() << "\nShade " << session.shade() << "\nSmoothing "
                      << session.smoothingName() << ' '
                      << session.smoothing().width << 'x' << session.smoothing().height << '\n';
        samples.write(std::cout);
        if (const auto effective = session.limitedScale())
            scaleReport = std::format(" | scale {} (effective {:.5g}, main {}x{})", session.scale(),
                                      *effective, session.viewWidth(), session.viewHeight());
        if (!options.capture.empty())
            session.capture(options.capture);
    }
    std::cout << "Smoke frames " << frames << " of " << options.smoke << " | size " << options.width << "x"
              << options.height << scaleReport << " | won " << (won ? "yes" : "no")
              << " | mean CPU " << (frames ? cpu / frames : 0.) << " ms";
    if (!options.capture.empty())
        std::cout << " | capture " << text(options.capture);
    std::cout << '\n';
    if (frames != options.smoke)
        return 1;
    const auto problem = smokeProblem(options.smoke, won, options.measure);
    if (problem.empty())
        return 0;
    std::cerr << "Night Shift: " << problem << '\n';
    return 1;
}

class Player {
  public:
    Player(const Options& options, Paths paths)
        : options_(options), paths_(std::move(paths)), pacer_(options.limit) {
        createWindow(window_, options.width, options.height);
        window_.tickData = this;
        window_.tick = [](void* self) {
            auto& player = *static_cast<Player*>(self);
            if (player.pace().status != gpu::FramePacer::Status::wait)
                player.frame();
        };
        try {
            build(options.width, options.height);
        } catch (...) {
            destroyWindow(window_);
            throw;
        }
    }
    ~Player() {
        session_.reset();
        destroyWindow(window_);
    }
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    void run() {
        ShowWindow(window_.handle, SW_SHOW);
        SetForegroundWindow(window_.handle);
        previous_ = rateStart_ = Clock::now();
        while (pump(window_)) {
            if (window_.failure)
                recover(std::exchange(window_.failure, nullptr));
            if (const auto step = pace(); step.status == gpu::FramePacer::Status::wait) {
                wait_.wait(step.deadline - seconds());
                continue; // Handle messages, then ask again.
            }
            try {
                if (!frame())
                    WaitMessage();
            } catch (...) {
                recover(std::current_exception());
            }
        }
    }

  private:
    Options options_;
    Paths paths_;
    gpu::FramePacer pacer_;
    FrameWait wait_;
    const Clock::time_point start_ = Clock::now();
    Window window_;
    std::unique_ptr<Session> session_;
    std::wstring adapter_;
    Clock::time_point previous_, rateStart_;
    unsigned frames_ = 0, rebuilds_ = 0;
    double cpu_ = 0;
    bool won_ = false;

    [[nodiscard]] double seconds() const {
        return std::chrono::duration<double>(Clock::now() - start_).count();
    }
    // Takes the permit when a frame is due. Any status but wait draws.
    [[nodiscard]] gpu::FramePacer::Step pace() { return pacer_.step(seconds()); }

    void build(unsigned width, unsigned height) {
        session_.reset();
        session_ = std::make_unique<Session>(
            paths_.pack, paths_.models,
            makeConfig(width, height, paths_.shaders, window_.handle, options_.vsync, options_.debug, options_.lowPower),
            options_.scale, options_.display);
        const auto name = session_->adapter();
        adapter_ = widen(name + " | " + session_->renderer());
        std::cout << "Adapter " << name << (options_.vsync ? " | vsync" : " | no vsync");
        if (options_.limit)
            std::cout << " | limit " << options_.limit << " fps";
        std::cout << scaleText(options_.scale) << '\n';
        warn(*session_);
        won_ = false;
        title(L"starting");
    }

    // Rebuild the device and game after a failure such as device removal.
    // A third failure ends the run with the message.
    void recover(std::exception_ptr error) {
        std::string message = "Unknown failure";
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& e) {
            message = e.what();
        } catch (...) {
        }
        if (++rebuilds_ > 2)
            throw std::runtime_error("Rendering failed again after two rebuilds. " + message);
        std::cerr << "Rendering failed. " << message << "\nRebuilding the device. The shift restarts\n";
        window_.release();
        RECT rect{};
        GetClientRect(window_.handle, &rect);
        const auto [width, height] = fitClient(unsigned(std::max(LONG(minExtent), rect.right - rect.left)),
                                               unsigned(std::max(LONG(minExtent), rect.bottom - rect.top)));
        build(width, height);
    }

    void title(std::wstring_view status) {
        std::wstring line = L"Night Shift  |  " + std::wstring(status) + L"  |  " + adapter_ + L"  |  ";
        if (options_.display.layers)
            line += session_->layersEnabled() ? L"Layers on (I)  |  " : L"Layers off (I)  |  ";
        if (won_)
            line += L"Shift complete. R starts another";
        else if (window_.locked)
            line += L"Esc releases the mouse";
        else
            line += L"Click to look, right-drag also looks";
        SetWindowTextW(window_.handle, line.c_str());
    }

    // Draw one frame. Returns false when the window has no drawable area.
    bool frame() {
        const auto now = Clock::now();
        const float dt = clampStep(std::chrono::duration<double>(now - previous_).count());
        previous_ = now;
        RECT rect{};
        GetClientRect(window_.handle, &rect);
        const unsigned width = unsigned(std::max(0L, rect.right - rect.left));
        const unsigned height = unsigned(std::max(0L, rect.bottom - rect.top));
        if (IsIconic(window_.handle) || width < minExtent || height < minExtent)
            return false;
        const auto input = window_.take(dt);
        const auto start = Clock::now();
        const auto [bufferWidth, bufferHeight] = fitClient(width, height);
        won_ = session_->frame(input, dt, bufferWidth, bufferHeight);
        const auto end = Clock::now();
        cpu_ += std::chrono::duration<double, std::milli>(end - start).count();
        ++frames_;
        const double elapsed = std::chrono::duration<double>(end - rateStart_).count();
        if (elapsed >= 1) {
            const double fps = frames_ / elapsed, ms = cpu_ / std::max(frames_, 1u);
            const auto limited = session_->limitedScale();
            const auto effective = limited ? std::format(" (effective {:.5g})", *limited) : std::string{};
            wchar_t status[128];
            std::swprintf(status, std::size(status), L"%.0f fps  %.1f ms  |  %ux%u  scale %.6g%ls  zoom %.2fx",
                          fps, ms, session_->viewWidth(), session_->viewHeight(), session_->scale(),
                          widen(effective).c_str(), session_->zoom());
            title(status);
            if (options_.fps) {
                const auto report =
                    limited ? std::format(" | scale {}{}", session_->scale(), effective) : std::string{};
                std::printf("%.1f fps | %.2f ms CPU incl. present | %ux%u%s\n", fps, ms, width, height,
                            report.c_str());
            }
            frames_ = 0;
            cpu_ = 0;
            rateStart_ = end;
        }
        return true;
    }
};
} // namespace host

int wmain(int argc, wchar_t** argv) {
    bool dialog = false;
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto options = host::parse(std::vector<std::wstring>(argv + std::min(argc, 1), argv + argc));
        if (options.help) {
            std::cout << host::usage;
            return 0;
        }
        if (options.smoke)
            return host::runSmoke(options);
        dialog = true;
        host::Player player(options, host::locate(options));
        player.run();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Night Shift: " << e.what() << '\n';
        if (dialog) {
            const auto message = host::widen(e.what()) + L"\n\nRun night-shift.exe --help for options.";
            MessageBoxW(nullptr, message.c_str(), L"Night Shift", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
#endif
