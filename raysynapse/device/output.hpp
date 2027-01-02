#pragma once
// Automatic exposure and HDR display output for gpu::Pipeline. Header-only and
// GPU-free, so the portable tests check the same constants the devices upload.
// See docs/exposure.md and docs/hdr-display.md.
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::gpu {
enum class ExposureMode { manual, automatic };

// Per-frame, per-view metering. Manual keeps Lighting::exposure as the gain.
// Automatic meters the scene luminance on the GPU after the temporal resolve,
// takes the mean log luminance between two percentiles of the pixels that are
// not black, and adapts towards it. Every EV value is EV100 at ISO 100 with the
// reflected-light constant K = 12.5 and the 1.2 lens factor of
// render::photometry::Camera, so the gain is 1 / (1.2 * 2^EV100).
struct Exposure {
    ExposureMode mode = ExposureMode::manual;
    float compensation = 0;              // EV. +1 doubles the gain.
    float minimum = -6, maximum = 18;    // Metered scene EV100 limits, before compensation.
    float brighter = 3;                  // Rate in 1/s when the scene gets brighter. Time constant 1/rate.
    float darker = 1;                    // Rate in 1/s when the scene gets darker.
    float low = .1f, high = .9f;         // Fractions of the metered pixels kept, from dark to bright.
    float seconds = 0;                   // Elapsed time since this view's previous frame. Zero holds.
    bool operator==(const Exposure&) const = default;
};

// What a view metered and used. Readings come back without waiting, from the
// newest frame the GPU has finished, usually two or three frames old.
struct ExposureReading {
    float ev100 = 0;     // Adapted exposure value in use, compensation included.
    float gain = 0;      // 1 / (1.2 * 2^ev100). Multiply scene luminance by it.
    float metered = 0;   // EV100 of the metered scene before limits and compensation.
    std::uint64_t frame = 0; // Count of this view's frames, starting at 1.
};

enum class Hdr {
    off,       // 8-bit sRGB output, the default.
    available, // HDR when the display is in HDR mode, otherwise SDR with a reason.
    always,    // HDR encoding even on an SDR display. For captures and tests.
};

struct Output {
    Hdr hdr = Hdr::off;
    float paperWhite = 203; // Nits for diffuse white and the HUD (ITU-R BT.2408).
    float peak = 0;         // Nits the tone curve rolls off to. Zero uses the display's report, or 1000.
    bool operator==(const Output&) const = default;
};

// What the window actually presents.
struct OutputState {
    bool hdr = false;
    std::string format;     // Surface format and encoding.
    float paperWhite = 0;   // Nits, zero in SDR.
    float peak = 0;         // Nits the curve reaches, zero in SDR.
    float displayPeak = 0;  // Nits the display reported, zero if it reported none.
    std::string reason;     // Why HDR was requested and not used. Empty otherwise.
    // Size in pixels at which the scene is drawn before presentation. In a browser the result of an allocation arrives
    // a frame or two after a resize. Until then, and after a refusal, the scene keeps the earlier size and is scaled. The
    // window is empty when the image for that is refused too.
    unsigned width = 0, height = 0;
    // Why a browser still draws with images of an earlier size or ViewProfile, with shadow pages of an earlier size or
    // with the render targets of an earlier setTargets, or why its window is empty. Empty otherwise.
    std::string imagesReason;
};

namespace detail {
inline constexpr unsigned outputBins = 128;
inline constexpr float meterFloor = -14, meterSpan = 32; // log2 cd/m2 covered by the bins.
inline constexpr float fallbackPeak = 1000;               // Nits when the display reports none.
inline constexpr float scRgbWhite = 80;                   // Nits of scRGB 1.0.

// What one query of the window's display found. The reasons are literals, so
// reporting a failure allocates nothing.
struct DisplayProbe {
    bool hdr = false;
    float peak = 0;          // Nits the display reports, zero if none.
    const char* reason = ""; // Why HDR is not available, or what failed.
    bool failed = false;     // The query itself failed. It says nothing about the display.
};

inline void validateExposure(const Exposure& e) {
    const auto finite = [](float v) { return std::isfinite(v); };
    if (e.mode != ExposureMode::manual && e.mode != ExposureMode::automatic)
        throw std::invalid_argument("Exposure::mode must be manual or automatic");
    if (!finite(e.compensation) || std::abs(e.compensation) > 16)
        throw std::invalid_argument("Exposure::compensation must be finite within +-16 EV");
    if (!finite(e.minimum) || !finite(e.maximum) || e.minimum < -20 || e.maximum > 30 || e.minimum > e.maximum)
        throw std::invalid_argument("Exposure::minimum and maximum must be ordered EV100 values within -20 and 30");
    if (!(e.brighter > 0 && e.brighter <= 1000) || !(e.darker > 0 && e.darker <= 1000))
        throw std::invalid_argument("Exposure::brighter and darker must be rates in (0, 1000] per second");
    if (!(e.low >= 0 && e.high <= 1 && e.high - e.low >= .01f))
        throw std::invalid_argument("Exposure::low and high must keep at least 1% within [0, 1]");
    if (!(e.seconds >= 0 && e.seconds <= 3600))
        throw std::invalid_argument("Exposure::seconds must be within [0, 3600]");
}

inline void validateOutput(const Output& o) {
    if (o.hdr != Hdr::off && o.hdr != Hdr::available && o.hdr != Hdr::always)
        throw std::invalid_argument("Output::hdr must be off, available or always");
    if (!(o.paperWhite >= 80 && o.paperWhite <= 1000))
        throw std::invalid_argument("Output::paperWhite must be 80 to 1000 nits");
    if (!(o.peak == 0 || (o.peak >= o.paperWhite && o.peak <= 10000)))
        throw std::invalid_argument("Output::peak must be zero or from paper white to 10000 nits");
}

// The gain a view uses for an exposure value, and back.
inline double gainOf(double ev100) {
    return std::exp2(-ev100) / 1.2;
}
inline double evOf(double gain) {
    return -std::log2(gain * 1.2);
}

// Constants of the output pass. A change of its size or order also changes these mirrors:
// - shaders/output.slang
// - examples/kit-check/record: `fixedBytes` in format.mjs, `Prefix` in observe.hpp and the table in the kit-check README
// - examples/model-viewer/finish-probe: `frameData` in pyramid/native.cpp and the uniform buffer in pyramid.mjs
// Bits 1 to 31 of frame.w are free for an option without a larger struct. The shader compares the whole word with zero,
// so mask bit 0 there first. `revisit` in d3d12/adaptive-resolve.hpp also compares the whole word, which is correct:
// its program has no options.
struct alignas(16) OutputFrame {
    glm::vec4 exposure; // x pre-exposure gain, y automatic, z cut, w seconds
    glm::vec4 adapt;    // x brighter, y darker, z compensation, w EV100 to start from without votes
    glm::vec4 meter;    // x low, y high, z minimum, w maximum
    glm::vec4 tone;     // Finish: filmic, temperature, contrast, saturation
    glm::vec4 display;  // x HDR, y headroom (peak / paper white), z output scale, w finish active
    glm::uvec4 view;    // x state slot, y width, z height, w bloom pyramid levels (0 without)
    // x this view's frame number, starting at 1, y bloom mix and z sharpening as float bits, w 1 when alpha is a depth
    glm::uvec4 frame;
};
static_assert(sizeof(OutputFrame) == 112);

// CPU side of the output pass for each view slot: slot 0 is the window, 1 + i
// render target i. Chooses the pre-exposure the scene passes store, the scale
// that brings the previous history to it and keeps the newest GPU reading.
//
// The pre-exposure of frame n is the GPU reading of frame n - latency when it has
// arrived, which it has whenever the GPU keeps up. The scene passes then do not
// depend on when a readback lands, so a scripted run draws the same pixels.
struct OutputTrack {
    static constexpr std::uint64_t latency = 3, window = 8;
    struct View {
        float used = 0;                 // Pre-exposure of the previous frame.
        std::uint64_t frames = 0, cut = 0;
        std::uint32_t generation = 0;   // Bumped by forget. A frame that began before it publishes nothing.
        bool hasReading = false;
        ExposureReading latest{};
        std::array<ExposureReading, window> recent{}; // By frame % window.
    };
    std::vector<View> views;
    explicit OutputTrack(std::size_t slots = 17) : views(slots) {}

    // Start a frame of a view: call once for every frame the view draws. A manual view
    // stores the host's Lighting::exposure. An automatic one stores the reading of
    // frame n - latency, or the newest earlier one, taken at or after the last cut.
    float begin(unsigned slot, float host, bool cut, bool automatic) {
        auto& v = views.at(slot);
        ++v.frames;
        if (cut)
            v.cut = v.frames;
        if (!automatic || v.frames <= latency)
            return host;
        const auto want = v.frames - latency;
        if (want < v.cut)
            return host;
        const auto& exact = v.recent[want % window];
        if (exact.frame == want && exact.gain > 0)
            return exact.gain;
        const ExposureReading* best = nullptr;
        for (const auto& r : v.recent)
            if (r.gain > 0 && r.frame >= v.cut && r.frame < want && (!best || r.frame > best->frame))
                best = &r;
        return best ? best->gain : host;
    }
    // Multiply the stored history by this to express it at the new pre-exposure. Call on
    // every frame after begin, so a frame without the output pass keeps the scale current.
    float historyScale(unsigned slot, float pre) {
        auto& v = views.at(slot);
        const float scale = v.used > 0 ? pre / v.used : 1.f;
        v.used = pre;
        return scale;
    }
    // A reading from the GPU, of a frame that was submitted.
    void read(unsigned slot, const ExposureReading& reading) {
        auto& v = views.at(slot);
        if (reading.frame == 0 || reading.frame > v.frames)
            return;
        v.recent[reading.frame % window] = reading;
        if (!v.hasReading || reading.frame > v.latest.frame) {
            v.latest = reading;
            v.hasReading = true;
        }
    }
    [[nodiscard]] std::optional<ExposureReading> latest(unsigned slot) const {
        const auto& v = views.at(slot);
        return v.hasReading ? std::optional(v.latest) : std::nullopt;
    }
    // The slot belongs to another view from now on. The caller discards the readings still in flight.
    void forget(unsigned slot) {
        auto& v = views.at(slot);
        const auto next = v.generation + 1;
        v = {};
        v.generation = next;
    }
};

struct OutputFinish {
    glm::vec4 tone{0, 0, 1, 1};
    bool active = false;
    float bloomMix = 0; // Share of the bloom pyramid in the displayed light, 0 without it.
    float sharpen = 0;
};

// Levels of the bloom pyramid for a view: level 0 is half the view's size and each
// further one halves again, until the short side of the view has been halved to about
// 4 to 8 texels, at most 6 levels. Mirrored in examples/model-viewer/finish-oracle.mjs.
inline unsigned bloomLevels(unsigned width, unsigned height) {
    const unsigned shorter = std::max(1u, std::min(width, height));
    int bits = 0;
    while ((2u << bits) <= shorter)
        ++bits; // floor(log2(shorter))
    return unsigned(std::clamp(bits - 2, 1, 6));
}

// Constants of one view. pre is the pre-exposure the scene passes used.
inline OutputFrame outputFrame(const Exposure& e, OutputFinish finish, float pre, bool cut, unsigned slot,
                               unsigned width, unsigned height, bool hdr, float headroom, float scale,
                               std::uint64_t frame, bool depthInAlpha = false) {
    const bool automatic = e.mode == ExposureMode::automatic;
    return {{pre, automatic ? 1.f : 0.f, cut ? 1.f : 0.f, e.seconds},
            {e.brighter, e.darker, e.compensation, float(evOf(pre))},
            {e.low, e.high, e.minimum, e.maximum},
            finish.tone,
            {hdr ? 1.f : 0.f, hdr ? headroom : 1.f, scale, finish.active ? 1.f : 0.f},
            {slot, width, height, finish.bloomMix > 0 ? bloomLevels(width, height) : 0u},
            {unsigned(frame), std::bit_cast<std::uint32_t>(finish.bloomMix), std::bit_cast<std::uint32_t>(finish.sharpen),
             depthInAlpha ? 1u : 0u}};
}

// Parse the 32 bytes the adapt pass writes per slot.
inline ExposureReading parseReading(const float* state) {
    std::uint32_t frame = 0;
    static_assert(sizeof(frame) == sizeof(float));
    std::memcpy(&frame, state + 4, sizeof(frame));
    return {state[0], state[1], state[2], frame};
}
} // namespace detail
} // namespace raysynapse::gpu
