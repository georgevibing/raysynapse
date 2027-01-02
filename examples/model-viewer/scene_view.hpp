#pragma once

#include "optics.hpp"
#include <raysynapse/render/camera.hpp>
#include <raysynapse/render/scene.hpp>
#include <raysynapse/render/visibility.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace model_viewer {

inline constexpr float kDefaultYaw = 0.3f;
inline constexpr float kDefaultPitch = 0.17f;
inline constexpr float kDefaultZoom = 1.0f;
inline constexpr float kDefaultLightAzimuth = 0.68f;
inline constexpr float kLightAzimuthOffset = 0.80f;
inline constexpr float kLightElevation = 0.56f;
inline constexpr float kDefaultFovY = 42.0f * std::numbers::pi_v<float> / 180.0f;
inline constexpr float kMaxPitch = 1.53f;
inline constexpr float kMinZoom = 0.1f;
inline constexpr float kMaxZoom = 20.0f;
inline constexpr float kMinRadius = 1e-4f;
inline constexpr float kFramePadding = 1.22f;

enum class QualityTier : int { low = 0, standard = 1, high = 2 };

struct BudgetProfile {
    unsigned maxRenderEdge;
    unsigned shadowResolution;
    const char* name;
};

[[nodiscard]] constexpr BudgetProfile budgetProfile(int qualityIndex) noexcept {
    constexpr std::array<BudgetProfile, 3> profiles{{
        {960u, 512u, "low"},
        {1440u, 1024u, "standard"},
        {2048u, 2048u, "high"},
    }};
    const int clamped = std::clamp(qualityIndex, 0, 2);
    return profiles[static_cast<size_t>(clamped)];
}

[[nodiscard]] inline std::optional<int> parseQualityName(std::string_view name) noexcept {
    if (name == "low")
        return static_cast<int>(QualityTier::low);
    if (name == "standard")
        return static_cast<int>(QualityTier::standard);
    if (name == "high")
        return static_cast<int>(QualityTier::high);
    return std::nullopt;
}

struct RenderExtent {
    unsigned width = 1;
    unsigned height = 1;
    bool operator==(const RenderExtent&) const = default;
};

// Clamp dimensions so neither edge exceeds maxEdge while preserving aspect ratio.
[[nodiscard]] inline RenderExtent fitExtent(unsigned width, unsigned height, unsigned maxEdge) {
    if (width == 0 || height == 0 || maxEdge == 0)
        throw std::invalid_argument("Render dimensions must be positive");
    const unsigned longest = std::max(width, height);
    if (longest <= maxEdge)
        return {width, height};
    const double scale = static_cast<double>(maxEdge) / static_cast<double>(longest);
    const auto scaledW = static_cast<unsigned>(std::llround(static_cast<double>(width) * scale));
    const auto scaledH = static_cast<unsigned>(std::llround(static_cast<double>(height) * scale));
    return {std::clamp(scaledW, 1u, maxEdge), std::clamp(scaledH, 1u, maxEdge)};
}

struct ModelBounds {
    glm::vec3 minimum{-0.5f};
    glm::vec3 maximum{0.5f};
    glm::vec3 center{0.0f};
    float radius = 0.5f;
};

