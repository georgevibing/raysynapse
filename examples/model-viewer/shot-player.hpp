#pragma once

#include "shot-track.hpp"
#include <algorithm>
#include <cmath>

namespace model_viewer {
// The take has its own clock. Returning to orbit restores the ordinary stage clock.
class ShotPlayer {
  public:
    [[nodiscard]] bool active() const noexcept { return enabled; }
    [[nodiscard]] bool playing() const noexcept { return enabled && running; }
    [[nodiscard]] double frame() const noexcept { return position; }

    bool seek(const ShotTrack& track, unsigned frame) noexcept {
        if (track.empty() || frame > track.lastFrame()) return false;
        enabled = true;
        running = first = false;
        position = frame;
        return true;
    }

    bool key(const ShotTrack& track, int code) noexcept {
        if (track.empty()) return false;
        if (code == 'T' && enabled) {
            *this = {};
            return true;
        }
        if (!enabled && code != 'T') return false;
        if (code == 'T' || code == 'K') {
            enabled = true;
            position = 0;
            running = first = track.lastFrame() > 0;
        } else if (code == 'P') {
            if (position == track.lastFrame()) position = 0;
            running = first = !running && track.lastFrame() > 0;
        } else if (code == 'J' || code == 'L') {
            // From a fractional frame, step to the adjacent integer without skipping a cut.
            const double next = code == 'J' ? std::ceil(position) - 1 : std::floor(position) + 1;
            position = std::clamp(next, 0.0, double(track.lastFrame()));
            running = first = false;
        } else {
            return false;
        }
        return true;
    }

    void advance(const ShotTrack& track, double dt) noexcept {
        if (!playing() || !std::isfinite(dt) || dt < 0) return;
        // Don't skip frame zero (or a paused pose) on the first display refresh.
        if (first) {
            first = false;
            return;
        }
        position = std::min(double(track.lastFrame()), position + dt * kShotTrackFps);
        if (position == track.lastFrame()) running = false;
    }

  private:
    double position = 0;
    bool enabled = false, running = false, first = false;
};
} // namespace model_viewer
