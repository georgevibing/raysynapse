#pragma once

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <type_traits>
#include <vector>

namespace model_viewer {

// Default 24 mm sensor height with focal = 24 / (2 * tan(21 deg)) so default vertical FOV matches 42 deg.
inline constexpr float kDefaultFocalMm = 31.2610688f;
inline constexpr float kMinFocalMm = 8.0f;
inline constexpr float kMaxFocalMm = 400.0f;

inline constexpr float kDefaultSensorHeightMm = 24.0f;
inline constexpr float kMinSensorHeightMm = 2.0f;
inline constexpr float kMaxSensorHeightMm = 120.0f;

inline constexpr float kDefaultExposureEV = 0.0f;
inline constexpr float kMinExposureEV = -10.0f;
inline constexpr float kMaxExposureEV = 10.0f;

inline constexpr float kDefaultPhysicalFovY = 42.0f * std::numbers::pi_v<float> / 180.0f;
inline constexpr float kMinPhysicalFovY = 2.0f * std::numbers::pi_v<float> / 180.0f;
inline constexpr float kMaxPhysicalFovY = 150.0f * std::numbers::pi_v<float> / 180.0f;

// Studio temporal resolve defaults (single-sample raster + Halton jitter + TAA).
inline constexpr float kStudioTemporalFeedback = 0.9f;
inline constexpr unsigned kStudioJitterPeriod = 32u;

// Finish control limits (aligned with engine finish domains).
inline constexpr float kMinTemperature = -1.0f;
inline constexpr float kMaxTemperature = 1.0f;
inline constexpr float kMinContrast = 0.5f;
inline constexpr float kMaxContrast = 2.0f;
inline constexpr float kMinSaturation = 0.0f;
inline constexpr float kMaxSaturation = 2.0f;
inline constexpr float kMinBloom = 0.0f;
inline constexpr float kMaxBloom = 1.0f;
inline constexpr int kMinFinishDebug = 0;
inline constexpr int kShadedNormalDebug = 6;
inline constexpr int kAlbedoMipDebug = 7;
inline constexpr int kMaxFinishDebug = kAlbedoMipDebug;

[[nodiscard]] constexpr int cycleFinishDebug(int current, bool backwards) noexcept {
    constexpr int count = kMaxFinishDebug + 1;
    return (current + (backwards ? count - 1 : 1)) % count;
}

[[nodiscard]] constexpr bool usesTemporalSampling(bool studio, int debug) noexcept {
    return studio && debug != kShadedNormalDebug && debug != kAlbedoMipDebug;
}

struct OpticsSettings {
    float focalMm = kDefaultFocalMm;
    float sensorHeightMm = kDefaultSensorHeightMm;
    float exposureEV = kDefaultExposureEV;

    bool operator==(const OpticsSettings&) const = default;
};

struct FinishSettings {
    bool filmic = true;
    float temperature = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float bloom = 0.0f;
    int debug = 0;

    bool operator==(const FinishSettings&) const = default;
};

struct FrameStats {
    uint64_t frameIndex = 0;
    uint32_t totalDraws = 0;
    uint32_t opaqueDraws = 0;
    uint32_t transparentDraws = 0;
    uint64_t totalTriangles = 0;
    unsigned width = 0;
    unsigned height = 0;
    unsigned temporalSample = 0;
    bool historyReset = true;
    bool studio = false;