[[nodiscard]] inline bool isFiniteVec3(glm::vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] inline ModelBounds computeModelBounds(const raysynapse::render::Scene& scene) {
    if (scene.draws.empty() || scene.nodes.empty())
        throw std::invalid_argument("Scene contains no drawable geometry");

    std::vector<bool> visible;
    scene.updateVisibility(visible);
    bool anyVisible = false;
    for (const auto& draw : scene.draws) {
        if (draw.node < visible.size() && visible[draw.node]) {
            anyVisible = true;
            break;
        }
    }

    uint64_t totalIndices = 0;
    for (const auto& draw : scene.draws) {
        if (anyVisible && draw.node < visible.size() && !visible[draw.node])
            continue;
        totalIndices += draw.indexCount;
    }

    glm::vec3 lo(std::numeric_limits<float>::infinity());
    glm::vec3 hi(-std::numeric_limits<float>::infinity());
    const bool exactScan = totalIndices > 0 && totalIndices <= 2'000'000ULL;

    auto includePoint = [&](glm::vec3 p) {
        if (!isFiniteVec3(p))
            throw std::invalid_argument("Scene contains non-finite vertex coordinates");
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    };

    for (const auto& draw : scene.draws) {
        if (draw.node >= scene.nodes.size())
            throw std::invalid_argument("Draw references missing scene node");
        if (anyVisible && !visible[draw.node])
            continue;
        const glm::mat4& world = scene.nodes[draw.node].world;
        if (exactScan) {
            if (draw.firstIndex > scene.indices.size() ||
                draw.indexCount > scene.indices.size() - draw.firstIndex)
                throw std::invalid_argument("Draw index range out of bounds");
            for (uint32_t i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
                const uint32_t vtx = scene.indices[i];
                if (vtx >= scene.vertices.size())
                    throw std::invalid_argument("Draw vertex index out of bounds");
                includePoint(glm::vec3(world * glm::vec4(scene.vertices[vtx].position, 1.0f)));
            }
        } else {
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 corner{
                    (c & 1) ? draw.maximum.x : draw.minimum.x,
                    (c & 2) ? draw.maximum.y : draw.minimum.y,
                    (c & 4) ? draw.maximum.z : draw.minimum.z,
                };
                includePoint(glm::vec3(world * glm::vec4(corner, 1.0f)));
            }
        }
    }

    if (!isFiniteVec3(lo) || !isFiniteVec3(hi))
        throw std::invalid_argument("Cannot compute finite scene bounds");

    const glm::vec3 center = 0.5f * (lo + hi);
    float maxDistSq = 0.0f;
    for (const auto& draw : scene.draws) {
        if (anyVisible && !visible[draw.node])
            continue;
        const glm::mat4& world = scene.nodes[draw.node].world;
        if (exactScan) {
            for (uint32_t i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
                const glm::vec3 p =
                    glm::vec3(world * glm::vec4(scene.vertices[scene.indices[i]].position, 1.0f));
                const glm::vec3 d = p - center;
                maxDistSq = std::max(maxDistSq, glm::dot(d, d));
            }
        } else {
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 corner{
                    (c & 1) ? draw.maximum.x : draw.minimum.x,
                    (c & 2) ? draw.maximum.y : draw.minimum.y,
                    (c & 4) ? draw.maximum.z : draw.minimum.z,
                };
                const glm::vec3 d = glm::vec3(world * glm::vec4(corner, 1.0f)) - center;
                maxDistSq = std::max(maxDistSq, glm::dot(d, d));
            }
        }
    }

    const float radius = std::max(std::sqrt(maxDistSq), kMinRadius);
    if (!std::isfinite(radius))
        throw std::invalid_argument("Scene radius is not finite");
    return {lo, hi, center, radius};
}

struct SceneDrawCounts {
    uint32_t totalDraws = 0;
    uint32_t opaqueDraws = 0;
    uint32_t transparentDraws = 0;
    uint64_t totalTriangles = 0;
};

[[nodiscard]] inline SceneDrawCounts computeSceneDrawCounts(const raysynapse::render::Scene& scene) {
    SceneDrawCounts counts;
    counts.totalDraws = static_cast<uint32_t>(scene.draws.size());
    std::vector<bool> visible;
    scene.updateVisibility(visible);
    for (const auto& draw : scene.draws) {
        if (draw.node < visible.size() && !visible[draw.node])
            continue;
        const bool blended =
            draw.material < scene.materials.size() && scene.materials[draw.material].blend;
        if (blended)
            ++counts.transparentDraws;
        else
            ++counts.opaqueDraws;
        counts.totalTriangles += static_cast<uint64_t>(draw.indexCount / 3u);
    }
    return counts;
}

struct CameraBasis {
    glm::vec3 right;
    glm::vec3 up;
    glm::vec3 forward;
};

// Default yaw=0, pitch=0 places eye on +Z looking toward -Z with +Y up.
// Positive pitch places the eye above the origin looking downward.
[[nodiscard]] inline glm::vec3 orbitDirection(float yawRad, float pitchRad) noexcept {
    const float safeYaw = std::isfinite(yawRad) ? yawRad : kDefaultYaw;
    const float clampedPitch = sanitizeScalar(pitchRad, kDefaultPitch, -kMaxPitch, kMaxPitch);
    const float cp = std::cos(clampedPitch);
    const float sp = std::sin(clampedPitch);
    const float sy = std::sin(safeYaw);
    const float cy = std::cos(safeYaw);
    return glm::normalize(glm::vec3{sy * cp, sp, cy * cp});
}

