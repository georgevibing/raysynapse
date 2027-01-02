#pragma once

#include "../render/fx-curves.hpp"
#include "particles.hpp"

namespace raysynapse::device::particles {

// Uniform or structured element for shaders/particle-curve.slang. Upload
// to the host's own material. Keep simulation radius independent.
struct alignas(16) ParticleCurve {
    Vec4 header{};
    std::array<Vec4, 32> keys{};
};
static_assert(sizeof(ParticleCurve) == 528 && offsetof(ParticleCurve, keys) == 16);
static_assert(render::fx::LifetimeCurve::maxKeys == 16);

[[nodiscard]] inline ParticleCurve packParticleCurve(std::span<const render::fx::LifetimeKey> keys) {
    render::fx::LifetimeCurve checked;
    checked.set(keys);
    ParticleCurve packed;
    packed.header[0] = float(keys.size());
    unsigned i = 0;
    for (const auto& key : keys) {
        packed.keys[i++] = {key.time, key.scale, 0, 0};
        const auto& c = key.color;
        packed.keys[i++] = {c.r, c.g, c.b, c.a};
    }
    return packed;
}

} // namespace raysynapse::device::particles
