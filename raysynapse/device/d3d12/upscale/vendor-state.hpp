#pragma once
#include "vendor.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace raysynapse::gpu::d3d12::upscale::vendor::logic {

inline bool validSize(Size s) {
    return s.width && s.height && s.width <= 16384 && s.height <= 16384;
}
inline bool validSettings(const Settings& s) {
    return validSize(s.output) && s.mode >= Mode::native && s.mode <= Mode::ultraPerformance &&
           (s.depth == Depth::standard || s.depth == Depth::reversed);
}
// Resource descriptors and ownership are additionally checked by each backend.
inline bool validFrame(const Frame& f, Size render, Size output) {
    const auto finite = [](const auto& values) {
        return std::all_of(values.begin(), values.end(), [](auto v) { return std::isfinite(v); });
    };
    const auto pixelJitter = [&](const auto& values) {
        const double x = values[0] * double(render.width), y = values[1] * double(render.height);
        return std::isfinite(x) && std::isfinite(y) &&
               std::abs(x) <= std::numeric_limits<float>::max() && std::abs(y) <= std::numeric_limits<float>::max();
    };
    const auto& i = f.images;
    return validSize(render) && validSize(output) && f.render == render &&
           render.width <= output.width && render.height <= output.height &&
           i.color && i.depth && i.motion && i.exposure && i.output &&
           i.output != i.color && i.output != i.depth && i.output != i.motion &&
           i.output != i.exposure && i.output != i.reactive && i.output != i.composition &&
           i.output != i.biasHint &&
           std::isfinite(f.preExposure) && f.preExposure > 0 &&
           std::isfinite(f.milliseconds) && f.milliseconds >= 0 &&
           std::isfinite(f.nearClip) && f.nearClip > 0 &&
           std::isfinite(f.farClip) && f.farClip > f.nearClip &&
           std::isfinite(f.verticalFov) && f.verticalFov > 0 && f.verticalFov < 3.141592654f &&
           std::isfinite(f.viewSpaceToMeters) && f.viewSpaceToMeters > 0 &&
           finite(f.eye) && pixelJitter(f.jitter) && pixelJitter(f.previousJitter) &&
           finite(f.viewProjection) && finite(f.previousViewProjection);
}

// One monotonic token index for all subviews of a presented frame. Validation
// is separate from commit so a failed native token request consumes no index.
class Tokens {
    std::uint64_t serial_ = 0;
    std::uint32_t index_ = 0;
    bool used_ = false;
  public:
    enum class Request { fresh, reuse, stale, exhausted };
    [[nodiscard]] Request inspect(std::uint64_t serial) const {
        if (!used_) return Request::fresh;
        if (serial < serial_) return Request::stale;
        if (serial == serial_) return Request::reuse;
        return index_ == std::numeric_limits<std::uint32_t>::max() ? Request::exhausted : Request::fresh;
    }
    [[nodiscard]] std::uint32_t nextIndex() const { return used_ ? index_ + 1U : 0U; }
    bool commit(std::uint64_t serial) {
        const auto request = inspect(serial);
        if (request == Request::reuse) return true;
        if (request != Request::fresh) return false;
        index_ = nextIndex(); serial_ = serial; used_ = true; return true;
    }
};

// Allocation admission shared by native callbacks and portable recording fakes.
// No allocation, exceptions, or integer overflow in the callback path.
class Budget {
    Memory callbacks_;
    std::uint64_t live_ = 0, peak_ = 0;
    bool refused_ = false;
  public:
    explicit Budget(Memory callbacks = {}) : callbacks_(callbacks) {}
    [[nodiscard]] bool valid() const {
        return bool(callbacks_.reserve) == bool(callbacks_.release);
    }
    bool reserve(std::uint64_t bytes) {
        if (!valid() || bytes > callbacks_.limit || live_ > callbacks_.limit - bytes ||
            (callbacks_.reserve && !callbacks_.reserve(callbacks_.user, bytes))) {
            refused_ = true; return false;
        }
        live_ += bytes; peak_ = std::max(peak_, live_); return true;
    }
    bool release(std::uint64_t bytes) {
        if (bytes > live_) return false;
        live_ -= bytes;
        if (callbacks_.release) callbacks_.release(callbacks_.user, bytes);
        return true;
    }
    [[nodiscard]] std::uint64_t bytes() const { return live_; }
    [[nodiscard]] std::uint64_t peak() const { return peak_; }
    [[nodiscard]] bool refused() const { return refused_; }
    void clearRefusal() { refused_ = false; }
};

// The same bookkeeping is exercised without a device. Native contexts remain
// in provider storage. Failed prepare must not call prepared; failed encode must
// not call encoded. A successful discarded list must invalidate vendor history.
struct ViewState {
    View key = 0;
    Settings settings{};
    Size render{};
    bool pending = false, reset = true, hasFrame = false;
    std::uint64_t lastFrame = 0, historyFrames = 0;
    bool accepts(std::uint64_t serial) const {
        return key && !pending && (!hasFrame || serial > lastFrame);
    }
    void prepared(View view, const Settings& next, Size size) {
        *this = {}; key = view; settings = next; render = size;
    }
    bool encoded(std::uint64_t serial) {
        if (!accepts(serial)) return false;
        if (hasFrame && serial - lastFrame != 1) reset = true;
        lastFrame = serial; hasFrame = true; pending = true; return true;
    }
    bool submitted() {
        if (!pending) return false;
        historyFrames = reset ? 1 : historyFrames + 1;
        pending = false; reset = false; return true;
    }
    bool discarded() {
        if (!pending) return false;
        pending = false; reset = true; historyFrames = 0; return true;
    }
};

template <std::size_t Count = 4> struct Views {
    std::array<ViewState, Count> slots{};
    ViewState* find(View key) {
        if (key) for (auto& slot : slots) if (slot.key == key) return &slot;
        return nullptr;
    }
    ViewState* candidate(View key, std::size_t limit = Count) {
        if (!key) return nullptr;
        if (auto* existing = find(key)) return existing;
        for (std::size_t i = 0; i < std::min(limit, Count); ++i)
            if (!slots[i].key) return &slots[i];
        return nullptr;
    }
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor::logic
