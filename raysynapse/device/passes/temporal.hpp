// SPDX-License-Identifier: MIT
#pragma once
#include "../hud.hpp"
#include "mixed.hpp"
#include "../output.hpp"
#include "../reflections.hpp"
#include "../upscaling/fsr31.hpp"
#include "../upscaling/plan.hpp"
#include "../upscaling/view.hpp"
#include "visibility.hpp"

namespace raysynapse::gpu {
enum class TemporalHistory;
}

namespace raysynapse::gpu::passes::temporal {

// Both buffers of the window's temporal history where the driver does not report free memory. See detail::GpuMemory for the
// other devices. The render targets have targetBudget of their own.
inline constexpr std::uint64_t windowBudget = std::uint64_t(256) << 20;
using detail::targetBudget;

// Estimated image memory of one target, for devices that do not report it. Each sample has two RGBA16F images and a 32-bit
// depth. The resolve adds two RGBA16F images and one of 8 bits, then come the images of screen reflections. Images that a
// view creates on first use are not included: the copy of the scene behind glass, and the blur of skin, which checks the
// memory when it starts. Finer histories and mirrors share the rest of the budget.
[[nodiscard]] constexpr std::uint64_t targetBytes(const RenderTarget& view, unsigned samples, bool reflections) {
    return std::uint64_t(view.width) * view.height * (samples * (8ull + 8 + 4) + 2 * 8 + 4) +
           (reflections ? detail::reflectionBytes(view.width, view.height) : 0);
}

// Bytes of two buffers when the device rounds each one up to `unit` bytes.
[[nodiscard]] constexpr std::uint64_t pairBytes(std::uint64_t each, std::uint64_t unit = 1) {
    return 2 * ((each + unit - 1) / unit * unit);
}

// Whether a history of this size also stores the finer surface samples.
[[nodiscard]] constexpr bool finer(std::uint64_t each, const RenderTarget& view) {
    return each > std::uint64_t(view.width) * view.height * 8;
}

// Divides the remaining memory among the views of a group. Returns the bytes of
// one history buffer for each view, or zero to keep the stock resolve. Every
// view first gets the small history, and the surplus then buys larger ones.
// Both rounds serve the views in order, so an earlier view has priority. An
// empty view takes nothing. `available` returns the remainder.
[[nodiscard]] std::vector<std::uint64_t> shareTargets(std::span<const RenderTarget> views, std::uint64_t& available,
                                                      TemporalHistory tier, std::uint64_t limit,
                                                      std::uint64_t unit = 1);
// The second round alone. `larger` limits all histories of the group together. No view gets less than it has.
void enlarge(std::span<const RenderTarget> views, std::span<std::uint64_t> shares, std::uint64_t& available,
             TemporalHistory tier, std::uint64_t limit, std::uint64_t unit, std::uint64_t larger = UINT64_MAX);
// Both rounds for a single view.
[[nodiscard]] std::uint64_t historyBytes(const RenderTarget& view, TemporalHistory tier, std::uint64_t limit, std::uint64_t unit,
                                         std::uint64_t available, std::uint64_t larger = UINT64_MAX);

// An optional part of a view, such as its mirror, fits whole or not at all.
[[nodiscard]] constexpr bool take(std::uint64_t& available, std::uint64_t bytes) {
    if (!bytes || bytes > available)
        return false;
    available -= bytes;
    return true;
}

// A frame number, cut and gain belong to a resolved picture. Preparing a
// camera or submitting a scene-only prefix must leave all three unchanged.
class ExposureFrame {
    detail::OutputTrack::View next;
    unsigned slot = UINT32_MAX;

  public:
    float pre = 1, scale = 1;

    float begin(detail::OutputTrack& track, unsigned view, float host, bool cut, bool automatic) {
        auto& current = track.views.at(view);
        next = current;
        pre = track.begin(view, host, cut, automatic);
        scale = track.historyScale(view, pre);
        std::swap(next, current);
        slot = view;
        return pre;
    }
    [[nodiscard]] std::uint64_t frames() const { return next.frames; }
    void submitted(detail::OutputTrack& track) noexcept {
        if (slot < track.views.size() && track.views[slot].generation == next.generation)
            track.views[slot] = next;
        slot = UINT32_MAX;
    }
};

// The low bits of finishBloom.w already describe bloom. The high bits
// select the temporal shader's filter and history format.
struct Feedback {
    bool enhanced, splitCoverage, unchangedSurfaces, accumulate, recoverEdges, resetDetail;