[[nodiscard]] inline CameraBasis cameraBasis(float yawRad, float pitchRad) noexcept {
    const glm::vec3 forward = -orbitDirection(yawRad, pitchRad);
    const glm::vec3 worldUp{0.0f, 1.0f, 0.0f};
    const glm::vec3 right = glm::normalize(glm::cross(forward, worldUp));
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));
    return {right, up, forward};
}

[[nodiscard]] inline float orbitDistance(float radius, float fovY, float aspect, float zoomFactor) noexcept {
    const float safeRadius = (std::isfinite(radius) && radius > kMinRadius) ? radius : kMinRadius;
    const float safeFovY = sanitizeScalar(fovY, kDefaultFovY, kMinPhysicalFovY, kMaxPhysicalFovY);
    const float safeAspect = (std::isfinite(aspect) && aspect > 0.0f) ? aspect : 1.0f;
    const float safeZoom = sanitizeScalar(zoomFactor, kDefaultZoom, kMinZoom, kMaxZoom);
    const float halfV = 0.5f * safeFovY;
    const float halfH = std::atan(std::tan(halfV) * safeAspect);
    const float limitingHalf = std::min(halfV, halfH);
    const float minSin = (safeFovY == kDefaultFovY) ? 0.05f : 0.01f;
    const float baseDistance = (safeRadius / std::max(std::sin(limitingHalf), minSin)) * kFramePadding;
    return baseDistance / safeZoom;
}

[[nodiscard]] inline glm::vec3 orbitEye(const ModelBounds& bounds, float yawRad, float pitchRad, float aspect,
                                        float zoomFactor, float fovY = kDefaultFovY) noexcept {
    const float dist = orbitDistance(bounds.radius, fovY, aspect, zoomFactor);
    return bounds.center + orbitDirection(yawRad, pitchRad) * dist;
}

[[nodiscard]] inline raysynapse::render::Perspective makePerspective(glm::vec3 eye, float yawRad, float pitchRad,
                                                                 float aspect, const ModelBounds& bounds,
                                                                 float referenceDistance,
                                                                 float fovY = kDefaultFovY) noexcept {
    const float safeRadius =
        (std::isfinite(bounds.radius) && bounds.radius > kMinRadius) ? bounds.radius : kMinRadius;
    const float safeFovY = sanitizeScalar(fovY, kDefaultFovY, kMinPhysicalFovY, kMaxPhysicalFovY);
    const float safeAspect = (std::isfinite(aspect) && aspect > 0.0f) ? aspect : 1.0f;
    const float safeRefDist =
        (std::isfinite(referenceDistance) && referenceDistance > kMinRadius) ? referenceDistance : safeRadius;
    const float eyeDist = glm::length(eye - bounds.center);
    // Avoid 1-ULP farClip jitter during fixed-zoom orbit (Renderer resets TAA on exact clip-plane changes).
    const float span = (std::isfinite(eyeDist) && eyeDist > safeRefDist * 1.001f) ? eyeDist : safeRefDist;
    const float farClip = std::max(span + safeRadius * 4.0f, safeRadius * 12.0f);
    const float nearClip =
        std::max(safeRadius * 0.005f, std::min(safeRefDist * 0.02f, farClip / 4000.0f));
    const auto basis = cameraBasis(yawRad, pitchRad);
    return {
        .eye = eye,
        .forward = basis.forward,
        .fovY = safeFovY,
        .aspect = safeAspect,
        .nearClip = nearClip,
        .farClip = std::max(farClip, nearClip * 2.0f),
        .up = {0.0f, 1.0f, 0.0f},
    };
}

class CameraController {
  public:
    // Native interactive state.
    float yaw = kDefaultYaw;
    float pitch = kDefaultPitch;
    float zoom = kDefaultZoom;
    float lightAzimuth = kDefaultLightAzimuth;
    bool animateKey = false;

    void resetAll() noexcept {
        yaw = kDefaultYaw;
        pitch = kDefaultPitch;
        zoom = kDefaultZoom;
        lightAzimuth = kDefaultLightAzimuth;
        animateKey = false;
        resetFlight();
    }