    bool operator==(const FrameStats&) const = default;
};

[[nodiscard]] inline float sanitizeScalar(float value, float fallback, float lo, float hi) noexcept {
    if (!std::isfinite(value))
        return fallback;
    return std::clamp(value, lo, hi);
}

[[nodiscard]] inline OpticsSettings sanitizeOptics(float focalMm, float sensorHeightMm,
                                                   float exposureEV) noexcept {
    return {
        .focalMm = sanitizeScalar(focalMm, kDefaultFocalMm, kMinFocalMm, kMaxFocalMm),
        .sensorHeightMm =
            sanitizeScalar(sensorHeightMm, kDefaultSensorHeightMm, kMinSensorHeightMm, kMaxSensorHeightMm),
        .exposureEV = sanitizeScalar(exposureEV, kDefaultExposureEV, kMinExposureEV, kMaxExposureEV),
    };
}

[[nodiscard]] inline FinishSettings sanitizeFinish(bool filmic, float temperature, float contrast,
                                                   float saturation, float bloom, int debug) noexcept {
    return {
        .filmic = filmic,
        .temperature = sanitizeScalar(temperature, 0.0f, kMinTemperature, kMaxTemperature),
        .contrast = sanitizeScalar(contrast, 1.0f, kMinContrast, kMaxContrast),
        .saturation = sanitizeScalar(saturation, 1.0f, kMinSaturation, kMaxSaturation),
        .bloom = sanitizeScalar(bloom, 0.0f, kMinBloom, kMaxBloom),
        .debug = std::clamp(debug, kMinFinishDebug, kMaxFinishDebug),
    };
}

// Physical thin-lens vertical field of view in radians: 2 * atan(sensorHeight / (2 * focal)).
[[nodiscard]] inline float verticalFovRad(const OpticsSettings& optics) noexcept {
    const auto safe = sanitizeOptics(optics.focalMm, optics.sensorHeightMm, optics.exposureEV);
    // Round once after evaluating the lens projection in double precision.
    const float raw = float(2.0 * std::atan(double(safe.sensorHeightMm) / (2.0 * safe.focalMm)));
    return std::clamp(raw, kMinPhysicalFovY, kMaxPhysicalFovY);
}

// Horizontal field of view in radians for a given vertical FOV and viewport aspect (width / height).
[[nodiscard]] inline float horizontalFovRad(float fovYRad, float aspect) noexcept {
    const float safeFovY =
        sanitizeScalar(fovYRad, kDefaultPhysicalFovY, kMinPhysicalFovY, kMaxPhysicalFovY);
    const float safeAspect = (std::isfinite(aspect) && aspect > 0.0f) ? aspect : 1.0f;
    return 2.0f * std::atan(std::tan(0.5f * safeFovY) * safeAspect);
}

// Linear exposure gain with EV stop compensation: baseExposure * 2^exposureEV.
[[nodiscard]] inline float exposureGain(float baseExposure, float exposureEV) noexcept {
    const float safeBase = (std::isfinite(baseExposure) && baseExposure > 0.0f) ? baseExposure : 1.0f;
    const float safeEV = sanitizeScalar(exposureEV, kDefaultExposureEV, kMinExposureEV, kMaxExposureEV);
    return safeBase * std::exp2(safeEV);
}

// Requires Effects::finish with assignable finish fields; fails to compile if missing.
template <class EffectsT>
concept StudioFinishEffects = requires(EffectsT& e, bool filmic, float scalar, int debug) {
    e.finish.filmic = filmic;
    e.finish.temperature = scalar;
    e.finish.contrast = scalar;
    e.finish.saturation = scalar;
    e.finish.bloom = scalar;
    e.finish.debug = static_cast<std::remove_cvref_t<decltype(e.finish.debug)>>(debug);
};

// Applies sanitized FinishSettings to Effects::finish when enabled; leaves Effects untouched when disabled.
template <StudioFinishEffects EffectsT>
inline void applyStudioFinish(EffectsT& effects, const FinishSettings& finish, bool enabled) noexcept {
    if (!enabled)
        return;
    const FinishSettings safe = sanitizeFinish(finish.filmic, finish.temperature, finish.contrast,
                                               finish.saturation, finish.bloom, finish.debug);
    effects.finish.filmic = safe.filmic;
    effects.finish.temperature = safe.temperature;
    effects.finish.contrast = safe.contrast;
    effects.finish.saturation = safe.saturation;
    effects.finish.bloom = safe.bloom;
    effects.finish.debug = static_cast<std::remove_cvref_t<decltype(effects.finish.debug)>>(safe.debug);
}

[[nodiscard]] inline float angularDistanceRad(float a, float b) noexcept {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    if (!std::isfinite(a) || !std::isfinite(b))
        return std::numbers::pi_v<float>;
    return std::abs(std::remainder(a - b, kTwoPi));
}

struct TemporalFrameKey {
    unsigned width = 0;
    unsigned height = 0;
    glm::vec3 eye{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    float fovY = 0.0f;
    float lightAzimuth = 0.0f;
    bool flying = false;
    bool studio = false;
};

struct TemporalCutThresholds {
    // Eye jump threshold expressed as a fraction of model radius.
    float translationRadiusScale = 0.35f;
    // Minimum dot product between consecutive unit forward vectors before cutting.
    float directionCosine = 0.94f;
    // Vertical FOV change threshold in radians.
    float fovRad = 1e-4f;
    // Any key light azimuth change above this threshold invalidates history to prevent smearing.
    float lightAzimuthRad = 1e-6f;
};

// Tracks frame-to-frame continuity for studio TAA.
// Control changes, explicit resets, resizes, camera cuts, flight toggles and moving lights
// all trigger a history cut.
class TemporalCutDetector {
  public:
    void invalidate() noexcept { valid = false; }
    [[nodiscard]] bool hasHistory() const noexcept { return valid; }