    [[nodiscard]] static constexpr bool recoversEdges(float packed) {
        return packed >= 8 && packed < 12;
    }

    // Only the output-sized thin layer uses this coverage packing.
    template<class Frame>
    [[nodiscard]] static Frame foreground(const Frame& scene, unsigned width, unsigned height, bool split) {
        auto frame = scene;
        frame.finishBloom.w += 4.f;
        frame.reserved[2].z = float(width);
        frame.reserved[2].w = float(height);
        frame.reserved[3].w = split ? -1.f : -2.f;
        frame.spare[0].x = 0;
        return frame;
    }

    void configure(float& bloom, float& weight, glm::vec4& dimensions, unsigned width,
                   unsigned height) const {
        const float mode = accumulate ? 28.f : splitCoverage && unchangedSurfaces ? 20.f : 12.f;
        bloom += enhanced ? mode : recoverEdges ? 8.f : 4.f;
        if (resetDetail)
            weight = 0;
        dimensions.z = float(width);
        dimensions.w = float(height);
    }
};

// Later passes of some views read colour and physical depth at output size.
// Only the stock resolve writes both, so a spatial filter cannot stand in.
// Without jitter or temporal samples it cannot enlarge the scene either.
[[nodiscard]] inline bool stockOnly(upscaling::PlanInput& input) {
    const bool only = input.spatialNeedsDepth || (!input.allowSuperResolution &&
        (input.combinationReason == UpscaleReason::combinationUnsupported || input.requiresNativeSize));
    if (only && (!input.jitterEnabled || !input.temporalSampling))
        input.requiresNativeSize = true;
    return only;
}

// Selects the technique that produces the final image of this view. `prepared` says that the upscaling part of the view
// exists. Only the chosen technique is queried: `vendor` whether the vendor's program draws, `spatial` whether the filter
// is ready.
template<class Vendor, class Spatial>
[[nodiscard]] mixed::Resolve route(UpscaleActive active, bool prepared, bool stock, Vendor&& vendor, Spatial&& spatial) {
    using mixed::Resolve;
    if (!prepared)
        return Resolve::stock;
    switch (active) {
    case UpscaleActive::fsr31: return Resolve::upscale;
    case UpscaleActive::dlss:
    case UpscaleActive::fsr4:
    case UpscaleActive::fsr31Runtime: return vendor() ? Resolve::upscale : Resolve::stock;
    case UpscaleActive::single: return !stock && spatial() ? Resolve::spatial : Resolve::stock;
    default: return Resolve::stock;
    }
}

// What a view needs from a backend to change its technique. A backend allocates, binds, waits and counts bytes.
// UpscalePolicy below makes all decisions.
class UpscaleHost {
  public:
    // `preparing`: work continues in the background, and the view may draw with something else. `hold`: wait for submitted
    // work. Drawing another image would use the same resources again and extend the wait, so the view keeps its last one.
    struct Answer {
        enum class State { ready, preparing, hold, refused } state = State::ready;
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;
        bool passing = false; // Applies to this image only and is not stored.
    };
    // Capabilities of this build and device.
    struct Offer {
        UpscaleFormatTier tier = UpscaleFormatTier::none;
        upscaling::Limits limits{};
        bool linked = true; // Built-in super resolution is part of this build.
        UpscaleReason temporal = UpscaleReason::none; // Why the view cannot have a finer history.
        TemporalHistory history{}; // From the view profile, like `restores`.
        bool restores = false;     // `off` uses a finer history too.
        std::uint64_t historyLimit = 0, unit = 1; // Maximum size of one buffer, and the allocation granularity, in bytes.
    };
    struct Memory {
        std::uint64_t live = 0; // Of all views: stock images, finer histories, parts and pending releases.
        std::uint64_t own = 0;  // The share of this view.
        std::uint64_t released = 0; // The part of `own` that is released before its replacement is created.
        std::uint64_t stock = 0;    // The stock images in `released`. The rest of it is optional.
    };
    // What the view can draw with at present.
    struct Live {
        bool pictures = false, fields = false; // Both stock images, and the finer history beside them.
        bool unmade = false;                   // The finer history of `off` is created on first use.
        bool filter = false;                   // Spatial upscaling.
        upscaling::Extent upscaled{};          // Scene size of a complete set of super resolution images, with their programs.
        bool partPending = false, filterPending = false, cameraPending = false, restoring = false;
        bool busy = false; // Submitted work still uses resources that a new history replaces.
        std::optional<std::uint64_t> share{}; // Bytes of one buffer, if a group of views already divided its memory.
    };
    struct Wanted {
        bool pictures = false;
        std::uint64_t field = 0; // Bytes of one buffer of the finer history. Zero for none.
    };

