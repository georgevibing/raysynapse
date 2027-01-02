#pragma once

#include "optics.hpp"
#include <raysynapse/render/camera.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>

namespace model_viewer {

// Offline reference only. The caller supplies scene-linear samples and decides
// convergence. Never substitute a symmetric Perspective for the sample matrices.
enum class ShutterAlignment : std::uint8_t { start, center, end };

struct ShutterSettings {
    double frameTimeSeconds = 0;
    double frameDurationSeconds = 1.0 / 24;
    double shutterAngleDeg = 180;
    ShutterAlignment alignment = ShutterAlignment::center;
};

struct LensReferenceConfig {
    // Pose and clip planes only. Optics and output dimensions set FOV and aspect.
    raysynapse::render::Perspective baseCamera{{0, 0, 0},    {0, 0, -1}, kDefaultPhysicalFovY,
                                           1672.f / 941, .05f,       100};
    OpticsSettings optics{};
    float focusDistanceMeters = 2;
    float fNumber = 0; // zero selects a pinhole at the same focus-dependent FOV
    unsigned width = 1672, height = 941, sampleCount = 64;
    ShutterSettings shutter{};
    bool subpixelJitter = false;
};

struct LensSample {
    glm::dvec2 apertureDisc{0}, apertureOffsetMeters{0}, subpixelJitterPx{0};
    double timestampSeconds{}, weight{};
    glm::dvec3 eye{};
    glm::dmat4 view{1}, projection{1}, viewProjection{1};
};

struct LensReferenceSequence {
    double effectiveFovYRad{}, apertureRadiusMeters{};
    double shutterDurationSeconds{}, shutterOpenSeconds{}, shutterCloseSeconds{};
    float linearExposureGain = 1;
    std::vector<LensSample> samples;
};

namespace lens_detail {

inline bool finite(const auto& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline double focalMeters(const OpticsSettings& lens) {
    if (!(lens.focalMm > 0 && lens.sensorHeightMm > 0) || !std::isfinite(lens.focalMm) ||
        !std::isfinite(lens.sensorHeightMm) || !std::isfinite(lens.exposureEV))
        throw std::invalid_argument("Expected finite optics with positive focal length and sensor height");
    return double(lens.focalMm) / 1000;
}

inline double radicalInverse(unsigned index, unsigned base) {
    double result = 0, power = 1;
    while (index) {
        power /= base;
        result += (index % base) * power;
        index /= base;
    }
    return result;
}

inline double alignmentOffset(ShutterAlignment alignment) {
    switch (alignment) {
    case ShutterAlignment::start:
        return 0;
    case ShutterAlignment::center:
        return .5;
    case ShutterAlignment::end:
        return 1;
    }
    throw std::invalid_argument("Unknown shutter alignment");
}

// Derive the frame from directions, never (eye + forward) - eye. The latter
// rounds differently at each aperture offset, especially for close focus.
inline void pose(LensSample& s, const raysynapse::render::Perspective& camera) {
    const glm::dvec3 forward(camera.forward), up(camera.up);
    const auto side = glm::cross(forward, up);
    if (!finite(camera.eye) || !finite(forward) || !finite(up) || !(glm::dot(side, side) > 0) ||
        std::abs(glm::dot(forward, forward) - 1) > .001)
        throw std::invalid_argument("Expected a finite pose, unit forward and non-collinear up");
    const auto axis = glm::normalize(forward);
    const auto right = glm::normalize(side);
    const auto vertical = glm::cross(right, axis);
    s.eye = glm::dvec3(camera.eye) + right * s.apertureOffsetMeters.x + vertical * s.apertureOffsetMeters.y;
    s.view = glm::transpose(glm::dmat4({right, 0}, {vertical, 0}, {-axis, 0}, {0, 0, 0, 1}));
    s.view[3] = {-glm::dot(right, s.eye), -glm::dot(vertical, s.eye), glm::dot(axis, s.eye), 1};
}

} // namespace lens_detail

// One-based Halton(2,3) with the Shirley-Chiu concentric square-to-disc map.
[[nodiscard]] inline glm::dvec2 lowDiscrepancyDiscSample(unsigned index) {
    if (!index)
        throw std::invalid_argument("Aperture indices start at one");
    const double a = 2 * lens_detail::radicalInverse(index, 2) - 1;
    const double b = 2 * lens_detail::radicalInverse(index, 3) - 1;
    if (a == 0 && b == 0)
        return glm::dvec2(0);
    const bool horizontal = std::abs(a) > std::abs(b);
    const double angle = std::numbers::pi / 4 * (horizontal ? b / a : 2 - a / b);
    return (horizontal ? a : b) * glm::dvec2(std::cos(angle), std::sin(angle));
}

[[nodiscard]] inline double thinLensImageDistanceMeters(const OpticsSettings& lens, double focus) {
    const double f = lens_detail::focalMeters(lens);
    if (!std::isfinite(focus) || !(focus > f))
        throw std::invalid_argument("Focus must be finite and beyond the focal length");
    return f * (focus / (focus - f));
}

[[nodiscard]] inline double apertureRadiusMeters(const OpticsSettings& lens, float fNumber) {
    const double f = lens_detail::focalMeters(lens);
    if (!std::isfinite(fNumber) || fNumber < 0)
        throw std::invalid_argument("Expected a positive f-number or zero for pinhole");
    return fNumber == 0 ? 0 : f / (2.0 * fNumber);
}

// Signed radius from docs/qualification.md. Positive near, negative far.
// Group by inverse depth to keep the far limit finite even at DBL_MAX.
[[nodiscard]] inline double signedCircleOfConfusionRadiusPx(const OpticsSettings& lens, double focus,
                                                            float fNumber, double depth, unsigned height) {
    const double f = lens_detail::focalMeters(lens);
    const double aperture = apertureRadiusMeters(lens, fNumber);
    if (!height || !std::isfinite(depth) || !(depth > 0) || !std::isfinite(focus) || !(focus > f))
        throw std::invalid_argument("Invalid depth, focus distance or output height");
    if (aperture == 0)
        return 0;
    const double scale = height * aperture * (1000.0 / lens.sensorHeightMm) * f;
    const double radius = focus >= depth ? scale * ((focus - depth) / (focus - f)) / depth
                                         : scale * ((focus - depth) / depth) / (focus - f);
    if (!std::isfinite(radius))
        throw std::invalid_argument("Circle of confusion exceeds numeric range");
    return radius;
}

[[nodiscard]] inline glm::dvec2 projectWorldToPixel(const glm::dmat4& vp, glm::dvec3 world, unsigned width,
                                                    unsigned height) {
    const auto clip = vp * glm::dvec4(world, 1);
    if (!width || !height || !lens_detail::finite(clip) || !std::isfinite(clip.w) || !(clip.w > 0))
        throw std::invalid_argument("Expected valid viewport and finite point in front of camera");
    const glm::dvec2 pixel{(.5 * clip.x / clip.w + .5) * width, (.5 - .5 * clip.y / clip.w) * height};
    if (!std::isfinite(pixel.x) || !std::isfinite(pixel.y))
        throw std::invalid_argument("Projected position exceeds numeric range");
    return pixel;
}

// The time callback lets a moving camera follow the same shutter as the scene.
// Pose changes are allowed within a shot. Sensor, focal length and focus are fixed.
template <class CameraAt>
[[nodiscard]] LensReferenceSequence generateLensReferenceSequence(const LensReferenceConfig& cfg,
                                                                  CameraAt cameraAt) {
    if (!cfg.width || !cfg.height || !cfg.sampleCount)
        throw std::invalid_argument("Expected positive image dimensions and sample count");
    // Match the precision of the settings before widening to double. E.g.
    // 0.05f widened to double is slightly larger than 50.0 / 1000.0.
    if (!(cfg.focusDistanceMeters > cfg.optics.focalMm / 1000.f))
        throw std::invalid_argument("Focus must exceed focal length at camera precision");
    const double focus = cfg.focusDistanceMeters;
    const double imageDistance = thinLensImageDistanceMeters(cfg.optics, focus);
    const double tanY = cfg.optics.sensorHeightMm / (2000 * imageDistance);
    const double tanX = tanY * cfg.width / cfg.height;
    const auto& shutter = cfg.shutter;
    if (!std::isfinite(shutter.frameTimeSeconds) || !std::isfinite(shutter.frameDurationSeconds) ||
        shutter.frameDurationSeconds < 0 || !(shutter.shutterAngleDeg >= 0 && shutter.shutterAngleDeg <= 360))
        throw std::invalid_argument("Invalid shutter time, duration or angle");
    const double offset = lens_detail::alignmentOffset(shutter.alignment);
    const double duration = shutter.frameDurationSeconds * (shutter.shutterAngleDeg / 360);
    const bool moving = shutter.frameDurationSeconds > 0 && shutter.shutterAngleDeg > 0;
    LensReferenceSequence seq;
    seq.effectiveFovYRad = 2 * std::atan(tanY);
    if (!(seq.effectiveFovYRad > 0 && seq.effectiveFovYRad < std::numbers::pi))
        throw std::invalid_argument("Lens field of view is outside (0, pi)");
    seq.apertureRadiusMeters = apertureRadiusMeters(cfg.optics, cfg.fNumber);
    seq.linearExposureGain = exposureGain(1, cfg.optics.exposureEV);
    seq.shutterDurationSeconds = duration;
    seq.shutterOpenSeconds = shutter.frameTimeSeconds - offset * duration;
    seq.shutterCloseSeconds = shutter.frameTimeSeconds + (1 - offset) * duration;
    if (!std::isfinite(seq.shutterOpenSeconds) || !std::isfinite(seq.shutterCloseSeconds))
        throw std::invalid_argument("Shutter interval overflowed");
    seq.samples.reserve(cfg.sampleCount);
    double previous = seq.shutterOpenSeconds;
    for (unsigned i = 0; i < cfg.sampleCount; ++i) {
        LensSample s;
        const double fraction = (i + .5) / cfg.sampleCount;
        s.timestampSeconds = shutter.frameTimeSeconds + (fraction - offset) * duration;
        if (moving && !(s.timestampSeconds > previous && s.timestampSeconds < seq.shutterCloseSeconds))
            throw std::invalid_argument("Shutter spacing exceeds available time precision");
        previous = s.timestampSeconds;
        s.weight = 1.0 / cfg.sampleCount;
        if (seq.apertureRadiusMeters > 0) {
            s.apertureDisc = lowDiscrepancyDiscSample(i + 1);
            s.apertureOffsetMeters = s.apertureDisc * seq.apertureRadiusMeters;
        }

        const auto camera = cameraAt(s.timestampSeconds);
        lens_detail::pose(s, camera);
        const double n = camera.nearClip, f = camera.farClip;
        if (!(0 < n && n < f && std::isfinite(f)))
            throw std::invalid_argument("Expected 0 < near clip < far clip");
        // Start symmetric. Translate the frustum on the focus plane by -offset.
        // Set the shift directly to avoid subtracting nearly equal frustum edges.
        s.projection = glm::frustumRH_ZO(-n * tanX, n * tanX, -n * tanY, n * tanY, n, f);
        s.projection[2][0] = -s.apertureOffsetMeters.x / (focus * tanX);
        s.projection[2][1] = -s.apertureOffsetMeters.y / (focus * tanY);
        if (cfg.subpixelJitter) {
            s.subpixelJitterPx = {lens_detail::radicalInverse(i + 1, 5) - .5,
                                  lens_detail::radicalInverse(i + 1, 7) - .5};
            s.projection[2][0] += 2 * s.subpixelJitterPx.x / cfg.width;
            s.projection[2][1] += 2 * s.subpixelJitterPx.y / cfg.height;
        }
        s.viewProjection = s.projection * s.view;
        seq.samples.push_back(s);
    }
    return seq;
}

[[nodiscard]] inline LensReferenceSequence generateLensReferenceSequence(const LensReferenceConfig& cfg) {
    return generateLensReferenceSequence(cfg, [&](double) { return cfg.baseCamera; });
}

// Store a double-precision running mean. Absolute radiance and total weight
// may be large enough for a weighted sum to overflow even when the mean is finite.
class LinearHdrAccumulator {
  public:
    LinearHdrAccumulator(unsigned width, unsigned height) {
        if (!width || !height || width > mean.max_size() / height)
            throw std::invalid_argument("Invalid accumulator dimensions");
        mean.resize(std::size_t(width) * height, glm::dvec3(0));
    }