    [[nodiscard]] bool shouldCut(const TemporalFrameKey& current, float modelRadius,
                                 const TemporalCutThresholds& thresholds = {}) const noexcept {
        if (!valid)
            return true;
        if (current.width != previous.width || current.height != previous.height)
            return true;
        if (current.studio != previous.studio || current.flying != previous.flying)
            return true;
        const float fovThreshold =
            (std::isfinite(thresholds.fovRad) && thresholds.fovRad >= 0.0f) ? thresholds.fovRad : 1e-4f;
        if (!std::isfinite(current.fovY) || !std::isfinite(previous.fovY) ||
            std::abs(current.fovY - previous.fovY) > fovThreshold)
            return true;
        const float lightThreshold =
            (std::isfinite(thresholds.lightAzimuthRad) && thresholds.lightAzimuthRad >= 0.0f)
                ? thresholds.lightAzimuthRad
                : 1e-6f;
        if (angularDistanceRad(current.lightAzimuth, previous.lightAzimuth) > lightThreshold)
            return true;

        const float safeRadius =
            (std::isfinite(modelRadius) && modelRadius > 1e-4f) ? modelRadius : 1e-4f;
        const float scale = (std::isfinite(thresholds.translationRadiusScale) &&
                             thresholds.translationRadiusScale >= 0.0f)
                                ? thresholds.translationRadiusScale
                                : 0.35f;
        const float maxStep = safeRadius * scale;
        const glm::vec3 eyeDelta = current.eye - previous.eye;
        const float dist = glm::length(eyeDelta);
        if (!std::isfinite(dist) || dist > maxStep)
            return true;

        const float minCos = sanitizeScalar(thresholds.directionCosine, 0.94f, -1.0f, 1.0f);
        const float dirDot = glm::dot(previous.forward, current.forward);
        if (!std::isfinite(dirDot) || dirDot < minCos)
            return true;

        return false;
    }

    void commit(const TemporalFrameKey& current) noexcept {
        previous = current;
        valid = true;
    }

  private:
    TemporalFrameKey previous{};
    bool valid = false;
};

// Reproducible normalized capture path sampler (u in [0, 1]).
struct CaptureKeyframe {
    float t = 0.0f;
    float yaw = 0.3f;
    float pitch = 0.17f;
    float zoom = 1.0f;
    float lightAzimuth = 0.68f;
    float focalMm = kDefaultFocalMm;
    float exposureEV = kDefaultExposureEV;
    bool cutBefore = false;
};

struct CapturePose {
    float yaw = 0.3f;
    float pitch = 0.17f;
    float zoom = 1.0f;
    float lightAzimuth = 0.68f;
    float focalMm = kDefaultFocalMm;
    float exposureEV = kDefaultExposureEV;
    bool cut = false;
};

class CapturePath {
  public:
    CapturePath() = default;

