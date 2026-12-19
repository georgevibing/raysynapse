#pragma once

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace model_viewer {

inline constexpr double kShotTrackFps = 30.0;
inline constexpr unsigned kMaxShotFrame = 108000u;
inline constexpr std::size_t kMaxShotKeys = 256u;
inline constexpr double kMaxShotCoord = 10000.0;
inline constexpr double kMinShotHorizontalM = 0.01;
inline constexpr double kMaxShotVerticalSlope = 20.0;

struct ShotKey {
    unsigned frame = 0;
    glm::vec3 eye{0.0f};
    glm::vec3 target{0.0f, 0.0f, -1.0f};
    bool cut = false;
    bool operator==(const ShotKey&) const = default;
};

struct ShotPose {
    glm::vec3 eye{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    unsigned shot = 0;
    bool operator==(const ShotPose&) const = default;
};

// Shared opt-in authored camera track for model_viewer stages (30 fps absolute frames, fixed +Y up).
class ShotTrack {
  public:
    ShotTrack() = default;
    bool operator==(const ShotTrack&) const = default;

    void add(ShotKey key) {
        if (keys_.size() >= kMaxShotKeys)
            throw std::invalid_argument("ShotTrack exceeds maximum of 256 keys");
        if (keys_.empty()) {
            if (key.frame != 0u || !key.cut)
                throw std::invalid_argument("First ShotKey must have frame 0 and cut = true");
        } else if (key.frame <= keys_.back().key.frame || key.frame > kMaxShotFrame) {
            throw std::invalid_argument("ShotKey frame must be strictly increasing and <= 108000");
        }
        const glm::dvec3 eye(key.eye), target(key.target), dir = target - eye;
        if (!validPoint(eye) || !validPoint(target))
            throw std::invalid_argument("ShotKey eye and target must be finite in [-10000, 10000]");
        if (!validDirection(dir))
            throw std::invalid_argument("ShotKey look direction is degenerate or too close to vertical");
        if (!keys_.empty() && !key.cut &&
            !validBridge(glm::dvec3(keys_.back().key.target) - glm::dvec3(keys_.back().key.eye), dir)) {
            throw std::invalid_argument("ShotTrack segment becomes degenerate or too close to vertical");
        }
        const unsigned shot = keys_.empty() ? 0u : (keys_.back().shot + (key.cut ? 1u : 0u));
        keys_.push_back(Entry{.key = key, .shot = shot});
    }

    [[nodiscard]] bool empty() const noexcept { return keys_.empty(); }
    [[nodiscard]] unsigned lastFrame() const noexcept { return keys_.empty() ? 0u : keys_.back().key.frame; }

    [[nodiscard]] ShotPose sample(double frame) const {
        if (keys_.empty() || !std::isfinite(frame))
            throw std::invalid_argument("ShotTrack::sample requires a non-empty track and finite frame");
        if (frame <= 0.0) return poseAt(keys_.front());
        if (frame >= static_cast<double>(keys_.back().key.frame)) return poseAt(keys_.back());

        const auto it = std::upper_bound(keys_.begin(), keys_.end(), frame, [](double f, const Entry& e) {
            return f < static_cast<double>(e.key.frame);
        });
        const Entry &a = *(it - 1), &b = *it;
        if (b.key.cut) return poseAt(a);

        const double t0 = static_cast<double>(a.key.frame), t1 = static_cast<double>(b.key.frame);
        const double u = std::clamp((frame - t0) / (t1 - t0), 0.0, 1.0);
        const double s = u * u * (3.0 - 2.0 * u);
        return makePose((1.0 - s) * glm::dvec3(a.key.eye) + s * glm::dvec3(b.key.eye),
                        (1.0 - s) * glm::dvec3(a.key.target) + s * glm::dvec3(b.key.target), a.shot);
    }

  private:
    struct Entry {
        ShotKey key{};
        unsigned shot = 0;
        bool operator==(const Entry&) const = default;
    };

    [[nodiscard]] static bool validPoint(glm::dvec3 p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
               std::abs(p.x) <= kMaxShotCoord && std::abs(p.y) <= kMaxShotCoord && std::abs(p.z) <= kMaxShotCoord;
    }
    [[nodiscard]] static bool validDirection(glm::dvec3 d) noexcept {
        const double horiz = std::hypot(d.x, d.z);
        return std::isfinite(horiz) && horiz >= kMinShotHorizontalM && std::abs(d.y) <= kMaxShotVerticalSlope * horiz;
    }
    [[nodiscard]] static bool validBridge(glm::dvec3 a, glm::dvec3 b) noexcept {
        const glm::dvec3 d = b - a;
        const double dh2 = d.x * d.x + d.z * d.z, ah = a.x * d.x + a.z * d.z;
        if (dh2 > 0.0 && !validDirection(a + std::clamp(-ah / dh2, 0.0, 1.0) * d)) return false;
        // f(s) = kSlopeSq * |h(s)|^2 - y(s)^2 is quadratic in s; with valid endpoints,
        // an interior minimum exists only when quadA > 0 at s0 = -quadB / quadA.
        constexpr double kSlopeSq = kMaxShotVerticalSlope * kMaxShotVerticalSlope;
        if (const double quadA = kSlopeSq * dh2 - d.y * d.y; quadA > 0.0) {
            const double s0 = -(kSlopeSq * ah - a.y * d.y) / quadA;
            if (std::isfinite(s0) && s0 > 0.0 && s0 < 1.0 && !validDirection(a + s0 * d)) return false;
        }
        return true;
    }
    [[nodiscard]] static ShotPose makePose(glm::dvec3 eye, glm::dvec3 target, unsigned shot) noexcept {
        return {.eye = glm::vec3(eye), .forward = glm::vec3(glm::normalize(target - eye)), .shot = shot};
    }
    [[nodiscard]] static ShotPose poseAt(const Entry& e) noexcept {
        return makePose(glm::dvec3(e.key.eye), glm::dvec3(e.key.target), e.shot);
    }

    std::vector<Entry> keys_;
};

} // namespace model_viewer