    void resetFlight() noexcept {
        flying = false;
        flyEyeInitialized = false;
        flyEye = glm::vec3(0.0f);
        flyYaw = yaw;
        flyPitch = pitch;
        flySpeedScale = 1.6f;
        pendingWebLocalMove = glm::vec3(0.0f);
        hasLastOrbitEye = false;
        lastOrbitEye = glm::vec3(0.0f);
    }

    [[nodiscard]] bool isFlying() const noexcept { return flying; }
    [[nodiscard]] float flightSpeedScale() const noexcept { return flySpeedScale; }

    void orbitDrag(float dx, float dy) noexcept {
        if (flying)
            return;
        yaw = std::remainder(yaw - dx * 0.006f, 2.0f * std::numbers::pi_v<float>);
        pitch = std::clamp(pitch + dy * 0.006f, -kMaxPitch, kMaxPitch);
    }

    void dragLight(float dx) noexcept {
        lightAzimuth = std::remainder(lightAzimuth + dx * 0.008f, 2.0f * std::numbers::pi_v<float>);
    }

    void adjustZoom(float notches) noexcept {
        if (!std::isfinite(notches))
            return;
        if (flying) {
            flySpeedScale = std::clamp(flySpeedScale * std::exp2(notches * 0.35f), 0.15f, 32.0f);
        } else {
            zoom = std::clamp(zoom * std::pow(1.12f, notches), kMinZoom, kMaxZoom);
        }
    }

    void toggleNativeFlight(const ModelBounds& bounds, float aspect, float fovY = kDefaultFovY) noexcept {
        if (flying) {
            flying = false;
            flyEyeInitialized = false;
            return;
        }
        flyEye = orbitEye(bounds, yaw, pitch, aspect, zoom, fovY);
        flyYaw = yaw;
        flyPitch = pitch;
        flyEyeInitialized = true;
        flying = true;
    }

    void startFlightAt(glm::vec3 eye, glm::vec3 forward) noexcept {
        flyEye = eye;
        flyYaw = std::atan2(-forward.x, -forward.z);
        flyPitch = std::asin(std::clamp(-forward.y, -1.0f, 1.0f));
        flying = flyEyeInitialized = true;
        pendingWebLocalMove = {};
    }

    [[nodiscard]] float flightYaw() const noexcept { return flyYaw; }
    [[nodiscard]] float flightPitch() const noexcept { return flyPitch; }

    void lookFlight(float dx, float dy) noexcept {
        if (!flying)
            return;
        flyYaw = std::remainder(flyYaw - dx * 0.0025f, 2.0f * std::numbers::pi_v<float>);
        flyPitch = std::clamp(flyPitch + dy * 0.0025f, -kMaxPitch, kMaxPitch);
    }

    void stepNative(float dt, const ModelBounds& bounds, float rightAxis, float upAxis, float forwardAxis,
                    bool boost, bool slow) noexcept {
        const float clampedDt = std::clamp(dt, 0.0f, 0.05f);
        if (animateKey) {
            lightAzimuth = std::remainder(lightAzimuth + clampedDt * 0.7f, 2.0f * std::numbers::pi_v<float>);
        }
        if (!flying)
            return;
        const auto basis = cameraBasis(flyYaw, flyPitch);
        glm::vec3 travel =
            basis.right * rightAxis + glm::vec3(0.0f, 1.0f, 0.0f) * upAxis + basis.forward * forwardAxis;
        const float len = glm::length(travel);
        if (len > 1.0f)
            travel /= len;
        const float multiplier = (boost == slow) ? 1.0f : (boost ? 3.0f : 0.25f);
        const float unitsPerSecond = std::max(bounds.radius, kMinRadius) * flySpeedScale * multiplier;
        flyEye += travel * (unitsPerSecond * clampedDt);
    }

    [[nodiscard]] raysynapse::render::Perspective currentNativePerspective(const ModelBounds& bounds,
                                                                       float aspect,
                                                                       float fovY = kDefaultFovY) const noexcept {
        const float refDist = orbitDistance(bounds.radius, fovY, aspect, zoom);
        if (flying) {
            return makePerspective(flyEye, flyYaw, flyPitch, aspect, bounds, refDist, fovY);
        }
        const glm::vec3 eye = orbitEye(bounds, yaw, pitch, aspect, zoom, fovY);
        return makePerspective(eye, yaw, pitch, aspect, bounds, refDist, fovY);
    }