    explicit CapturePath(std::vector<CaptureKeyframe> keys) : keyframes(std::move(keys)) {
        for (auto& k : keyframes) {
            k.t = sanitizeScalar(k.t, 0.0f, 0.0f, 1.0f);
            k.yaw = std::isfinite(k.yaw) ? k.yaw : 0.3f;
            k.pitch = sanitizeScalar(k.pitch, 0.17f, -1.53f, 1.53f);
            k.zoom = sanitizeScalar(k.zoom, 1.0f, 0.1f, 20.0f);
            k.lightAzimuth = std::isfinite(k.lightAzimuth) ? k.lightAzimuth : 0.68f;
            k.focalMm = sanitizeScalar(k.focalMm, kDefaultFocalMm, kMinFocalMm, kMaxFocalMm);
            k.exposureEV = sanitizeScalar(k.exposureEV, kDefaultExposureEV, kMinExposureEV, kMaxExposureEV);
        }
        std::stable_sort(keyframes.begin(), keyframes.end(),
                         [](const CaptureKeyframe& a, const CaptureKeyframe& b) { return a.t < b.t; });
    }

    [[nodiscard]] bool empty() const noexcept { return keyframes.empty(); }
    [[nodiscard]] size_t size() const noexcept { return keyframes.size(); }

    // Sample at normalized parameter u in [0, 1].
    // Smoothly interpolates within continuous segments and snaps without blending at cutBefore boundaries.
    [[nodiscard]] CapturePose sample(float u, bool smoothstep = true) const noexcept {
        if (keyframes.empty())
            return {};
        const float clampedU = sanitizeScalar(u, 0.0f, 0.0f, 1.0f);
        if (keyframes.size() == 1 || clampedU <= keyframes.front().t)
            return poseFrom(keyframes.front(), keyframes.front().cutBefore);
        if (clampedU >= keyframes.back().t)
            return poseFrom(keyframes.back(), keyframes.back().cutBefore && clampedU == keyframes.back().t);

        // Find the last keyframe with t <= clampedU.
        size_t i0 = 0;
        while (i0 + 1 < keyframes.size() && keyframes[i0 + 1].t <= clampedU)
            ++i0;
        if (i0 + 1 >= keyframes.size())
            return poseFrom(keyframes.back(), keyframes.back().cutBefore);

        const auto& a = keyframes[i0];
        const auto& b = keyframes[i0 + 1];

        // Exact landing on a cut keyframe snaps to it with cut=true.
        if (clampedU == a.t && a.cutBefore)
            return poseFrom(a, true);
        // Never interpolate across a segment whose target keyframe starts a hard cut.
        if (b.cutBefore)
            return poseFrom(a, false);

        const float span = b.t - a.t;
        if (!(span > 1e-7f))
            return poseFrom(b, b.cutBefore);

        const float rawAlpha = std::clamp((clampedU - a.t) / span, 0.0f, 1.0f);
        const float alpha = smoothstep ? (rawAlpha * rawAlpha * (3.0f - 2.0f * rawAlpha)) : rawAlpha;
        return {
            .yaw = std::lerp(a.yaw, b.yaw, alpha),
            .pitch = std::lerp(a.pitch, b.pitch, alpha),
            .zoom = std::lerp(a.zoom, b.zoom, alpha),
            .lightAzimuth = std::lerp(a.lightAzimuth, b.lightAzimuth, alpha),
            .focalMm = std::lerp(a.focalMm, b.focalMm, alpha),
            .exposureEV = std::lerp(a.exposureEV, b.exposureEV, alpha),
            .cut = false,
        };
    }

    // Sample discrete frameIndex in [0, frameCount - 1].
    // Sets pose.cut = true on frame 0 and whenever a cutBefore keyframe is crossed since the previous frame.
    [[nodiscard]] CapturePose sampleFrame(unsigned frameIndex, unsigned frameCount,
                                          bool smoothstep = true) const noexcept {
        if (frameCount <= 1u) {
            auto pose = sample(0.0f, smoothstep);
            pose.cut = true;
            return pose;
        }
        const unsigned clampedIdx = std::min(frameIndex, frameCount - 1u);
        const float denom = static_cast<float>(frameCount - 1u);
        const float u = static_cast<float>(clampedIdx) / denom;
        auto pose = sample(u, smoothstep);
        if (clampedIdx == 0u) {
            pose.cut = true;
            return pose;
        }
        const float prevU = static_cast<float>(clampedIdx - 1u) / denom;
        for (const auto& k : keyframes) {
            if (k.cutBefore && k.t > prevU && k.t <= u) {
                pose.cut = true;
                break;
            }
        }
        return pose;
    }

