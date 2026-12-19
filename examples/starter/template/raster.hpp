#pragma once
#include "host/game.hpp"

#include <engine/device/pipeline.hpp>

namespace raster {
// Set true to reserve both profiles at startup and switch with Enter.
inline constexpr bool switchQuality = false;
inline constexpr engine::gpu::RasterProfile performance{1, 512}, fine{4, 2048};

// What each host::Preset asks of the renderer: low, medium, high. Tune them for your game.
// host::preset is the one in use.
// In the browser the page also draws fewer pixels at the lower two. See host/web/host.js.
struct Level {
    unsigned shadowMap; // Pixels along a side.
    float bloom;        // Glow around bright things. Zero skips the pass.
};
inline constexpr Level levels[]{{512, 0}, {1024, .15f}, {2048, .15f}};
inline const Level& level() {
    return levels[unsigned(host::preset)];
}

inline engine::gpu::Quality quality(const engine::materials::Environment& sky) {
    engine::gpu::Quality q{.shadowResolution = level().shadowMap, .photometric = true, .environment = &sky};
    if constexpr (switchQuality) {
        q.sceneSamples = performance.sceneSamples;
        q.shadowResolution = performance.shadowResolution;
        q.alternateRaster = fine;
    }
    return q;
}

inline void toggle(engine::gpu::Pipeline& pipeline) {
    const auto next = pipeline.rasterProfile() == performance ? fine : performance;
    // An unprepared request leaves the current profile active.
    (void)pipeline.selectRaster(next);
}
} // namespace raster
