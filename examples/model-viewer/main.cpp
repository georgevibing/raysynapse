#ifdef MODEL_VIEWER_RUN_TESTS

#include "tests.hpp"

int main() {
    return model_viewer::runTests();
}

#elif defined(__EMSCRIPTEN__)

#include "viewer.hpp"
#include "orrery.hpp"
#include <emscripten/emscripten.h>
#include <algorithm>
#include <cmath>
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

static int loadModel(int useExample, int varnish, bool keepClip) {
    try {
        g_fallbackError.clear();
        if (useExample == 5 || useExample == 6)
            return webViewer().load({}, {}, {}, model_viewer::orrery(useExample == 5)) ? 1 : 0;
        if (useExample == 2) return webViewer().load("/demo.pack", "/demo.stage", {}, {}, varnish != 0) ? 1 : 0;
        if (useExample == 3) return webViewer().load("/demo.rig", {}, {}, {}, false, keepClip) ? 1 : 0;
        if (useExample == 4)
            return webViewer().load("/demo.pack", "/demo.stage", "/demo.rig", {}, varnish != 0, keepClip) ? 1 : 0;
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

EMSCRIPTEN_KEEPALIVE int rs_load(int useExample, int varnish) { return loadModel(useExample, varnish, false); }
EMSCRIPTEN_KEEPALIVE int rs_reload_clip(int staged, int varnish) {
    return loadModel(staged ? 4 : 3, varnish, true);
}
EMSCRIPTEN_KEEPALIVE unsigned rs_recoveries() { return webViewer().recoveryCount(); }
EMSCRIPTEN_KEEPALIVE int rs_has_scene() { return webViewer().hasScene(); }
EMSCRIPTEN_KEEPALIVE int rs_set_upscale(unsigned mode, unsigned technique) {
    g_fallbackError.clear();
    return webViewer().setUpscale({raysynapse::gpu::UpscaleMode(mode), raysynapse::gpu::UpscaleTechnique(technique)});
}
EMSCRIPTEN_KEEPALIVE unsigned rs_upscale_choice(unsigned field) {
    const auto request = webViewer().upscaleState().requested;
    return field ? unsigned(request.technique) : unsigned(request.mode);
}
EMSCRIPTEN_KEEPALIVE unsigned rs_upscale_info(unsigned field) {
    const auto state = webViewer().upscaleState();
    switch (field) {
    case 0: return webViewer().upscaleEligible();
    case 1: return state.preparing;
    case 2: return state.heldLastPicture;
    case 3: return host::upscaling::techniqueMask(state.support);
    default: return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const char* rs_upscale_status() {
    static std::string text;
    text = host::upscaling::summary(webViewer().upscaleState());
    return text.c_str();
}

EMSCRIPTEN_KEEPALIVE float rs_view(int field) {
    // Reset returns to the newly authored orbit even if reload kept the live camera.
    const auto& stage = webViewer().presentation();
    if (stage.enabled)
        return field == 0 ? stage.yaw : field == 1 ? stage.pitch : field == 2 ? stage.zoom : stage.azimuth;
    const auto& camera = webViewer().camera;
    return field == 0 ? camera.yaw : field == 1 ? camera.pitch : field == 2 ? camera.zoom : camera.lightAzimuth;
}

EMSCRIPTEN_KEEPALIVE int rs_has_take() { return !webViewer().presentation().shots.empty(); }
EMSCRIPTEN_KEEPALIVE int rs_take_key(int code) { return webViewer().takeKey(code); }
EMSCRIPTEN_KEEPALIVE int rs_take_seek(unsigned frame) { return webViewer().seekTake(frame); }
EMSCRIPTEN_KEEPALIVE int rs_take_playing() { return webViewer().take().playing(); }
EMSCRIPTEN_KEEPALIVE double rs_take_frame() { return webViewer().take().frame(); }
EMSCRIPTEN_KEEPALIVE void rs_take_advance(double dt) { webViewer().advanceTake(dt); }
EMSCRIPTEN_KEEPALIVE float rs_flight_yaw() { return webViewer().camera.flightYaw(); }
EMSCRIPTEN_KEEPALIVE float rs_flight_pitch() { return webViewer().camera.flightPitch(); }

EMSCRIPTEN_KEEPALIVE void rs_time(float t) { webViewer().setTime(t); }

EMSCRIPTEN_KEEPALIVE int rs_clip_count() { return webViewer().playback().clipCount(); }
EMSCRIPTEN_KEEPALIVE int rs_clip_index() { return webViewer().playback().clipIndex(); }
EMSCRIPTEN_KEEPALIVE int rs_clip_playing() { return webViewer().playback().playing(); }
EMSCRIPTEN_KEEPALIVE double rs_clip_time() { return webViewer().playback().time(); }

EMSCRIPTEN_KEEPALIVE const char* rs_clip_name() {
    const auto name = webViewer().playback().clipName();
    return name.empty() ? "" : name.data();
}

EMSCRIPTEN_KEEPALIVE int rs_clip_key(int key, int reverse) {
    return webViewer().clipKey(key, reverse != 0);
}

EMSCRIPTEN_KEEPALIVE int rs_clip_seek(double seconds) {
    return webViewer().seekClip(seconds);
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

EMSCRIPTEN_KEEPALIVE int rs_set_import_camera(float ex, float ey, float ez, float fx, float fy, float fz,
                                             float ux, float uy, float uz, float yfov, float aspect,
                                             float znear, float zfar) {
    try {
        g_fallbackError.clear();
        const model_viewer::ImportCamera next{{ex, ey, ez}, {fx, fy, fz}, {ux, uy, uz}, yfov, aspect, znear, zfar};
        return webViewer().setImportCamera(next);
    } catch (...) {
        g_fallbackError = "Unable to select the imported camera";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE int rs_clear_import_camera() {
    try {
        g_fallbackError.clear();
        return webViewer().setImportCamera(std::nullopt);
    } catch (...) {
        g_fallbackError = "Unable to return to the orbit camera";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE void rs_fly(float dx, float dy, float dz) {
    try {
        webViewer().webFly(dx, dy, dz);
    } catch (...) {
    }
}

EMSCRIPTEN_KEEPALIVE void rs_set_studio(int enabled) {
    try {
        webViewer().setStudio(enabled != 0);
    } catch (...) {
    }
}

EMSCRIPTEN_KEEPALIVE void rs_set_optics(float focalMm, float sensorHeightMm, float exposureEV) {
    try {
        const float focal = std::isfinite(focalMm) ? std::clamp(focalMm, 14.0f, 200.0f) : 31.26f;
        const float sensor =
            std::isfinite(sensorHeightMm) ? std::clamp(sensorHeightMm, 1.0f, 100.0f) : 24.0f;
        const float exposure = std::isfinite(exposureEV) ? std::clamp(exposureEV, -4.0f, 4.0f) : 0.0f;
        webViewer().setOptics(focal, sensor, exposure);
    } catch (...) {
    }
}

EMSCRIPTEN_KEEPALIVE void rs_set_finish(int filmic, float temperature, float contrast, float saturation,
                                        float bloom, int debug) {
    try {
        const float temp = std::isfinite(temperature) ? std::clamp(temperature, -1.0f, 1.0f) : 0.0f;
        const float c = std::isfinite(contrast) ? std::clamp(contrast, 0.5f, 1.8f) : 1.0f;
        const float s = std::isfinite(saturation) ? std::clamp(saturation, 0.0f, 2.0f) : 1.0f;
        const float b = std::isfinite(bloom) ? std::clamp(bloom, 0.0f, 1.0f) : 0.0f;
        const int d = std::clamp(debug, 0, model_viewer::kMaxFinishDebug);
        webViewer().setFinish(filmic != 0, temp, c, s, b, d);
    } catch (...) {
    }
}

EMSCRIPTEN_KEEPALIVE void rs_reset_history() {
    try {
        webViewer().resetHistory();
    } catch (...) {
    }
}

EMSCRIPTEN_KEEPALIVE int rs_set_quality(int presetIndex) {
    try {
        g_fallbackError.clear();
        if (presetIndex < 0 || presetIndex > 4) {
            g_fallbackError = "Invalid quality preset index";
            return 0;
        }
        return webViewer().setQualityPreset(static_cast<model_viewer::QualityPreset>(presetIndex)) ? 1 : 0;
    } catch (const std::exception& e) {
        g_fallbackError = e.what();
        return 0;
    } catch (...) {
        g_fallbackError = "Unexpected error in rs_set_quality";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE int rs_set_quality_limits(int maxRenderEdge, int maxShadowResolution) {
    try {
        g_fallbackError.clear();
        if (maxRenderEdge <= 0 || maxShadowResolution <= 0) {
            g_fallbackError = "Quality limits must be positive";
            return 0;
        }
        return webViewer().setQualityLimits(static_cast<unsigned>(maxRenderEdge),
                                            static_cast<unsigned>(maxShadowResolution))
                   ? 1
                   : 0;
    } catch (const std::exception& e) {
        g_fallbackError = e.what();
        return 0;
    } catch (...) {
        g_fallbackError = "Unexpected error in rs_set_quality_limits";
        return 0;
    }
}

EMSCRIPTEN_KEEPALIVE int rs_quality_info(int field) {
    try {
        const auto& viewer = webViewer();
        const auto& plan = viewer.qualityPlan();
        switch (field) {
        case 0: return static_cast<int>(plan.requested);
        case 1: return plan.effective ? static_cast<int>(*plan.effective) : -1;
        case 2: return static_cast<int>(plan.reason);
        case 3: return static_cast<int>(plan.extent.width);
        case 4: return static_cast<int>(plan.extent.height);
        case 5: return static_cast<int>(plan.shadowResolution);
        case 6: return static_cast<int>(viewer.sceneSamples());
        case 7: return viewer.qualityCapabilities().photometric4x ? 1 : 0;
        case 8: return plan.stage ? 1 : 0;
        default: return -1;
        }
    } catch (...) {
        return -1;
    }
}

EMSCRIPTEN_KEEPALIVE const char* rs_quality_reason() {
    try {
        return model_viewer::qualityFallbackReason(webViewer().qualityPlan().reason);
    } catch (...) {
        return "Unknown";
    }
}

} // extern "C"

#else

#include "viewer.hpp"
#include "orrery.hpp"
#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

inline constexpr float kDefaultFocalMm = 31.26f;
inline constexpr float kDefaultSensorHeightMm = 24.0f;
inline constexpr float kDefaultStudioBloom = 0.12f;
inline constexpr unsigned kStudioCaptureSettleFrames = 16u;

struct StudioControlState {
    bool studio = false;
    float focalMm = kDefaultFocalMm;
    float sensorHeightMm = kDefaultSensorHeightMm;
    float exposureEV = 0.0f;
    bool filmic = true;
    float temperature = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float bloom = 0.0f;
    float savedBloom = kDefaultStudioBloom;
    bool explicitZeroBloom = false;
    int debug = 0;

    void applyAll(model_viewer::Viewer& viewer) const noexcept {
        viewer.setStudio(studio);
        viewer.setOptics(focalMm, sensorHeightMm, exposureEV);
        viewer.setFinish(filmic, temperature, contrast, saturation, bloom, debug);
    }

    void applyFinish(model_viewer::Viewer& viewer) const noexcept {
        viewer.setFinish(filmic, temperature, contrast, saturation, bloom, debug);
    }
};

[[nodiscard]] const wchar_t* debugModeLabelW(int debugMode) noexcept {
    constexpr std::array<const wchar_t*, model_viewer::kMaxFinishDebug + 1> kLabels{
        L"Off", L"Luminance", L"Motion", L"Depth", L"History", L"HDR headroom", L"Shaded normals",
        L"Albedo mip estimate",
    };
    return kLabels[static_cast<size_t>(std::clamp(debugMode, 0, model_viewer::kMaxFinishDebug))];
}

[[nodiscard]] std::wstring widenAscii(std::string_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (unsigned char ch : text)
        out.push_back(ch < 128 ? static_cast<wchar_t>(ch) : L'?');
    return out;
}

[[nodiscard]] std::wstring clipLabel(std::string_view name) {
    // Keep comparisons on the original UTF-8. Only the title is bounded and sanitised.
    std::wstring label(name.size(), L' ');
    const int size = static_cast<int>(name.size());
    const int n = MultiByteToWideChar(CP_UTF8, 0, name.data(), size, label.data(), size);
    label.resize(static_cast<size_t>(n));
    for (auto& ch : label)
        if (ch < 32 || (ch >= 127 && ch <= 159) || ch == 0x061c || (ch >= 0x200b && ch <= 0x200f) ||
            (ch >= 0x2028 && ch <= 0x202e) || (ch >= 0x2060 && ch <= 0x206f))
            ch = L' ';
    if (label.size() > 48) {
        label.resize(48);
        if (label.back() >= 0xd800 && label.back() <= 0xdbff) label.pop_back();
        label += L"...";
    }
    return label.empty() ? L"(unnamed)" : label;
}

[[nodiscard]] std::string formatQualitySummary(const model_viewer::QualityPlan& plan, unsigned samples = 0) {
    if (!plan.runnable()) {
        return std::format("{} unavailable ({})", model_viewer::qualityPresetName(plan.requested),
                           model_viewer::qualityFallbackReason(plan.reason));
    }
    const std::string presetLabel =
        *plan.effective == plan.requested
            ? std::string(model_viewer::qualityPresetName(*plan.effective))
            : std::format("{}->{}", model_viewer::qualityPresetName(plan.requested),
                          model_viewer::qualityPresetName(*plan.effective));
    const auto samplingLabel = std::to_string(samples ? samples : plan.sceneSamples) +
                              (plan.stage ? "x stage" : plan.photometric ? "x photometric" : "x raster");
    std::string summary = std::format("{} {}x{} {} S{}", presetLabel, plan.extent.width, plan.extent.height,
                                      samplingLabel, plan.shadowResolution);
    if (plan.fallback()) {
        summary += std::format(" [Fallback: {}]", model_viewer::qualityFallbackReason(plan.reason));
    }
    return summary;
}

[[nodiscard]] int parseDebugArg(std::string_view value) {
    int parsed = 0;
    const char* begin = value.data();
    const char* end = begin + value.size();
    const auto [ptr, ec] = std::from_chars(begin, end, parsed);
    if (ec != std::errc{} || ptr != end || parsed < 0 || parsed > model_viewer::kMaxFinishDebug) {
        throw std::invalid_argument("Invalid --debug '" + std::string(value) +
                                    "' (expected integer 0..7)");
    }
    return parsed;
}

[[nodiscard]] float parseStudioScalar(std::string_view flag, std::string_view value, float lo, float hi) {
    float parsed{};
    const char* end = value.data() + value.size();
    const auto [ptr, ec] = std::from_chars(value.data(), end, parsed);
    if (ec != std::errc{} || ptr != end || !std::isfinite(parsed) || parsed < lo || parsed > hi)
        throw std::invalid_argument(std::format("Invalid {} '{}' (expected number in {}..{})", flag, value, lo, hi));
    return parsed == 0.0f ? 0.0f : parsed;
}

[[nodiscard]] bool parseToneArg(std::string_view value) {
    if (value == "filmic")
        return true;
    if (value == "neutral")
        return false;
    throw std::invalid_argument("Invalid --tone '" + std::string(value) +
                                "' (expected neutral or filmic)");
}

struct NativeCliOptions {
    model_viewer::CliOptions base;
    model_viewer::QualityPreset qualityPreset = model_viewer::QualityPreset::balanced;
    StudioControlState studio;
    bool hasStudioOverrides = false;
    bool orrery = false, singleDraws = false;
    bool varnish = false;
    std::optional<std::array<float, 4>> pose;
    std::filesystem::path stage;
    std::filesystem::path stageRig;
    std::optional<double> clipTime;
    std::optional<unsigned> shotFrame;

    void applyPose(model_viewer::Viewer& player) const {
        if (clipTime && !player.seekClip(*clipTime))
            throw std::invalid_argument("--clip-time requires a rig with a playable clip");
        if (shotFrame && !player.seekTake(*shotFrame))
            throw std::invalid_argument("No camera track or --shot-frame is past the end");
        if (!pose) return;
        auto& camera = player.camera;
        camera.yaw = (*pose)[0];
        camera.pitch = (*pose)[1];
        camera.zoom = (*pose)[2];
        camera.lightAzimuth = (*pose)[3];
        player.resetHistory();
    }
};

[[nodiscard]] NativeCliOptions parseNativeCli(int argc, char** argv) {
    NativeCliOptions result;
    std::vector<const char*> forwarded;
    forwarded.reserve(static_cast<size_t>(std::max(argc, 1)));
    forwarded.push_back(argc > 0 && argv[0] != nullptr ? argv[0] : "model-viewer.exe");

    bool bloomExplicit = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto requireValue = [&](std::string_view flag) -> std::string_view {
            if (i + 1 >= argc || argv[i + 1] == nullptr || argv[i + 1][0] == '\0')
                throw std::invalid_argument("Missing value for " + std::string(flag));
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            forwarded.push_back(argv[i]);
            break;
        }
        if (arg == "--capture") {
            forwarded.push_back(argv[i]);
            if (i + 1 < argc)
                forwarded.push_back(argv[++i]);
        } else if (arg == "--quality") {
            const auto value = requireValue(arg);
            const auto parsed = model_viewer::parseQualityPreset(value);
            if (!parsed) {
                throw std::invalid_argument(
                    "Invalid --quality '" + std::string(value) +
                    "' (expected low|performance, standard|balanced, high, or cinematic)");
            }
            if (*parsed == model_viewer::QualityPreset::reference) {
                throw std::invalid_argument(
                    "--quality reference is offline-only and unavailable in the real-time viewer "
                    "(no integrated scene-linear capture or convergence path)");
            }
            result.qualityPreset = *parsed;
            forwarded.push_back("--quality");
            forwarded.push_back(
                model_viewer::budgetProfile(model_viewer::legacyQualityIndex(*parsed)).name);
        } else if (arg == "--orrery") {
            result.orrery = true;
        } else if (arg == "--single-draws") {
            result.singleDraws = true;
        } else if (arg == "--stage") {
            result.stage = std::string(requireValue(arg));
        } else if (arg == "--varnish") {
            result.varnish = true;
        } else if (arg == "--rig") {
            if (!result.stageRig.empty()) throw std::invalid_argument("Duplicate --rig");
            result.stageRig = std::string(requireValue(arg));
            if (result.stageRig.empty()) throw std::invalid_argument("Expected a file after --rig");
        } else if (arg == "--shot-frame") {
            if (result.shotFrame) throw std::invalid_argument("Duplicate --shot-frame");
            const auto token = requireValue(arg);
            const auto end = token.data() + token.size();
            unsigned frame = 0;
            const auto parsed = std::from_chars(token.data(), end, frame);
            if (parsed.ec != std::errc{} || parsed.ptr != end)
                throw std::invalid_argument("Expected nonnegative integer for --shot-frame");
            result.shotFrame = frame;
        } else if (arg == "--clip-time") {
            if (result.clipTime)
                throw std::invalid_argument("Duplicate --clip-time option");
            const auto token = requireValue(arg);
            const auto end = token.data() + token.size();
            double seconds = 0;
            const auto parsed = std::from_chars(token.data(), end, seconds);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(seconds) || seconds < 0)
                throw std::invalid_argument("Expected nonnegative seconds for --clip-time");
            result.clipTime = seconds;
        } else if (arg == "--view") {
            std::array<float, 4> pose{};
            for (float& n : pose) {
                const auto token = requireValue(arg);
                const auto end = token.data() + token.size();
                const auto parsed = std::from_chars(token.data(), end, n);
                if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(n))
                    throw std::invalid_argument("Expected --view yaw pitch zoom light in radians");
            }
            if (std::abs(pose[1]) > model_viewer::kMaxPitch || pose[2] < model_viewer::kMinZoom ||
                pose[2] > model_viewer::kMaxZoom)
                throw std::invalid_argument("View exceeds pitch or zoom limits");
            result.pose = pose;
        } else if (arg == "--studio") {
            result.studio.studio = true;
            result.hasStudioOverrides = true;
        } else if (arg == "--tone") {
            result.studio.filmic = parseToneArg(requireValue(arg));
            result.studio.studio = true;
            result.hasStudioOverrides = true;
        } else if (arg == "--debug") {
            result.studio.studio = true;
            result.studio.debug = parseDebugArg(requireValue(arg));
            result.hasStudioOverrides = true;
        } else if (arg == "--exposure" || arg == "--temperature" || arg == "--contrast" || arg == "--saturation") {
            auto& grade = result.studio;
            const auto token = requireValue(arg);
            if (arg == "--exposure")
                grade.exposureEV = parseStudioScalar(arg, token, -4.0f, 4.0f);
            else if (arg == "--temperature")
                grade.temperature = parseStudioScalar(arg, token, -1.0f, 1.0f);
            else if (arg == "--contrast")
                grade.contrast = parseStudioScalar(arg, token, 0.5f, 1.8f);
            else
                grade.saturation = parseStudioScalar(arg, token, 0.0f, 2.0f);
            grade.studio = true;
            result.hasStudioOverrides = true;
        } else if (arg == "--bloom") {
            const float value = parseStudioScalar(arg, requireValue(arg), 0.0f, 1.0f);
            result.studio.studio = true;
            result.studio.bloom = value;
            if (value > 0.0f) {
                result.studio.savedBloom = value;
                result.studio.explicitZeroBloom = false;
            } else {
                result.studio.explicitZeroBloom = true;
            }
            bloomExplicit = true;
            result.hasStudioOverrides = true;
        } else {
            forwarded.push_back(argv[i]);
        }
    }

    if (result.studio.studio && !bloomExplicit) {
        result.studio.bloom = kDefaultStudioBloom;
    } else if (!result.studio.studio && !bloomExplicit && result.hasStudioOverrides) {
        result.studio.filmic = false;
        result.studio.bloom = 0.0f;
    }

    result.base = model_viewer::parseCli(static_cast<int>(forwarded.size()), forwarded.data());
    if (result.orrery && (!result.base.packPath.empty() || !result.stage.empty()))
        throw std::invalid_argument("--orrery replaces the pack or staged scene");
    if (result.singleDraws && !result.orrery)
        throw std::invalid_argument("--single-draws requires --orrery");
    if (result.varnish && result.stage.empty())
        throw std::invalid_argument("--varnish requires --stage with an fx luggage plate");
    if (!result.stageRig.empty() && (result.stage.empty() || result.base.packPath.empty()))
        throw std::invalid_argument("--rig requires a static pack and --stage");
    if (result.shotFrame && (result.stage.empty() || result.pose || result.clipTime || result.base.benchmark))
        throw std::invalid_argument("--shot-frame requires --stage without --view, --clip-time or --benchmark");
    if (result.clipTime && result.base.packPath.empty())
        throw std::invalid_argument("--clip-time requires a .rig file");
    return result;
}

std::filesystem::path executableDirectory() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        throw std::runtime_error("Cannot locate model-viewer executable directory");
    return std::filesystem::path(path.data()).parent_path();
}

void printUsage() {
    std::puts(
        "Usage: model-viewer.exe [model.pack|model.rig] [--capture path.png] [--quality preset]\n"
        "                        [--no-shadows] [--benchmark] [--studio] [--tone neutral|filmic]\n"
        "                        [--debug 0..7] [--bloom 0..1] [--exposure -4..4]\n"
        "                        [--temperature -1..1] [--contrast 0.5..1.8] [--saturation 0..2]\n"
        "\n"
        "Options:\n"
        "  --orrery                   Build Pocket Cosmos from primitives in memory\n"
        "  --single-draws              With --orrery, disable instance batching\n"
        "  --capture path.png          Render offscreen at default pose and save PNG\n"
        "  --quality preset            Select low|performance, standard|balanced (default), high, or\n"
        "                              cinematic (4x photometric if available; reference is offline-only)\n"
        "  --no-shadows                Disable shadows for a matched lighting control\n"
        "  --benchmark                 Requires --capture; run 12 warm + 60 timed CPU submission draws\n"
        "  --clip-time seconds         Seek the first clip and hold its pose (loops at the end)\n"
        "  --shot-frame N              Pause a staged camera take on frame N (30 fps)\n"
        "  --stage scene.stage         Load view, motion and local lights with four photometric samples\n"
        "  --varnish                   Gloss the printed ink on the staged luggage plate\n"
        "  --rig actor.rig             Append an animated actor to the staged pack\n"
        "  --view yaw pitch zoom light Orbit angles in radians and zoom factor, then light azimuth in radians\n"
        "  --studio                    Enable Studio look (TAA, filmic, neutral balance, bloom 0.12)\n"
        "  --tone neutral|filmic       Select Studio tone curve and enable Studio (default: filmic)\n"
        "  --debug 0..7                Select debug view (0 off, 1 luminance, 2 motion, 3 depth,\n"
        "                              4 history, 5 HDR headroom, 6 shaded normals, 7 Albedo mip estimate)\n"
        "  --bloom 0..1                Set bloom strength (default: 0.12 in Studio)\n"
        "  --exposure -4..4            Set exposure in EV and enable Studio (default: 0)\n"
        "  --temperature -1..1         Set white balance and enable Studio (default: 0)\n"
        "  --contrast 0.5..1.8         Set display contrast and enable Studio (default: 1)\n"
        "  --saturation 0..2           Set display saturation and enable Studio (default: 1)\n"
        "\n"
        "Controls:\n"
        "  Left drag       Orbit model\n"
        "  Right drag      Rotate key light\n"
        "  Mouse wheel     Zoom (or adjust speed in free flight)\n"
        "  1 / 2 / 3 / 4   Live quality: Performance, Balanced, High, Cinematic (5: Reference status)\n"
        "  Space           Toggle key light animation\n"
        "  T               Play staged camera / return to orbit. J/L step, K replay\n"
        "  P               Pause or resume the stage or rig\n"
        "  N / Shift+N     Next or previous clip\n"
        "  M / Shift+M     Crossfade to next or previous clip (250 ms)\n"
        "  J / L           Pause and step back or forward by 10% of the clip\n"
        "  K               Rewind the clip\n"
        "  R               Reset camera and light\n"
        "  U               Reload source inputs from disk (not available for --orrery)\n"
        "  Shift+U         Keep the named action and active camera take (same cut and move keys)\n"
        "  Y               Toggle Studio look (keeps tone and bloom settings)\n"
        "  F               Toggle Studio tone curve (filmic / neutral)\n"
        "  I / Shift+I     Next / previous debug view\n"
        "  7 / 0           Inspect the albedo mip estimate / clear the debug view\n"
        "                  Cyan 0, green 2, yellow 4, red 6, magenta 8+, grey means no mip chain\n"
        "  B               Toggle bloom\n"
        "  - / =           Adjust lens focal length (-/+5 mm at 24 mm sensor)\n"
        "  [ / ]           Adjust exposure EV (-/+0.25 EV)\n"
        "  , / .           Adjust white balance (-/+0.10)\n"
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
        const auto menu = CreateMenu();
        upscaleModes = CreatePopupMenu();
        upscaleTechniques = CreatePopupMenu();
        for (unsigned i = 0; i < host::upscaling::modes.size(); ++i)
            AppendMenuW(upscaleModes, MF_STRING, 300 + i, widenAscii(host::upscaling::modes[i]).c_str());
        AppendMenuW(upscaleTechniques, MF_STRING, 310, L"Automatic");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(upscaleModes), L"Upscaling mode");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(upscaleTechniques), L"Upscaling technique");
        SetMenu(handle, menu);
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

    void run(model_viewer::Viewer& targetViewer, StudioControlState initialStudio = {},
             std::function<bool(model_viewer::Viewer&, bool)> reloadSource = {}) {
        struct RunScope {
            NativeWindow& self;
            ~RunScope() {
                self.releaseFlightCursor();
                self.viewer = nullptr;
            }
        };

        viewer = &targetViewer;
        studioState = initialStudio;
        canReload = static_cast<bool>(reloadSource);
        reloadRequested = false;
        reloadNotice.clear();
        const RunScope scope{*this};
        stagePaused = viewer->presentation().enabled && viewer->playback().clipCount() &&
                      !viewer->playback().playing();
        updateTitle();
        ShowWindow(handle, SW_SHOW);
        UpdateWindow(handle);

        auto startTime = Clock::now();
        auto lastFrame = startTime;
        double animationSeconds = 0.0;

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

            // Run outside windowProc. Keep the old scene and playback clock on refusal.
            if (const auto command = std::exchange(upscaleCommand, 0u)) {
                auto request = viewer->upscaleState().requested;
                if (command < 306) request.mode = raysynapse::gpu::UpscaleMode(command - 300);
                else if (command >= 310) request.technique = raysynapse::gpu::UpscaleTechnique(command - 310);
                if (!viewer->setUpscale(request)) {
                    std::cerr << viewer->error() << '\n';
                    qualityNotice = widenAscii(viewer->upscaleMessage());
                }
                else qualityNotice.clear();
                updateTitle();
            }
            if (reloadRequested && reloadSource) {
                reloadRequested = false;
                const auto before = Clock::now();
                if (reloadSource(*viewer, keepClipRequested)) {
                    if (!viewer->take().active()) {
                        cursorReleased = false;
                        clearInput();
                        releaseFlightCursor();
                        stagePaused = viewer->presentation().enabled && viewer->playback().clipCount() &&
                                      !viewer->playback().playing();
                        animationSeconds = 0.0;
                        startTime = Clock::now();
                    }
                    resizeFailed = false;
                    qualityNotice.clear();
                    reloadNotice = L"Reloaded";
                } else {
                    if (!viewer->hasScene())
                        throw std::runtime_error(viewer->error());
                    startTime += Clock::now() - before;
                    const auto reason = viewer->error().substr(0, 120);
                    reloadNotice = L"Reload failed: " + widenAscii(reason);
                    for (auto& ch : reloadNotice)
                        if (ch < 32) ch = L' ';
                }
                skipDelta = true;
                updateTitle();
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
            const double activeTime = skipDelta ? 0.0 : std::chrono::duration<double>(now - lastFrame).count();
            const float dt = std::min(.05f, static_cast<float>(activeTime));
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

            float elapsed = std::chrono::duration<float>(now - startTime).count();
            if (viewer->take().active()) {
                const bool wasPlaying = viewer->take().playing();
                viewer->advanceTake(activeTime);
                if (viewer->take().playing() != wasPlaying) updateTitle();
            } else if (viewer->presentation().enabled || viewer->playback().active()) {
                if (!stagePaused)
                    animationSeconds += dt;
                elapsed = static_cast<float>(animationSeconds);
            }
            const bool resized = viewer->drawNative(ext.width, ext.height, elapsed);
            if (!resized && !resizeFailed) {
                qualityNotice = L"Resize failed: " + widenAscii(viewer->error());
                resizeFailed = true;
                updateTitle();
            } else if (resized && resizeFailed) {
                qualityNotice.clear();
                resizeFailed = false;
                updateTitle();
            }
            const model_viewer::RenderExtent activeExtent{viewer->width(), viewer->height()};
            const auto upscaleText = host::upscaling::summary(viewer->upscaleState());
            if (activeExtent != lastTitleExtent || upscaleText != lastUpscale ||
                host::upscaling::techniqueMask(viewer->upscaleState().support) != upscaleTechniqueMask) {
                lastTitleExtent = activeExtent;
                lastUpscale = upscaleText;
                updateTitle();
            }
        }
    }

  private:
    model_viewer::Viewer* viewer = nullptr;
    StudioControlState studioState{};
    std::array<bool, 256> held{};
    POINT mousePos{};
    bool draggingOrbit = false;
    bool draggingLight = false;
    bool trackingMouse = false;
    bool clipped = false;
    bool cursorReleased = false;
    bool skipDelta = false;
    bool stagePaused = false;
    bool canReload = false;
    bool reloadRequested = false;
    bool keepClipRequested = false;
    model_viewer::RenderExtent lastTitleExtent{0u, 0u};
    std::wstring qualityNotice;
    std::wstring reloadNotice;
    bool resizeFailed = false;
    HMENU upscaleModes = nullptr, upscaleTechniques = nullptr;
    unsigned upscaleCommand = 0;
    std::string lastUpscale;
    mutable unsigned upscaleTechniqueMask = 0;

    void selectLiveQuality(model_viewer::QualityPreset preset) {
        if (!viewer)
            return;
        if (viewer->setQualityPreset(preset)) {
            qualityNotice.clear();
            resizeFailed = false;
            lastTitleExtent = {viewer->width(), viewer->height()};
        } else {
            const std::string detail =
                viewer->error().empty() ? "Quality change rejected" : viewer->error();
            qualityNotice = widenAscii(detail);
        }
        updateTitle();
    }

    void updateTitle() const {
        if (!handle || !viewer)
            return;
        std::wstring status;
        const auto& clips = viewer->playback();
        if (!reloadNotice.empty()) status += L"  |  " + reloadNotice;
        if (clips.clipCount())
            status += std::format(L"  |  Clip {}/{} {}", clips.clipIndex() + 1, clips.clipCount(),
                                  clipLabel(clips.clipName()));
        const bool mip = studioState.studio && studioState.debug == model_viewer::kAlbedoMipDebug;
        if (mip) {
            status += std::format(L"  |  {}  |  Cyan 0, green 2, yellow 4, red 6, magenta 8+, grey no chain  |  0 clear",
                                  debugModeLabelW(studioState.debug));
        }
        status += L"  |  " + widenAscii(formatQualitySummary(viewer->qualityPlan(), viewer->sceneSamples()));
        const auto upscale = viewer->upscaleState();
        status += L"  |  " + widenAscii(viewer->upscaleEligible() ? host::upscaling::summary(upscale) : viewer->upscaleMessage());
        const auto mask = host::upscaling::techniqueMask(upscale.support);
        if (mask != upscaleTechniqueMask) {
            while (GetMenuItemCount(upscaleTechniques) > 0) DeleteMenu(upscaleTechniques, 0, MF_BYPOSITION);
            for (unsigned i = 0; i < host::upscaling::techniques.size(); ++i)
                if (mask & (1u << i)) AppendMenuW(upscaleTechniques, MF_STRING, 310 + i,
                                               widenAscii(host::upscaling::techniques[i]).c_str());
            upscaleTechniqueMask = mask;
        }
        for (unsigned i = 1; i < host::upscaling::modes.size(); ++i)
            EnableMenuItem(upscaleModes, 300 + i, MF_BYCOMMAND | (viewer->upscaleEligible() ? MF_ENABLED : MF_GRAYED));
        CheckMenuRadioItem(upscaleModes, 300, 305, 300 + unsigned(upscale.requested.mode), MF_BYCOMMAND);
        CheckMenuRadioItem(upscaleTechniques, 310, 314, 310 + unsigned(upscale.requested.technique), MF_BYCOMMAND);
        if (!qualityNotice.empty()) {
            status += L"  |  " + qualityNotice;
        }
        if (canReload) status += L"  |  U reload";
        if (clips.clipCount()) {
            if (canReload) status += viewer->take().active() ? L", Shift+U keep take" : L", Shift+U keep action";
            if (clips.clipCount() > 1) status += L"  N cut, M blend, Shift previous";
            if (!viewer->take().active()) {
                status += clips.playing() ? L"  P pause" : L"  P play";
                status += L", J/L step, K rewind";
            }
        }
        if (viewer->take().active()) {
            if (viewer->camera.isFlying())
                status += L"  |  Take held";
            else if (viewer->take().playing())
                status += L"  |  T orbit, P pause, K replay";
            else
                status += std::format(L"  |  Frame {:.0f}  T orbit, P play, J/L step, K replay",
                                      std::floor(viewer->take().frame()));
        } else if (viewer->presentation().enabled) {
            if (!viewer->presentation().shots.empty()) status += L"  |  T camera take";
            if (!clips.clipCount()) status += stagePaused ? L"  |  P resume stage" : L"  |  P pause stage";
        }
        if (studioState.studio) {
            status += std::format(L"  |  Studio {} {:.1f}mm {:+.1f}EV{}",
                                  studioState.filmic ? L"Filmic" : L"Neutral", studioState.focalMm,
                                  studioState.exposureEV, studioState.bloom > 0.0f ? L" Bloom" : L"");
        }
        if (studioState.studio && studioState.debug != 0 && !mip) {
            status += std::format(L"  |  Debug: {}", debugModeLabelW(studioState.debug));
        }
        if (viewer->camera.isFlying()) {
            const auto speed = viewer->camera.flightSpeedScale();
            const std::wstring title =
                cursorReleased
                    ? std::format(
                          L"RaySynapse Model Viewer{}  |  Free flight (cursor free: click or Tab to look, ` return)",
                          status)
                    : std::format(
                          L"RaySynapse Model Viewer{}  |  Free flight ({:.2f}x)  |  "
                          L"` return, mouse look, WASD/EQ, wheel speed, Tab cursor, Y studio, F tone, I debug, B bloom, R reset",
                          status, speed);
            SetWindowTextW(handle, title.c_str());
            return;
        }
        const auto title = std::format(
            L"RaySynapse Model Viewer{}  |  {}Space {}light, Y studio, F tone, I debug, B bloom, R reset, ` fly, Esc quit",
            status, viewer->take().active() ? L"" : L"Drag orbit, ", viewer->camera.animateKey ? L"stop " : L"");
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
            if (viewer->take().active() && !viewer->camera.isFlying())
                viewer->enterTakeFlight();
            else
                viewer->camera.toggleNativeFlight(viewer->modelBounds(), aspect, viewer->activeFovY());
            cursorReleased = false;
            clearInput();
            if (viewer->camera.isFlying()) {
                engageFlightCursor();
            } else {
                releaseFlightCursor();
                viewer->resetHistory();
            }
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
        if (!viewer->presentation().shots.empty() && (key == 'T' ||
            (viewer->take().active() && (key == 'P' || key == 'J' || key == 'K' || key == 'L')))) {
            if ((!repeated || key == 'J' || key == 'L') && viewer->takeKey(static_cast<int>(key))) {
                if (key == 'T') clearInput();
                updateTitle();
            }
            return;
        }
        if (key == 'P' && viewer->presentation().enabled) {
            if (!repeated) {
                stagePaused = !stagePaused;
                if (viewer->playback().clipCount() && viewer->playback().playing() == stagePaused)
                    viewer->clipKey('P');
                updateTitle();
            }
            return;
        }
        if (viewer->playback().clipCount() &&
            (key == 'P' || key == 'N' || key == 'M' || key == 'J' || key == 'L' || key == 'K')) {
            const bool blockedModifier =
                (key == 'N' || key == 'M') &&
                ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_MENU) & 0x8000) != 0 ||
                 (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0);
            if (!blockedModifier && (!repeated || key == 'J' || key == 'L') &&
                viewer->clipKey(static_cast<int>(key), (GetKeyState(VK_SHIFT) & 0x8000) != 0)) {
                if (viewer->presentation().enabled && (key == 'J' || key == 'L')) stagePaused = true;
                updateTitle();
            }
            return;
        }
        if (key == 'R') {
            if (repeated)
                return;
            viewer->resetCamera();
            viewer->resetHistory();
            cursorReleased = false;
            clearInput();
            releaseFlightCursor();
            updateTitle();
            return;
        }
        if (key == 'U') {
            if (repeated ||
                (GetKeyState(VK_CONTROL) & 0x8000) != 0 ||
                (GetKeyState(VK_MENU) & 0x8000) != 0 ||
                (GetKeyState(VK_LWIN) & 0x8000) != 0 ||
                (GetKeyState(VK_RWIN) & 0x8000) != 0)
                return;
            keepClipRequested = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (!canReload) {
                if (keepClipRequested) {
                    reloadNotice = L"Load an animated .rig to reload an action";
                    updateTitle();
                }
                return;
            }
            reloadRequested = true;
            return;
        }
        if (key == 'Y') {
            if (repeated)
                return;
            studioState.studio = !studioState.studio;
            if (studioState.studio && studioState.bloom <= 0.0f && !studioState.explicitZeroBloom)
                studioState.bloom = studioState.savedBloom;
            studioState.applyAll(*viewer);
            viewer->resetHistory();
            updateTitle();
            return;
        }
        if (key == 'F') {
            if (repeated || (GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_SHIFT) & 0x8000) ||
                (GetKeyState(VK_MENU) & 0x8000))
                return;
            const bool wasStudio = studioState.studio;
            studioState.filmic = !studioState.filmic;
            studioState.studio = true;
            if (wasStudio) {
                studioState.applyFinish(*viewer);
            } else {
                if (!studioState.explicitZeroBloom && studioState.bloom <= 0.0f)
                    studioState.bloom = studioState.savedBloom;
                studioState.applyAll(*viewer);
            }
            updateTitle();
            return;
        }
        if (key == 'I' || key == '7' || key == '0') {
            const bool backwards = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (repeated || (backwards && key != 'I') || (GetKeyState(VK_CONTROL) & 0x8000) ||
                (GetKeyState(VK_MENU) & 0x8000) || (GetKeyState(VK_LWIN) & 0x8000) ||
                (GetKeyState(VK_RWIN) & 0x8000))
                return;
            if (key == 'I')
                studioState.debug = model_viewer::cycleFinishDebug(studioState.debug, backwards);
            else
                studioState.debug = key == '7' ? model_viewer::kAlbedoMipDebug : 0;
            if (studioState.debug != 0)
                studioState.studio = true;
            studioState.applyAll(*viewer);
            updateTitle();
            return;
        }
        if (key == 'B') {
            if (repeated)
                return;
            if (studioState.bloom > 0.0f) {
                studioState.savedBloom = studioState.bloom;
                studioState.explicitZeroBloom = true;
                studioState.bloom = 0.0f;
            } else {
                studioState.bloom =
                    studioState.savedBloom > 0.0f ? studioState.savedBloom : kDefaultStudioBloom;
                studioState.explicitZeroBloom = false;
            }
            studioState.studio = true;
            studioState.applyAll(*viewer);
            updateTitle();
            return;
        }
        if (key == VK_OEM_4 || key == VK_OEM_6) {
            const float delta = key == VK_OEM_6 ? 0.25f : -0.25f;
            studioState.exposureEV = std::clamp(studioState.exposureEV + delta, -4.0f, 4.0f);
            studioState.studio = true;
            studioState.applyAll(*viewer);
            updateTitle();
            return;
        }
        if (key == VK_OEM_MINUS || key == VK_OEM_PLUS) {
            const float delta = key == VK_OEM_PLUS ? 5.0f : -5.0f;
            studioState.focalMm = std::clamp(studioState.focalMm + delta, 14.0f, 200.0f);
            studioState.studio = true;
            studioState.applyAll(*viewer);
            updateTitle();
            return;
        }
        if (key == VK_OEM_COMMA || key == VK_OEM_PERIOD) {
            const float delta = key == VK_OEM_PERIOD ? 0.1f : -0.1f;
            studioState.temperature = std::clamp(studioState.temperature + delta, -1.0f, 1.0f);
            studioState.studio = true;
            studioState.applyAll(*viewer);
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
        if (key >= '1' && key <= '5') {
            if (repeated)
                return;
            selectLiveQuality(static_cast<model_viewer::QualityPreset>(key - '1'));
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
            if (draggingOrbit && !viewer->take().active())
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
        case WM_COMMAND:
            if ((LOWORD(wParam) >= 300 && LOWORD(wParam) < 306) || (LOWORD(wParam) >= 310 && LOWORD(wParam) < 315)) {
                self->upscaleCommand = LOWORD(wParam);
                return 0;
            }
            break;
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
                if (!self->viewer->take().active() || self->viewer->camera.isFlying())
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
    const auto cli = parseNativeCli(argc, argv);
    const auto& opts = cli.base;
    if (opts.showHelp) {
        printUsage();
        return 0;
    }

    const auto exeDir = executableDirectory();
    const auto packPath = opts.packPath.empty() ? (exeDir / "example.pack") : opts.packPath;
    const auto shaderDir = exeDir / "shaders";
    const auto load = [&](model_viewer::Viewer& target, bool keepClip = false) {
        if (cli.orrery)
            return target.load({}, {}, {}, model_viewer::orrery(!cli.singleDraws));
        return target.load(packPath, cli.stage, cli.stageRig, {}, cli.varnish, keepClip);
    };

    if (!opts.capturePath.empty()) {
        const auto profile =
            model_viewer::budgetProfile(model_viewer::legacyQualityIndex(cli.qualityPreset));
        const unsigned captureWidth = profile.maxRenderEdge;
        const unsigned captureHeight = (profile.maxRenderEdge * 9u) / 16u;
        model_viewer::Viewer viewer(shaderDir, nullptr, cli.qualityPreset, captureWidth, captureHeight);
        viewer.setShadows(opts.shadows);
        if (!load(viewer))
            throw std::runtime_error(viewer.error());
        if (cli.hasStudioOverrides) {
            cli.studio.applyAll(viewer);
            viewer.resetHistory();
        }
        cli.applyPose(viewer);
        if (opts.benchmark) {
            constexpr unsigned kWarmFrames = 12u;
            constexpr unsigned kTimedFrames = 60u;
            constexpr float kStepRad = (2.0f * std::numbers::pi_v<float>) / static_cast<float>(kTimedFrames);
            const float originalLight = viewer.camera.lightAzimuth;
            std::cout << "Adapter: " << viewer.adapter() << '\n';
            std::cout << "Quality: " << formatQualitySummary(viewer.qualityPlan()) << '\n';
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
                "CPU submission elapsed wall time ({} frames, {}x{}, quality={}, shadows={}, studio={}): "
                "p50={:.3f} ms p95={:.3f} ms p99={:.3f} ms\n",
                kTimedFrames, viewer.width(), viewer.height(), formatQualitySummary(viewer.qualityPlan()),
                opts.shadows ? "on" : "off",
                cli.studio.studio ? "on" : "off", stats.p50Ms, stats.p95Ms, stats.p99Ms);
            viewer.camera.lightAzimuth = originalLight;
            if (model_viewer::usesTemporalSampling(cli.studio.studio, cli.studio.debug)) {
                viewer.resetHistory();
                for (unsigned i = 0; i < kStudioCaptureSettleFrames; ++i)
                    viewer.drawNative(captureWidth, captureHeight, 0.0f);
            } else {
                viewer.drawNative(captureWidth, captureHeight, 0.0f);
            }
            viewer.capture(opts.capturePath);
            return 0;
        }
        if (model_viewer::usesTemporalSampling(cli.studio.studio, cli.studio.debug)) {
            for (unsigned i = 0; i < kStudioCaptureSettleFrames; ++i)
                viewer.drawNative(captureWidth, captureHeight, 0.0f);
        } else {
            viewer.drawNative(captureWidth, captureHeight, 0.0f);
        }
        viewer.capture(opts.capturePath);
        std::cout << "Adapter: " << viewer.adapter() << '\n';
        std::cout << "Quality: " << formatQualitySummary(viewer.qualityPlan()) << '\n';
        return 0;
    }

    NativeWindow window;
    const auto initialExtent = window.clientExtent();
    const unsigned startW = initialExtent.width > 0 ? initialExtent.width : NativeWindow::kDefaultWidth;
    const unsigned startH = initialExtent.height > 0 ? initialExtent.height : NativeWindow::kDefaultHeight;

    // Declare Viewer after NativeWindow so Pipeline (swap chain) is destroyed before HWND.
    model_viewer::Viewer viewer(shaderDir, window.handle, cli.qualityPreset, startW, startH);
    viewer.setShadows(opts.shadows);
    if (!load(viewer))
        throw std::runtime_error(viewer.error());
    if (cli.hasStudioOverrides) {
        cli.studio.applyAll(viewer);
        viewer.resetHistory();
    }
    std::cout << "Adapter: " << viewer.adapter() << '\n';
    std::cout << "Quality: " << formatQualitySummary(viewer.qualityPlan()) << '\n';
    cli.applyPose(viewer);
    std::function<bool(model_viewer::Viewer&, bool)> reloadSource;
    if (!cli.orrery)
        reloadSource = load;
    window.run(viewer, cli.studio, std::move(reloadSource));
    return 0;
} catch (const std::exception& e) {
    std::cerr << "model-viewer: " << e.what() << '\n';
    return 1;
}

#endif