    // Web contract:
    // _rs_fly(dx, dy, dz) receives local right/up/forward displacements in fractions of model radius.
    // _rs_fly(0, 0, 0) on toggle in BOTH directions toggles flight and resets offset.
    void webFly(float dx, float dy, float dz) noexcept {
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
            return;
        if (dx == 0.0f && dy == 0.0f && dz == 0.0f) {
            flying = !flying;
            pendingWebLocalMove = glm::vec3(0.0f);
            if (flying) {
                if (hasLastOrbitEye) {
                    flyEye = lastOrbitEye;
                    flyEyeInitialized = true;
                } else {
                    flyEyeInitialized = false;
                }
            } else {
                flyEyeInitialized = false;
            }
            return;
        }
        if (!flying) {
            flying = true;
            if (hasLastOrbitEye) {
                flyEye = lastOrbitEye;
                flyEyeInitialized = true;
            } else {
                flyEyeInitialized = false;
            }
        }
        pendingWebLocalMove += glm::vec3{dx, dy, dz};
    }

    [[nodiscard]] raysynapse::render::Perspective resolveWebPerspective(const ModelBounds& bounds, float aspect,
                                                                    float yawRad, float pitchRad,
                                                                    float zoomFactor,
                                                                    float fovY = kDefaultFovY) noexcept {
        const float clampedPitch = std::clamp(pitchRad, -kMaxPitch, kMaxPitch);
        const float refDist = orbitDistance(bounds.radius, fovY, aspect, zoomFactor);
        const glm::vec3 orbitPos = orbitEye(bounds, yawRad, clampedPitch, aspect, zoomFactor, fovY);
        if (!flying) {
            lastOrbitEye = orbitPos;
            hasLastOrbitEye = true;
            pendingWebLocalMove = glm::vec3(0.0f);
            return makePerspective(orbitPos, yawRad, clampedPitch, aspect, bounds, refDist, fovY);
        }
        if (!flyEyeInitialized) {
            flyEye = hasLastOrbitEye ? lastOrbitEye : orbitPos;
            flyEyeInitialized = true;
        }
        if (pendingWebLocalMove != glm::vec3(0.0f)) {
            const auto basis = cameraBasis(yawRad, clampedPitch);
            const float scale = std::max(bounds.radius, kMinRadius);
            flyEye += (basis.right * pendingWebLocalMove.x + basis.up * pendingWebLocalMove.y +
                       basis.forward * pendingWebLocalMove.z) *
                      scale;
            pendingWebLocalMove = glm::vec3(0.0f);
        }
        return makePerspective(flyEye, yawRad, clampedPitch, aspect, bounds, refDist, fovY);
    }

  private:
    bool flying = false;
    bool flyEyeInitialized = false;
    bool hasLastOrbitEye = false;
    glm::vec3 flyEye{0.0f};
    glm::vec3 lastOrbitEye{0.0f};
    glm::vec3 pendingWebLocalMove{0.0f};
    float flyYaw = kDefaultYaw;
    float flyPitch = kDefaultPitch;
    float flySpeedScale = 1.6f;
};

struct LightSetup {
    // Almost-black cool graphite background (maps via Reinhard + sRGB to ~#1b1f27).
    glm::vec4 clear{0.011f, 0.014f, 0.021f, 1.0f};
    glm::vec3 ambient{0.16f, 0.19f, 0.24f};
    float exposure = 1.0f;
    glm::vec3 direction{0.6f, 0.55f, 0.58f};
    glm::vec3 radiance{3.4f, 3.25f, 3.0f};
    glm::vec3 pointPosition{0.0f, 1.0f, 1.0f};
    glm::vec3 pointIntensity{0.0f};
};