  private:
    static CapturePose poseFrom(const CaptureKeyframe& k, bool cut) noexcept {
        return {
            .yaw = k.yaw,
            .pitch = k.pitch,
            .zoom = k.zoom,
            .lightAzimuth = k.lightAzimuth,
            .focalMm = k.focalMm,
            .exposureEV = k.exposureEV,
            .cut = cut,
        };
    }

    std::vector<CaptureKeyframe> keyframes;
};

// Built-in reproducible studio capture paths.
[[nodiscard]] inline CapturePath makeTurntablePath(float startYaw = 0.3f, float pitch = 0.17f,
                                                   float zoom = 1.0f, float lightAzimuth = 0.68f,
                                                   float focalMm = kDefaultFocalMm,
                                                   float exposureEV = kDefaultExposureEV) {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    return CapturePath({
        {.t = 0.0f,
         .yaw = startYaw,
         .pitch = pitch,
         .zoom = zoom,
         .lightAzimuth = lightAzimuth,
         .focalMm = focalMm,
         .exposureEV = exposureEV,
         .cutBefore = false},
        {.t = 1.0f,
         .yaw = startYaw + kTwoPi,
         .pitch = pitch,
         .zoom = zoom,
         .lightAzimuth = lightAzimuth,
         .focalMm = focalMm,
         .exposureEV = exposureEV,
         .cutBefore = false},
    });
}

[[nodiscard]] inline CapturePath makeLightSweepPath(float yaw = 0.3f, float pitch = 0.17f, float zoom = 1.0f,
                                                    float startLightAzimuth = 0.68f,
                                                    float focalMm = kDefaultFocalMm,
                                                    float exposureEV = kDefaultExposureEV) {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    return CapturePath({
        {.t = 0.0f,
         .yaw = yaw,
         .pitch = pitch,
         .zoom = zoom,
         .lightAzimuth = startLightAzimuth,
         .focalMm = focalMm,
         .exposureEV = exposureEV,
         .cutBefore = false},
        {.t = 1.0f,
         .yaw = yaw,
         .pitch = pitch,
         .zoom = zoom,
         .lightAzimuth = startLightAzimuth + kTwoPi,
         .focalMm = focalMm,
         .exposureEV = exposureEV,
         .cutBefore = false},
    });
}

// Multi-shot studio reel with explicit hard cuts between wide, hero 3/4 and telephoto framing.
[[nodiscard]] inline CapturePath makeCutReelPath(float lightAzimuth = 0.68f,
                                                 float exposureEV = kDefaultExposureEV) {
    return CapturePath({
        // Shot 1: 35mm wide hero drift
        {.t = 0.0f,
         .yaw = 0.3f,
         .pitch = 0.17f,
         .zoom = 1.0f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 35.0f,
         .exposureEV = exposureEV,
         .cutBefore = false},
        {.t = 0.33f,
         .yaw = 0.65f,
         .pitch = 0.22f,
         .zoom = 1.05f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 35.0f,
         .exposureEV = exposureEV,
         .cutBefore = false},
        // Shot 2: hard cut to 85mm reverse 3/4
        {.t = 0.34f,
         .yaw = -1.15f,
         .pitch = 0.08f,
         .zoom = 1.15f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 85.0f,
         .exposureEV = exposureEV,
         .cutBefore = true},
        {.t = 0.66f,
         .yaw = -0.80f,
         .pitch = 0.14f,
         .zoom = 1.20f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 85.0f,
         .exposureEV = exposureEV,
         .cutBefore = false},
        // Shot 3: hard cut to 135mm tight detail
        {.t = 0.67f,
         .yaw = 0.05f,
         .pitch = -0.05f,
         .zoom = 1.35f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 135.0f,
         .exposureEV = exposureEV,
         .cutBefore = true},
        {.t = 1.0f,
         .yaw = 0.25f,
         .pitch = 0.05f,
         .zoom = 1.35f,
         .lightAzimuth = lightAzimuth,
         .focalMm = 135.0f,
         .exposureEV = exposureEV,
         .cutBefore = false},
    });
}

} // namespace model_viewer