    void reset() {
        std::fill(mean.begin(), mean.end(), glm::dvec3(0));
        accumulatedWeight = 0;
        count = 0;
    }

    void accumulate(std::span<const glm::vec3> linearRgb, double weight = 1) {
        const double total = accumulatedWeight + weight;
        if (!(weight > 0) || !std::isfinite(total) || total == accumulatedWeight ||
            count == (std::numeric_limits<unsigned>::max)())
            throw std::invalid_argument("Invalid or unrepresentable sample weight");
        if (linearRgb.size() != mean.size())
            throw std::invalid_argument("Sample dimensions mismatch");
        for (const auto& pixel : linearRgb)
            if (!lens_detail::finite(pixel))
                throw std::invalid_argument("Non-finite HDR pixel");
        const double fraction = weight / total;
        for (std::size_t i = 0; i < mean.size(); ++i)
            mean[i] += (glm::dvec3(linearRgb[i]) - mean[i]) * fraction;
        accumulatedWeight = total;
        ++count;
    }

    [[nodiscard]] std::vector<glm::vec3> resolve() const {
        if (!count)
            throw std::logic_error("Cannot resolve without samples");
        std::vector<glm::vec3> result;
        result.reserve(mean.size());
        for (const auto& pixel : mean)
            result.emplace_back(pixel);
        return result;
    }

    [[nodiscard]] unsigned sampleCount() const { return count; }
    [[nodiscard]] double totalWeight() const { return accumulatedWeight; }

  private:
    std::vector<glm::dvec3> mean;
    double accumulatedWeight{};
    unsigned count{};
};

} // namespace model_viewer
