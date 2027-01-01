// SPDX-License-Identifier: MIT
#pragma once

#include "../field.hpp"
#include "../hud.hpp"
#include "../outline.hpp"
#include "../output.hpp"
#include "../rhi/types.hpp"
#include <array>
#include <cmath>
#include <span>
#include <stdexcept>

namespace engine::gpu {
struct Effects;
struct ResolveFrame;
namespace detail {
struct Constants;
}
} // namespace engine::gpu

namespace engine::gpu::passes::output {

inline constexpr unsigned viewSlots = 1 + unsigned(maxTargets); // The window, then each render target.

// A window can change encoding while the same pipeline still renders SDR
// targets. Only window frames count towards automatic display reevaluation.
[[nodiscard]] inline bool checkDisplay(Hdr mode, bool window, unsigned& checks, bool lost = false) noexcept {
    if (lost)
        return mode != Hdr::off;
    return window && mode == Hdr::available && ++checks >= 30;
}

// The names of the two window formats in the report.
struct Formats {
    const char *hdr, *sdr;
};

// What the window presents after a display query. A failed automatic query
// keeps the format in use, and the next check asks again. The surface is not
// ready when it cannot present the HDR format. An automatic request then draws
// SDR and a forced one is refused.
[[nodiscard]] inline OutputState state(const Output& request, const detail::DisplayProbe& found,
                                       const OutputState& current, bool ready, Formats format) {
    const bool automatic = request.hdr == Hdr::available, kept = automatic && found.failed;
    bool high = request.hdr == Hdr::always || (automatic && (kept ? current.hdr : found.hdr));
    const char* reason = automatic && (kept || !found.hdr) ? found.reason : "";
    if (high && !ready) {
        reason = "This surface cannot present FP16 scRGB. Use SDR or capture HDR offscreen";
        if (!automatic)
            throw std::invalid_argument(reason);
        high = false;
    }
    const float reported = kept ? current.displayPeak : found.peak;
    const float peak = request.peak > 0 ? request.peak : reported > 0 ? reported : detail::fallbackPeak;
    return {.hdr = high,
            .format = high ? format.hdr : format.sdr,
            .paperWhite = high ? request.paperWhite : 0,
            .peak = high ? std::max(peak, request.paperWhite) : 0,
            .displayPeak = reported,
            .reason = reason};
}

// Display codes stay unchanged on SDR and the browser canvas. A native
// scRGB surface takes linear light scaled by diffuse white. Never scale alpha.
[[nodiscard]] inline glm::vec4 clearColor(glm::vec4 clear, float white) {
    if (white > 0) {
        for (int c = 0; c < 3; ++c) {
            const float x = std::max(clear[c], 0.f);
            clear[c] = (x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f)) * white;
        }
    }
    return clear;
}

// All three paths borrow the acquired picture until submission. The
// format number remains native. A zero scale denotes encoded output,
// including the extended-range browser canvas.
struct Surface {
    std::uint64_t image;
    rhi::Extent extent;
    std::uint32_t format;
    bool hdr;
    float scale = 0;

    void check(bool window) const {
        if (!image || !extent.width || !extent.height || !format || (hdr && !window) ||
            !std::isfinite(scale) || scale < 0 || (scale && !hdr))
            throw std::invalid_argument("Invalid output surface or display encoding");
    }

    [[nodiscard]] glm::vec4 clear(glm::vec4 color) const {
        check(true);
        return clearColor(color, scale);
    }

    // Keep platform handles in the adapter that opened the pass.
    template<class Frame>
    [[nodiscard]] Frame host(Frame frame) const {
        frame.width = extent.width;
        frame.height = extent.height;
        frame.format = format;
        frame.hdr = hdr;
        frame.white = scale ? scale : 1.f;
        return frame;
    }
};

// Leave a borrowed native render pass balanced even when the host declines
// this frame by throwing. The abandoned encoder must never be submitted.
template<class Draw, class End>
void borrowedPass(Draw&& draw, End&& end) {
    try {
        draw();
    } catch (...) {
        end();
        throw;
    }
    end();
}

[[nodiscard]] constexpr bool foreground(bool thin, bool temporal, bool upscaled) {
    return thin && (temporal || upscaled);
}

// The resolve produces feedback before any foreground colour is added.
// Mapping normally reads a distinct linear picture. A backend can read
// feedback directly only if nothing must be composited into that picture.
class Composition {
  public:
    struct Stages {
        bool foreground, rain, focus, linear, kept = false;
        bool operator==(const Stages&) const = default;

