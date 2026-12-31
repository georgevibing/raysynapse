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

namespace engine::gpu {
enum class TemporalHistory;
}

namespace engine::gpu::passes::temporal {

// All render targets share the first budget. The window keeps its own history.
inline constexpr std::uint64_t targetBudget = std::uint64_t(768) << 20;
inline constexpr std::uint64_t windowBudget = std::uint64_t(256) << 20;


// What the images of one target take where the driver is not asked. Each sample has two RGBA16F images and a 32-bit
// depth. Two RGBA16F pictures of the resolve and one of 8 bits follow, then the images of screen reflections.
// Parts that a view makes once something shows them are not among them: the copy of the scene behind glass and the
// blur of skin. The latter asks for room when it starts. Finer histories and mirrors share what is left of the budget.
[[nodiscard]] constexpr std::uint64_t targetBytes(const RenderTarget& view, unsigned samples, bool reflections) {
    return std::uint64_t(view.width) * view.height * (samples * (8ull + 8 + 4) + 2 * 8 + 4) +
           (reflections ? detail::reflectionBytes(view.width, view.height) : 0);
}
// The room of the budget beside these images. Check the sizes with detail::validateTargets first.
[[nodiscard]] inline std::uint64_t targetRoom(std::span<const RenderTarget> views, unsigned samples, bool reflections) {
    auto room = targetBudget;
    for (const auto& view : views) {
        const auto bytes = targetBytes(view, samples, reflections);
        if (bytes > room)
            throw std::length_error("HDR render targets exceed 768 MiB. Reduce their size, count or samples");
        room -= bytes;
    }
    return room;
}

// What two buffers take when the device rounds each one up to `unit` bytes.
[[nodiscard]] constexpr std::uint64_t pairBytes(std::uint64_t each, std::uint64_t unit = 1) {
    return 2 * ((each + unit - 1) / unit * unit);
}

// Whether a history with this many bytes in each buffer keeps the finer samples of the surfaces too.
[[nodiscard]] constexpr bool finer(std::uint64_t each, const RenderTarget& view) {
    return each > std::uint64_t(view.width) * view.height * 8;
}

// Divides the room left beside the pictures of a group. Returns the bytes of
// one history buffer for each view, or zero to keep the stock resolve. Every
// view first gets the small history. The surplus then buys larger ones. Both
// rounds serve the views in order, so an earlier view never loses to a later
// one. An empty view takes nothing. `available` keeps what is left.
[[nodiscard]] std::vector<std::uint64_t> shareTargets(std::span<const RenderTarget> views, std::uint64_t& available,
                                                      TemporalHistory tier, std::uint64_t limit,
                                                      std::uint64_t unit = 1);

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

    // Only the output-sized thin layer uses this private coverage packing.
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

// Which picture ends this camera. `prepared` says that the view has its upscaling part. Only the chosen
// technique asks that part: `vendor` whether the vendor's program draws, `spatial` whether the filter is ready.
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

// What one view needs from an implementation to change its technique. An implementation allocates, binds, waits
// and counts bytes. UpscalePolicy below makes every decision.
class UpscaleHost {
  public:
    // `preparing` goes on in the background, and the view may draw something else meanwhile. `hold` waits for work
    // that is already submitted. Another picture would use the same images again and move that moment, so the view
    // keeps its last one.
    struct Answer {
        enum class State { ready, preparing, hold, refused } state = State::ready;
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;
        bool passing = false; // Holds for this picture only, so nothing is remembered.
    };
    // What this build and device offer.
    struct Offer {
        UpscaleFormatTier tier = UpscaleFormatTier::none;
        upscaling::Limits limits{};
        bool linked = true; // Built-in super resolution is part of this build.
        UpscaleReason temporal = UpscaleReason::none; // Why the view cannot keep a finer history.
        TemporalHistory history{}; // Of the view profile, as `restores`.
        bool restores = false;     // Off keeps a finer history too.
        std::uint64_t historyLimit = 0, unit = 1; // Bytes of one buffer at most, and the rounding of an allocation.
    };
    struct Memory {
        std::uint64_t live = 0; // Of all views: stock pictures, finer histories, parts and what is still being released.
        std::uint64_t own = 0;  // The share of this view.
        std::uint64_t released = 0; // Of `own`, what goes before its replacement is made.
    };
    // What the view could draw with now.
    struct Live {
        bool pictures = false, fields = false; // Both stock pictures, and the finer history beside them.
        bool unmade = false;                   // The finer history of Off waits for its first use.
        bool filter = false;                   // Spatial enlargement.
        upscaling::Extent upscaled{};          // The scene size of complete super resolution images with their programs.
        bool partPending = false, filterPending = false, cameraPending = false, restoring = false;
        bool busy = false; // Submitted work still uses what a new history replaces.
        std::optional<std::uint64_t> share{}; // Bytes of one buffer, where a group of views divided its memory before.
    };
    struct Wanted {
        bool pictures = false;
        std::uint64_t field = 0; // Bytes of one buffer of the finer history. Zero makes none.
    };

