#pragma once

#include "scene_view.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace model_viewer {

// A proposed configuration for the host to try. No adapter queries or GPU work.
enum class QualityPreset : std::uint8_t { performance, balanced, high, cinematic, reference };
enum class QualityFallback : std::uint8_t {
    none,
    offlineReferenceOnly,
    missingPhotometric4x,
    deviceLimits,
    missing4xAndLimits,
    stageRequires4x,
    shadowMinimum
};

[[nodiscard]] constexpr const char* qualityPresetName(QualityPreset preset) noexcept {
    constexpr std::array names{"Performance", "Balanced", "High", "Cinematic", "Reference"};
    const auto i = static_cast<unsigned>(preset);
    return i < names.size() ? names[i] : "Unknown";
}

[[nodiscard]] constexpr const char* qualityFallbackReason(QualityFallback reason) noexcept {
    constexpr std::array reasons{"None",
                                 "Reference has no integrated offline capture path",
                                 "Photometric 4x MSAA unavailable",
                                 "Render or shadow limit",
                                 "Photometric 4x MSAA unavailable and render or shadow limit",
                                 "Stage requires photometric 4x MSAA",
                                 "Shadow limit below the 32-pixel minimum"};
    const auto i = static_cast<unsigned>(reason);
    return i < reasons.size() ? reasons[i] : "Unknown";
}

[[nodiscard]] constexpr QualityPreset presetFromQualityTier(int tier) noexcept {
    return static_cast<QualityPreset>(std::clamp(tier, 0, 2));
}

[[nodiscard]] constexpr int legacyQualityIndex(QualityPreset preset) noexcept {
    switch (preset) {
    case QualityPreset::performance: return 0;
    case QualityPreset::balanced: return 1;
    case QualityPreset::high:
    case QualityPreset::cinematic: return 2;
    case QualityPreset::reference: return 1;
    }
    return 1;
}

[[nodiscard]] constexpr std::optional<QualityPreset> parseQualityPreset(std::string_view text) noexcept {
    if (text == "low" || text == "Low")
        return QualityPreset::performance;
    if (text == "standard" || text == "Standard")
        return QualityPreset::balanced;
    constexpr std::array lower{"performance", "balanced", "high", "cinematic", "reference"};
    for (unsigned i = 0; i < lower.size(); ++i)
        if (text == lower[i] || text == qualityPresetName(static_cast<QualityPreset>(i)))
            return static_cast<QualityPreset>(i);
    return std::nullopt;
}

// Check only the additional shader files used by this pipeline. Actual device
// support, shader validation and allocation still depend on pipeline creation.
[[nodiscard]] inline bool photometricPrograms(bool webgpu, bool pages, auto hasFile) {
    if (webgpu) {
        return hasFile("physical-light-ps.wgsl") && hasFile("physical-resolve4-ps.wgsl") &&
               (pages ? hasFile("physical-center-pages-ps.wgsl") && hasFile("page-vs.wgsl") &&
                            hasFile("page-ps.wgsl")
                      : hasFile("physical-scene-ps.wgsl"));
    }
    return hasFile("physical-scene-vs.dxil") && hasFile("physical-light-ps.dxil") &&
           hasFile("physical-resolve4-ps.dxil") &&
           (pages ? hasFile("physical-center-pages-ps.dxil") && hasFile("page-vs.dxil") &&
                        hasFile("page-ps.dxil")
                  : hasFile("physical-scene-ps.dxil"));
}

// The staged program for gpu::Quality::lobes (raysynapse_stage_lobes).
[[nodiscard]] inline const char* lobeProgramName() {
#ifdef __EMSCRIPTEN__
    return "lobes-scene-ps.wgsl";
#else
    return "lobes-scene-ps.dxil";
#endif
}

[[nodiscard]] inline bool hasPhotometric4xShaders(const std::filesystem::path& shaderDir, bool pages = false) {
#ifdef __EMSCRIPTEN__
    constexpr bool webgpu = true;
#else
    constexpr bool webgpu = false;
#endif
    return !shaderDir.empty() && photometricPrograms(webgpu, pages, [&](const char* name) {
        std::error_code ec;
        const auto path = shaderDir / name;
        return std::filesystem::is_regular_file(path, ec) && std::filesystem::file_size(path, ec) > 0 && !ec;
    });
}

struct QualityCapabilities {
    unsigned maxRenderEdge = 2048, maxShadowResolution = 2048;
    bool photometric4x = false; // Opt in after checking both the device and staged shaders.
};

struct QualityRequest {
    QualityPreset preset = QualityPreset::balanced;
    RenderExtent viewport{1280, 720};
    bool stage = false;
    QualityCapabilities capabilities{};
};

struct QualityPlan {
    QualityPreset requested{};
    RenderExtent viewport{}, extent{0, 0};
    std::optional<QualityPreset> effective{};
    QualityFallback reason = QualityFallback::none;
    unsigned maxRenderEdge{}, shadowResolution{}, sceneSamples{};
    bool photometric{}, stage{};
    [[nodiscard]] bool runnable() const { return effective.has_value(); }
    [[nodiscard]] bool supportsUpscaling() const { return runnable() && photometric; }
    [[nodiscard]] bool fallback() const { return runnable() && reason != QualityFallback::none; }
    [[nodiscard]] bool viewportClamped() const { return runnable() && extent != viewport; }
    bool operator==(const QualityPlan&) const = default;
};

