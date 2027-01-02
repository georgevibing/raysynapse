// SPDX-License-Identifier: MIT
#pragma once
#include "../reflections.hpp"

namespace raysynapse::gpu::passes::reflection {

using History = detail::ReflectionHistory;

// Only cameras with independently switched history storage report its
// validity and size class. An ordinary temporal reset need not cut a mirror.
struct Source {
    bool valid = true, previous = true;
    bool wasEnlarged = false, enlarged = false;
};

[[nodiscard]] constexpr bool cut(bool effectCut, bool fsr, bool reset, Source live = {}) {
    return effectCut || !live.valid || (fsr && (!live.previous || reset)) || live.wasEnlarged != live.enlarged;
}

// What a view shows of reflections. None if it shows only light or a surface attribute.
template<class Effects>
[[nodiscard]] float strength(const Effects& effects) {
    using Measurement = decltype(effects.measurement);
    return effects.measurement == Measurement::illuminance || effects.finish.inspectsSurface() ? 0.f : effects.reflections;
}

// One attempt, including the disabled path. No persistent state changes
// while recording. A rejected view or scene-only prefix drops this value.
struct Trace {
    bool active = false;
    bool usable = false;
    float strength = 0;
    std::uint32_t index = 0;
    History next{};

    [[nodiscard]] detail::ReflectionConstants constants(const History& previous,
                                                        const render::Perspective& camera, const ScreenReflections& settings,
                                                        glm::uvec2 raster, unsigned levels, bool accumulating,
                                                        bool wet) const {
        auto result = detail::reflectionConstants(previous.source, usable, strength, settings,
                                                  index, {raster, next.source.size});
        result.march.w = float(levels);
        if (wet)
            detail::reflectWet(result);
        result.currentEye = {camera.eye, camera.orthographic() ? 1.f : 0.f};
        result.currentForward = {camera.forward, accumulating ? 1.f : 0.f};
        return result;
    }

    void submitted(History& destination) const noexcept { destination = next; }
};

[[nodiscard]] inline Trace prepare(const History& previous, float strength,
                                   const render::Perspective& camera, float gain, glm::uvec2 output,
                                   bool cut, const detail::Mirror& mirror) {
    Trace attempt;
    attempt.strength = strength;
    attempt.active = strength > 0;
    attempt.usable = attempt.active && previous.source.usable(cut, output);
    attempt.index = cut ? 0u : previous.frame;
    attempt.next.frame = attempt.active ? attempt.index + 1u : previous.frame;
    attempt.next.source.store(camera, gain, output, !attempt.active, mirror);
    return attempt;
}

} // namespace raysynapse::gpu::passes::reflection