    virtual ~UpscaleHost() = default;
    // Everything refused is forgotten. Keep accepted bindings and drop what failed. `failed`: built-in super
    // resolution was refused.
    virtual void edited(bool failed) = 0;
    // Makes the part of this view where it is missing.
    [[nodiscard]] virtual Offer open() = 0;
    // A vendor's own programs replace the entries that say they are unavailable.
    virtual void vendors(UpscaleSupport&, bool /*edited*/, bool /*fresh*/) {}
    // Binds replaced scene pictures and refuses what failed in the background. True when the pictures are new.
    [[nodiscard]] virtual bool refresh(bool off) = 0;
    [[nodiscard]] virtual Memory memory() = 0;
    [[nodiscard]] virtual std::optional<std::uint64_t> headroom() = 0; // The device can still allocate this much.
    // Super resolution at the sizes of the choice. A vendor may answer with its own.
    [[nodiscard]] virtual Answer attempt(upscaling::Choice&, const upscaling::PlanInput&) = 0;
    // Once for each view that attempts none: programs can compile ahead.
    virtual void background(bool /*off*/, std::uint64_t /*available*/) {}
    [[nodiscard]] virtual Live live() = 0;
    [[nodiscard]] virtual std::uint64_t pictureBytes() = 0; // Of both stock pictures, when they are missing.
    [[nodiscard]] virtual Answer accept() { return {}; } // Of a history that is being made in the background.
    [[nodiscard]] virtual Answer restore(const Wanted&) = 0;
    [[nodiscard]] virtual Answer filter(const upscaling::Choice&) { return {}; }
    virtual void release() = 0; // Super resolution images. Spatial bindings and programs stay.
    virtual void settled(const upscaling::Choice&) {}
    [[nodiscard]] virtual std::uint64_t bytes() = 0; // Live allocations of this view, for the game.
};

// Chooses the technique of one view: what the game is offered, which refusals stand and until when, which memory
// counts, what is tried in which order, what draws instead and what is reported.
class UpscalePolicy {
    struct Refusal {
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;
        explicit operator bool() const noexcept { return reason != UpscaleReason::none; }
    };
    std::optional<Upscale> request;
    unsigned edits = 0; // upscaling::View::edits, as this view last saw them.
    upscaling::Extent size{};
    bool snapshot = false, stock = false, gone = false, bare = false, restores = false;
    TemporalHistory tier{}; // As `restores`, of the view profile that this view last saw.
    UpscaleSupport support{};
    std::array<Refusal, 3> refused{}; // DLSS, AMD's runtime and built-in FSR, as in PlanInput::refused.
    Refusal history, enlarging; // The stock history and spatial enlargement.
    UpscaleHost::Wanted asked{};
    visibility::MemoryWait wait;

    using Answer = UpscaleHost::Answer;
    [[nodiscard]] bool anyRefused() const noexcept;
    void forget() noexcept;
    void rest(Answer&);
    void publish(UpscaleSupport&) const;
    [[nodiscard]] Answer restore(UpscaleHost&, const UpscaleHost::Offer&, std::optional<std::uint64_t> headroom,
                                 bool fields, bool needed);

  public:
    // Without photometric light no technique applies and nothing is prepared.
    [[nodiscard]] static upscaling::Choice plain(upscaling::PlanInput, UpscaleState&);
    // Once for each view, before its scene chooses a viewport.
    [[nodiscard]] upscaling::Choice prepare(upscaling::PlanInput, upscaling::View&, UpscaleHost&);

    // An offered technique failed. Only an edit, another size or another kind of picture asks for it again.
    void refuse(unsigned technique, UpscaleReason, std::string detail);
    void refuseAll(UpscaleReason, const std::string& detail); // A program that all of them share.
    [[nodiscard]] bool refuses(unsigned technique) const { return bool(refused.at(technique)); }
    // The program behind a vendor's technique, known once a view uses it.
    void provided(unsigned technique, UpscaleActive, std::string version);
    // Super resolution took the finer history of this view. Off makes it again.
    void gaveUp() noexcept { gone = true; }
    [[nodiscard]] bool missesHistory() const noexcept { return gone; }
    [[nodiscard]] bool stockOnly() const noexcept { return stock; } // For route().

    // Room for super resolution. What this view gives up first does not count, so its own size alone decides.
    [[nodiscard]] static std::uint64_t replacementRoom(const UpscaleHost::Memory&, std::optional<std::uint64_t> headroom);
    // Room for the stock history, beside all that stays.
    [[nodiscard]] static std::uint64_t historyRoom(const UpscaleHost::Memory&, std::optional<std::uint64_t> headroom);
};

// A change of the scene samples, four to one for upscaling, or of the render targets in a browser. It needs new images, so a
// device can refuse it. The last picture then stays, and only something else that the game asks for is another try.
class SampleSwitch {
  public:
    struct Wanted {
        upscaling::Extent size{};
        unsigned edits = 0;                  // upscaling::View::edits. Off and back again counts.
        unsigned targets = 0, profiles = 0;  // How often other render targets were asked for and the view profile changed.
        bool operator==(const Wanted&) const = default;
    };

  private:
    Wanted wanted{};
    UpscaleReason reason = UpscaleReason::none;
    std::string detail;
    bool refused = false;

  public:
    // Before every try. True when the game asked for something else, so what failed before is dropped.
    bool ask(const Wanted&);
    // The refusal stands. Another try would cost a wait or an allocation in every frame.
    [[nodiscard]] bool rests() const noexcept { return refused; }
    // Nothing was tried. The next frame looks again.
    void hold(UpscaleReason, std::string_view);
    void refuse(UpscaleReason, std::string);
    void done() noexcept;
    void report(UpscaleState&) const;
    // For every view while the images are on their way or refused. None of its own have changed, so it keeps its history.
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

} // namespace engine::gpu::passes::temporal