[[nodiscard]] inline QualityPlan resolveQualityPlan(const QualityRequest& req) {
    using enum QualityPreset;
    using enum QualityFallback;
    const auto caps = req.capabilities;
    if (req.preset > reference || !req.viewport.width || !req.viewport.height || !caps.maxRenderEdge ||
        !caps.maxShadowResolution)
        throw std::invalid_argument("Expected a known preset and positive viewport and device limits");

    QualityPlan p{.requested = req.preset, .viewport = req.viewport, .stage = req.stage};
    if (req.preset == reference) p.reason = offlineReferenceOnly;
    else if (req.stage && !caps.photometric4x) p.reason = stageRequires4x;
    else if (caps.maxShadowResolution < 32) p.reason = shadowMinimum;
    if (p.reason != none) return p; // Blocked. Never present another preset as Reference.

    const bool missing = req.preset == cinematic && !caps.photometric4x;
    auto mode = missing ? high : req.preset;
    bool limited = false;
    BudgetProfile profile{};
    for (;;) {
        const auto tier = mode == cinematic ? high : mode;
        profile = budgetProfile(static_cast<int>(tier));
        const auto edge = (std::min)(profile.maxRenderEdge, (std::max)(p.viewport.width, p.viewport.height));
        if (edge <= caps.maxRenderEdge && profile.shadowResolution <= caps.maxShadowResolution) break;
        limited = true;
        if (mode == performance) break; // No lower tier. Apply explicit device caps.
        mode = tier == high ? balanced : performance;
    }
    p.effective = mode;
    p.maxRenderEdge = (std::min)(profile.maxRenderEdge, caps.maxRenderEdge);
    p.shadowResolution = (std::min)(profile.shadowResolution, caps.maxShadowResolution);
    p.extent = fitExtent(p.viewport.width, p.viewport.height, p.maxRenderEdge);
    p.photometric = req.stage || mode == cinematic;
    p.sceneSamples = p.photometric ? 4u : 1u;
    if (missing) p.reason = limited ? missing4xAndLimits : missingPhotometric4x;
    else if (limited) p.reason = deviceLimits;
    return p;
}

struct QualityTransition {
    QualityPlan plan;
    bool rebuildPipeline, resizeOnly, resetHistory;
};

class QualitySession {
  public:
    explicit QualitySession(QualityRequest initial = {})
        : state(initial), current(resolveQualityPlan(initial)) {}
    [[nodiscard]] const QualityPlan& plan() const noexcept { return current; }
    [[nodiscard]] QualityTransition select(QualityPreset preset) {
        return apply({preset, state.viewport, state.stage, state.capabilities});
    }
    [[nodiscard]] QualityTransition select(QualityPreset preset, RenderExtent viewport) {
        return apply({preset, viewport, state.stage, state.capabilities});
    }
    [[nodiscard]] QualityTransition resize(unsigned width, unsigned height) {
        return apply({state.preset, {width, height}, state.stage, state.capabilities});
    }
    [[nodiscard]] QualityTransition setStage(bool stage) {
        return apply({state.preset, state.viewport, stage, state.capabilities});
    }
    [[nodiscard]] QualityTransition setCapabilities(QualityCapabilities caps) {
        return apply({state.preset, state.viewport, state.stage, caps});
    }

    [[nodiscard]] QualityCapabilities capabilities() const noexcept { return state.capabilities; }

  private:
    QualityTransition apply(QualityRequest next) {
        const auto plan = resolveQualityPlan(next);
        // A stage can add shadow pages even if both pipelines already use 4x.
        const bool rebuild = plan.runnable() && (!current.runnable() || plan.stage != current.stage ||
                                                 plan.shadowResolution != current.shadowResolution ||
                                                 plan.sceneSamples != current.sceneSamples);
        const bool resize = plan.runnable() && !rebuild && plan.extent != current.extent;
        state = next;
        current = plan;
        return {current, rebuild, resize, rebuild || resize};
    }

    QualityRequest state;
    QualityPlan current;
};

struct QualityCommitResult {
    bool applied = false;
    bool blocked = false;
    QualityTransition transition{};
    std::string error;
};

// Apply a QualitySession mutation on a copy and commit only after the host setup succeeds.
// Blocked requests (such as offline Reference) and failed allocations leave `session` unchanged.
template <class MutateFn, class ApplyFn>
[[nodiscard]] inline QualityCommitResult tryCommitQuality(QualitySession& session, MutateFn&& mutate,
                                                          ApplyFn&& apply) {
    try {
        QualitySession candidate = session;
        const QualityTransition transition = mutate(candidate);
        if (!transition.plan.runnable()) {
            return {
                .applied = false,
                .blocked = true,
                .transition = transition,
                .error = qualityFallbackReason(transition.plan.reason),
            };
        }
        if (!apply(transition)) {
            return {
                .applied = false,
                .blocked = false,
                .transition = transition,
                .error = "Quality transition setup failed",
            };
        }
        session = candidate;
        return {
            .applied = true,
            .blocked = false,
            .transition = transition,
            .error = {},
        };
    } catch (const std::exception& e) {
        return {
            .applied = false,
            .blocked = false,
            .transition = {},
            .error = e.what(),
        };
    } catch (...) {
        return {
            .applied = false,
            .blocked = false,
            .transition = {},
            .error = "Unexpected error applying quality transition",
        };
    }
}

} // namespace model_viewer