        // Every stage between the resolve and the display step changes the linear picture, so a new one counts here by itself.
        // The thin foreground also draws over a picture that the resolve has mapped.
        [[nodiscard]] constexpr bool needsLinear() const {
            auto rest = *this;
            rest.foreground = rest.linear = rest.kept = false;
            return rest != Stages{};
        }
    };
    const Surface target;

    Composition(Surface output, bool window, std::uint64_t feedback, std::uint64_t intermediate, Stages steps)
        : target(output), order(steps) {
        target.check(window);
        if (order.needsLinear() && !intermediate)
            throw std::invalid_argument("A stage before the display step needs a linear picture of its own. Count it in Mapping::linear");
        if (!feedback || target.image == feedback || target.image == intermediate ||
            feedback == intermediate || bool(intermediate) != (order.linear && !order.kept) ||
            (order.kept && !order.linear) ||
            (order.foreground && order.kept) || (target.hdr && !order.linear))
            throw std::invalid_argument("Missing or overlapping output picture, feedback or linear attachment");
    }

    template<class Scene, class Thin, class Drops, class Focus, class Map>
    void record(Scene&& resolve, Thin&& thin, Drops&& drops, Focus&& blur, Map&& map) const {
        resolve();
        if (order.foreground)
            thin();
        if (order.rain)
            drops();
        if (order.focus)
            blur();
        if (order.linear)
            map();
    }

  private:
    const Stages order;
};

// Only the final resolve reads host parameters. A staged but disabled
// program still needs a bypass block on devices with a fixed resolve PSO.
enum class Resolve { stock, custom, field };

[[nodiscard]] inline Resolve resolve(bool field, bool enabled) {
    if (field && enabled)
        throw std::invalid_argument("Field and custom resolve cannot share the same camera");
    return field ? Resolve::field : enabled ? Resolve::custom : Resolve::stock;
}

[[nodiscard]] detail::Constants resolveFrame(const detail::Constants&, glm::vec3 ambient,
                                              const ResolveFrame&, const FieldFrame&, FieldProgram);

// The caller owns the effects until the view has finished recording. Actual
// frame and resolve layouts are translated in the shared device policy.
struct Mapping {
    const Effects& effects;
    bool hdr, rain, automatic, pyramid, defocused, sharpen;

    Mapping(const Effects&, unsigned slot, bool high, bool drops, bool layers);

    [[nodiscard]] bool linear(bool available, bool revisit = false) const {
        return available && (revisit || rain || automatic || hdr || pyramid || defocused || sharpen);
    }
    // The finish only changes each pixel of the resolved picture by itself, at the gain that the game set, and shows it on
    // an ordinary display. Another program can then do the same work.
    [[nodiscard]] bool plain() const;

    // The state slot is relative to the bound buffer (zero with a per-view slice).
    [[nodiscard]] detail::OutputFrame frame(detail::Constants& camera, float pre, float historyScale,
                                             bool cut, unsigned stateSlot, rhi::Extent view, float headroom,
                                             float scale, std::uint64_t number, bool depthInAlpha = false) const;
};

// A meter invocation covers 2x2 pixels in a 16x16 group.
[[nodiscard]] constexpr rhi::Extent meter(rhi::Extent view) {
    return {(view.width + 31) / 32, (view.height + 31) / 32};
}

// These operations only blend into the displayed colour. They never write
// camera feedback. A host draw is always last and never runs on a target.
class Overlays {
  public:
    const bool outline, debug, hud, last;

    Overlays(unsigned slot, bool mark, bool shapes, bool quads, bool host)
        : outline(mark), debug(shapes), hud(!slot && quads), last(!slot && host) {
        if (slot > maxTargets)
            throw std::invalid_argument("Invalid output view slot");
    }

    template<class Marks, class Shapes, class Quads, class Host>
    void record(Marks&& marks, Shapes&& shapes, Quads&& quads, Host&& host) const {
        if (outline)
            marks();
        if (debug)
            shapes();
        if (hud)
            quads();
        if (last)
            host();
    }
};

// Stencil marks always use the source shape. Material lobes are irrelevant.
template<class Emit>
void marks(const detail::OutlineWork& work, Emit&& emit) {
    for (const auto& run : work.runs)
        if (run.first > work.draws.size() || run.count > work.draws.size() - run.first)
            throw std::invalid_argument("Invalid outline draw range");
    for (const auto& run : work.runs)
        emit(run.outline, std::span(work.draws).subspan(run.first, run.count));
}

} // namespace engine::gpu::passes::output
