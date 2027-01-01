// SPDX-License-Identifier: MIT
#pragma once

#include "../light-points.hpp"
#include "../open-sky.hpp"
#include "../outline.hpp"
#include "../picture-layers.hpp"
#include "../ray-shadows.hpp"
#include "../upscaling.hpp"
#include <concepts>
#include <optional>
#include <utility>

namespace engine::gpu {
enum class ScatterMode;
}

namespace engine::gpu::passes {

// Report recoverable configuration choices through the device's warning channel.
void warn(const char* message);

// The adapter can finish a prefix without producing a picture. Only a picture
// may replace what the public camera queries describe. Fence ownership remains
// with each accepted native submission, including a prefix.
struct Submission {
    struct Pending {
        enum class Source { surface, camera, dlss, fsrRuntime };
        Source source = Source::surface;
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;

        void report(UpscaleState& state) const {
            if (source == Source::surface)
                return;
            state.preparing = source == Source::camera && reason == UpscaleReason::none;
            state.reason = state.preparing ? UpscaleReason::notPrepared : reason;
            state.detail = detail;
            if (source == Source::camera)
                return;
            auto& available = source == Source::dlss ? state.support.dlss : state.support.fsrRuntime;
            available.available = false;
            available.reason = reason;
            available.detail = detail;
        }
    };

    struct Sky {
        std::uint64_t bytes = 0;
        float age = 0;
        bool waiting = false, cloudy = false;
        std::string fault;

        void publish(OpenSkyState& state, unsigned& recent) const {
            const bool enabled = state.asked != render::SkyTier::off;
            state.bytes = bytes;
            state.lightAge = age;
            state.cloudsComing = enabled && waiting;
            recent = enabled && cloudy ? 60 : recent - (recent > 0);
            if (state.cloudsComing && !fault.empty()) {
                state.cloudsComing = false;
                state.reason = "Clouds cannot run here. " + fault;
            }
        }
    };

    struct Picture {
        // Hardware probes and traced surfaces can override the ordinary
        // diffuse selection. An explicit off value is also a real outcome.
        std::optional<DiffuseTechnique> diffuse;
        std::uint64_t diffuseBytes = 0;
        LightPointState points{};
        bool contact = false;
        unsigned lamps = 0;
        bool outlined = false; // A browser leaves the outlines out while it compiles their programs.
        RayShadowState rays{};
        ScatterMode scatter{};
        PictureLayer layer = PictureLayer::finished;
        std::optional<unsigned> volumeScale;
        std::uint64_t volumeBytes = 0, weatherBytes = 0;
        Sky sky{};

        [[nodiscard]] DiffuseTechnique technique(bool enabled, bool probes) const noexcept {
            if (!enabled)
                return DiffuseTechnique::off;
            return diffuse.value_or(probes ? DiffuseTechnique::probes : DiffuseTechnique::surface);
        }
        [[nodiscard]] OutlineState outlines(const detail::OutlineWork& work, unsigned samples) const noexcept {
            return outlined ? OutlineState{unsigned(work.draws.size()), work.area, samples} : OutlineState{.samples = samples};
        }
    };

    // A material inspection program can finish compiling during this draw.
    // The actual picture is fixed before recording and only the next view
    // may use a program that became available along the way.
    [[nodiscard]] static PictureLayer selectLayer(int requested, bool materialReady) noexcept {
        if (requested > int(PictureLayer::overdraw) && !materialReady)
            return PictureLayer::finished;
        return PictureLayer(requested);
    }

    std::optional<Picture> picture;
    Pending pending{};
    Submission(Pending wait) : pending(std::move(wait)) {}
    Submission(Picture result) : picture(std::move(result)) {}
};

// A view changes nothing that later views read before the device has accepted its commands. The calls below take the
// effects of an adapter by value, pointer or optional, and leave alone what it never made.
namespace handover {
// The number of a submission. It never turns into the number of a view, which some effects take instead.
struct Serial {
    std::uint64_t value;
    template<std::same_as<std::uint64_t> Number>
    constexpr operator Number() const noexcept { return value; }
};
template<class Effect, class Visit>
void visit(Effect& effect, Visit& call) {
    if constexpr (requires { *effect; static_cast<bool>(effect); }) {
        if (effect)
            visit(*effect, call);
    } else
        call(effect);
}
} // namespace handover

// The device has accepted the commands of a view. What the effects prepared for the next one now counts.
template<class... Effects>
void submitted(std::uint64_t serial, Effects&&... effects) {
    auto call = [&](auto& effect) {
        if constexpr (requires { effect.submitted(handover::Serial{serial}); })
            effect.submitted(handover::Serial{serial});
        else
            effect.submitted();
    };
    (handover::visit(effects, call), ...);
}
// The commands never got there. The effects give up what they noted, and the next view records it again.
template<class... Effects>
void lost(Effects&&... effects) {
    auto call = [](auto& effect) { effect.lost(); };
    (handover::visit(effects, call), ...);
}
// A view goes away or gets other images, and no work that reads the old ones is left.
template<class... Effects>
void released(unsigned view, Effects&&... effects) {
    auto call = [&](auto& effect) {
        if constexpr (requires { { effect.ready() } -> std::convertible_to<bool>; })
            if (!effect.ready())
                return;
        effect.release(view);
    };
    (handover::visit(effects, call), ...);
}
} // namespace engine::gpu::passes
