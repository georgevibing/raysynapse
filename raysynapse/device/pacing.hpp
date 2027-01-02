#pragma once

// Opt-in frame-rate cap and render scale for a host loop. CPU only, no global
// state, no clock reads and no sleeping. See docs/frame-stats.md.

#include "hud.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace raysynapse::gpu {
// Decides when to draw from timestamps the host supplies. Deadlines are
// anchor + n / rate, so lateness never accumulates. A missed deadline is
// skipped, never replayed. Keep simulation on its own fixed timestep.
class FramePacer {
  public:
    static constexpr double minRate = 1, maxRate = 1000; // Frames per second. 0 is uncapped.
    static constexpr double maxTime = 4294967296.;       // Largest accepted |timestamp| in seconds.
    // A frame this many seconds early still counts, at most a quarter period. It absorbs
    // display callback jitter. The schedule itself does not move.
    static constexpr double tolerance = .001;

    enum class Status { draw, wait, invalid };
    struct Step {
        Status status = Status::invalid;
        double deadline = 0;       // Next scheduled time on the host clock. Equals now when uncapped.
        std::uint64_t skipped = 0; // Deadlines missed since the previous permitted frame.
    };

    explicit FramePacer(double framesPerSecond = 0) { setRate(framesPerSecond); }

    // Throws std::invalid_argument and keeps the old schedule on a bad rate.
    // The current rate is a no-op. A new one restarts the schedule.
    void setRate(double framesPerSecond) {
        if (!(framesPerSecond == 0 || (framesPerSecond >= minRate && framesPerSecond <= maxRate)))
            throw std::invalid_argument("Frame rate must be 0 (uncapped) or 1 to 1000 frames per second");
        if (framesPerSecond == rate_)
            return;
        rate_ = framesPerSecond;
        reset();
    }
    [[nodiscard]] double rate() const noexcept { return rate_; }

    // The next valid step() draws and anchors a new schedule.
    void reset() noexcept { started_ = false; }

    // Call with one monotonic clock in seconds. `draw` consumes the permit. A
    // timestamp that moves backwards restarts the schedule and draws. A non-finite
    // or out-of-range one returns `invalid` with deadline 0 and changes nothing.
    [[nodiscard]] Step step(double now) noexcept {
        if (!(std::abs(now) <= maxTime)) // NaN fails
            return {};
        if (rate_ == 0)
            return {Status::draw, now, 0};
        if (!started_ || now < last_) {
            started_ = true;
            anchor_ = last_ = now;
            next_ = 1;
            return {Status::draw, deadline(), 0};
        }
        last_ = now;
        const double early = std::min(tolerance, .25 / rate_);
        const auto slot = static_cast<std::uint64_t>((now - anchor_ + early) * rate_);
        if (slot < next_)
            return {Status::wait, deadline(), 0};
        const auto skipped = slot - next_;
        next_ = slot + 1;
        return {Status::draw, deadline(), skipped};
    }

  private:
    double rate_ = 0, anchor_ = 0, last_ = 0;
    std::uint64_t next_ = 0;
    bool started_ = false;

    [[nodiscard]] double deadline() const noexcept { return anchor_ + static_cast<double>(next_) / rate_; }
};

// Scale native window pixels to a RenderTarget, leaving the HUD at native size.
// Empty for a zero-sized (minimised) window. Over either limit, the size shrinks
// to fit with its aspect kept to the nearest pixel, so read it back from the result.
// 8192 is the side every WebGPU device supports. D3D12 accepts 16384.
// Use maxPixels to bound the memory or the cost of the target.
[[nodiscard]] inline std::optional<RenderTarget> scaledTarget(unsigned width, unsigned height, float scale,
                                                              unsigned maxSide = 8192,
                                                              std::uint64_t maxPixels = UINT64_MAX) {
    if (!(scale > 0) || !std::isfinite(scale))
        throw std::invalid_argument("Render scale is " + std::to_string(scale) + ". It must be finite and above 0");
    if (!maxSide || !maxPixels)
        throw std::invalid_argument("The largest side and the pixel count of a scaled target must be at least 1");
    if (!width || !height)
        return std::nullopt;
    const double w = width, h = height;
    const double fit =
        std::min({double(scale), maxSide / std::max(w, h), std::sqrt(double(maxPixels) / (w * h))});
    const auto side = [&](double v) {
        return static_cast<unsigned>(std::clamp(std::round(v * fit), 1., double(maxSide)));
    };
    RenderTarget target{side(w), side(h)};
    // Rounding up, or the one-pixel minimum, can pass the pixel limit. Trim the longer side.
    auto& longer = target.width > target.height ? target.width : target.height;
    const auto shorter = std::min(target.width, target.height);
    longer = static_cast<unsigned>(std::min<std::uint64_t>(longer, maxPixels / shorter));
    return target;
}
} // namespace raysynapse::gpu