    virtual ~UpscaleHost() = default;
    // Forgets all refusals, keeps the working bindings and drops those that failed. `failed`: built-in super resolution was
    // refused.
    virtual void edited(bool failed) = 0;
    // Creates the upscaling part of this view if it does not exist.
    [[nodiscard]] virtual Offer open() = 0;
    // A vendor integration replaces the entries that are marked as unavailable.
    virtual void vendors(UpscaleSupport&, bool /*edited*/, bool /*fresh*/) {}
    // Binds replaced scene images and refuses what failed in the background. Returns true when the images are new.
    [[nodiscard]] virtual bool refresh(bool off) = 0;
    [[nodiscard]] virtual Memory memory() = 0;
    [[nodiscard]] virtual std::optional<detail::GpuMemory> card() = 0; // Empty if the driver does not report its memory.
    // Super resolution at the sizes of the choice. A vendor may return different sizes.
    [[nodiscard]] virtual Answer attempt(upscaling::Choice&, const upscaling::PlanInput&) = 0;
    // Called once for each view without an attempt, so that programs can compile in advance.
    virtual void background(bool /*off*/, std::uint64_t /*available*/) {}
    [[nodiscard]] virtual Live live() = 0;
    [[nodiscard]] virtual std::uint64_t pictureBytes() = 0; // Of both stock pictures, when they are missing.
    [[nodiscard]] virtual Answer accept() { return {}; } // For a history that is being created in the background.
    [[nodiscard]] virtual Answer restore(const Wanted&) = 0;
    [[nodiscard]] virtual Answer filter(const upscaling::Choice&) { return {}; }
    virtual void release() = 0; // Super resolution images. Spatial bindings and programs stay.
    virtual void settled(const upscaling::Choice&) {}
    [[nodiscard]] virtual std::uint64_t bytes() = 0; // Allocated bytes of this view, as reported to the application.
};

// Chooses the technique of one view: what is offered, how long a refusal lasts, which memory counts, the order of attempts,
// the fallback and the reported state.
class UpscalePolicy {
    struct Refusal {
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;
        explicit operator bool() const noexcept { return reason != UpscaleReason::none; }
    };
    std::optional<Upscale> request;
    unsigned edits = 0; // The last seen value of upscaling::View::edits.
    upscaling::Extent size{};
    bool snapshot = false, stock = false, gone = false, bare = false, restores = false;
    TemporalHistory tier{}; // From the view profile that this view last saw, like `restores`.
    UpscaleSupport support{};
    std::array<Refusal, 3> refused{}; // DLSS, the AMD runtime and built-in FSR, as in PlanInput::refused.
    Refusal history, enlarging; // The stock history and spatial upscaling.
    UpscaleHost::Wanted asked{};
    visibility::MemoryWait wait;

    using Answer = UpscaleHost::Answer;
    [[nodiscard]] bool anyRefused() const noexcept;
    void forget() noexcept;
    void rest(Answer&);
    void publish(UpscaleSupport&) const;
    [[nodiscard]] Answer restore(UpscaleHost&, const UpscaleHost::Offer&, std::optional<detail::GpuMemory> card,
                                 bool fields, bool needed);