[[nodiscard]] inline LightSetup computeLightSetup(const ModelBounds& bounds, float lightAzimuthRad) noexcept {
    LightSetup setup;
    const float az = (std::isfinite(lightAzimuthRad) ? lightAzimuthRad : 0.0f) + kLightAzimuthOffset;
    const float ce = std::cos(kLightElevation);
    const float se = std::sin(kLightElevation);
    setup.direction = glm::normalize(glm::vec3{std::sin(az) * ce, se, std::cos(az) * ce});

    // Scale-invariant opposite cool fill light so shadowed metallic faces retain readable form.
    const float fillDist = std::max(bounds.radius, kMinRadius) * 4.0f;
    const glm::vec3 fillDir =
        glm::normalize(glm::vec3{-std::sin(az) * 0.85f, 0.35f, -std::cos(az) * 0.45f + 0.45f});
    setup.pointPosition = bounds.center + fillDir * fillDist;
    const float distSq = fillDist * fillDist;
    if (std::isfinite(distSq) && distSq < 1e30f) {
        setup.pointIntensity = glm::vec3{0.55f, 0.68f, 0.90f} * distSq;
    } else {
        setup.pointIntensity = glm::vec3{0.0f};
    }
    return setup;
}

struct ShadowSetup {
    glm::vec3 center{0.0f};
    float extent = 1.0f;
    float bias = 0.002f;
    float penumbra = 1.25f;
};

[[nodiscard]] inline ShadowSetup computeShadowSetup(const ModelBounds& bounds,
                                                    unsigned shadowResolution) noexcept {
    const float extent = std::max(bounds.radius * 1.15f, 0.002f);
    const float res = static_cast<float>(std::max(shadowResolution, 32u));
    const float texel = (2.0f * extent) / res;
    const float bias = std::max(texel * 0.75f, 1e-5f);
    return {
        .center = bounds.center,
        .extent = extent,
        .bias = bias,
        .penumbra = 1.25f,
    };
}

struct BenchmarkSummary {
    double p50Ms = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
};

[[nodiscard]] inline BenchmarkSummary summarizeBenchmarkMs(std::vector<double> samplesMs) {
    if (samplesMs.empty())
        throw std::invalid_argument("Benchmark requires at least one frame sample");
    for (double value : samplesMs) {
        if (!std::isfinite(value) || value < 0.0)
            throw std::invalid_argument("Benchmark frame sample must be finite and nonnegative");
    }
    std::sort(samplesMs.begin(), samplesMs.end());
    auto percentile = [&](double pct) -> double {
        const size_t n = samplesMs.size();
        const size_t rank = static_cast<size_t>(std::ceil((pct / 100.0) * static_cast<double>(n)));
        const size_t idx = rank > 0 ? std::min(n - 1, rank - 1) : 0u;
        return samplesMs[idx];
    };
    return {
        .p50Ms = percentile(50.0),
        .p95Ms = percentile(95.0),
        .p99Ms = percentile(99.0),
    };
}

struct CliOptions {
    std::filesystem::path packPath;
    std::filesystem::path capturePath;
    int qualityIndex = static_cast<int>(QualityTier::standard);
    bool shadows = true;
    bool benchmark = false;
    bool showHelp = false;
};

[[nodiscard]] inline CliOptions parseCli(int argc, const char* const* argv) {
    CliOptions opts;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto requireValue = [&](std::string_view flag) -> std::string_view {
            if (i + 1 >= argc || argv[i + 1][0] == '\0')
                throw std::invalid_argument("Missing value for " + std::string(flag));
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h") {
            opts.showHelp = true;
            return opts;
        }
        if (arg == "--capture") {
            if (!opts.capturePath.empty())
                throw std::invalid_argument("Duplicate --capture option");
            opts.capturePath = std::filesystem::path(requireValue(arg));
        } else if (arg == "--quality") {
            const auto name = requireValue(arg);
            const auto parsed = parseQualityName(name);
            if (!parsed)
                throw std::invalid_argument("Invalid --quality '" + std::string(name) +
                                            "' (expected low, standard or high)");
            opts.qualityIndex = *parsed;
        } else if (arg == "--no-shadows") {
            opts.shadows = false;
        } else if (arg == "--benchmark") {
            opts.benchmark = true;
        } else if (arg.starts_with("--")) {
            throw std::invalid_argument("Unknown option: " + std::string(arg));
        } else {
            if (!opts.packPath.empty())
                throw std::invalid_argument("Unexpected extra argument: " + std::string(arg));
            opts.packPath = std::filesystem::path(arg);
        }
    }
    if (opts.benchmark && opts.capturePath.empty())
        throw std::invalid_argument("--benchmark requires --capture");
    return opts;
}

} // namespace model_viewer