  public:
    // Without photometric lighting no technique applies and nothing is prepared.
    [[nodiscard]] static upscaling::Choice plain(upscaling::PlanInput, UpscaleState&);
    // Call once per view, before its scene sets a viewport.
    [[nodiscard]] upscaling::Choice prepare(upscaling::PlanInput, upscaling::View&, UpscaleHost&);

    // An offered technique failed. It is tried again only after an edit, another size or another kind of image.
    void refuse(unsigned technique, UpscaleReason, std::string detail);
    void refuseAll(UpscaleReason, const std::string& detail); // For a program that all techniques share.
    [[nodiscard]] bool refuses(unsigned technique) const { return bool(refused.at(technique)); }
    // The program behind a vendor's technique, known after its first use.
    void provided(unsigned technique, UpscaleActive, std::string version);
    // Super resolution took the memory of the finer history. `off` creates it again.
    void gaveUp() noexcept { gone = true; }
    [[nodiscard]] bool missesHistory() const noexcept { return gone; }
    [[nodiscard]] bool stockOnly() const noexcept { return stock; } // For route().

    // Memory for super resolution: its share of what the driver reports, or what the fixed budgets leave. At least what this
    // view releases first, so a view keeps what it already has.
    [[nodiscard]] static std::uint64_t replacementRoom(const UpscaleHost::Memory&, std::optional<detail::GpuMemory>);
    // Memory for the stock images and their history, beside everything that stays. The finer history takes its share of it.
    [[nodiscard]] static std::uint64_t historyRoom(const UpscaleHost::Memory&, const std::optional<detail::GpuMemory>&);
};

// A change of the scene sample count, from four to one for upscaling, or of the render targets in WebGPU. It needs new
// images, which a device can refuse. The last image then stays until the application requests something else.
class SampleSwitch {
  public:
    struct Wanted {
        upscaling::Extent size{};
        unsigned edits = 0;                  // upscaling::View::edits. Off and on again counts as a change.
        unsigned targets = 0, profiles = 0;  // Number of changes of the render targets and of the view profile.
        bool operator==(const Wanted&) const = default;
    };

  private:
    Wanted wanted{};
    UpscaleReason reason = UpscaleReason::none;
    std::string detail;
    bool refused = false;

  public:
    // Call before every attempt. Returns true when the request has changed, which clears an earlier refusal.
    bool ask(const Wanted&);
    // A refusal is permanent for this request. Another attempt would cost a wait or an allocation in every frame.
    [[nodiscard]] bool rests() const noexcept { return refused; }
    // No attempt was made. The next frame checks again.
    void hold(UpscaleReason, std::string_view);
    void refuse(UpscaleReason, std::string);
    void done() noexcept;
    void report(UpscaleState&) const;
    // Call for every view while the images are pending or refused. The images of a view are unchanged, so it keeps its
    // history.
    void wait(upscaling::View&) const;
};

struct Sample {
    std::array<float, 2> jitter{};
    double seconds = 0;
    float gain = 1;

    static Sample from(glm::vec2 uv, unsigned width, unsigned height, double time, float exposure) {
        return {{uv.x * float(width), uv.y * float(height)}, time, exposure};
    }
    [[nodiscard]] double elapsed(double now) const { return std::clamp(now - seconds, 0., 1.); }
};

// Scene motion already cancels projection jitter in current-to-previous
// top-left UV. The renderer's clip planes may be reversed.
inline upscaling::fsr31::Constants camera(const Sample& current, const Sample& previous, glm::vec2 clip,
                                          glm::vec2 half, unsigned phases, bool reversed, bool reset) {
    if (reversed)
        std::swap(clip.x, clip.y);
    const float q = clip.y / (clip.x - clip.y);
    upscaling::fsr31::Constants c;
    c.deviceToViewDepth = {-q, q * clip.x, half.x, half.y};
    c.tanHalfFov = half.x;
    c.jitter = current.jitter;
    c.previousJitter = previous.jitter;
    c.jitterPhaseCount = float(phases);
    c.deltaTime = float(previous.elapsed(current.seconds));
    c.deltaPreExposure = current.gain / previous.gain;
    c.invertedDepth = reversed;
    c.reset = reset;
    return c;
}

} // namespace raysynapse::gpu::passes::temporal
