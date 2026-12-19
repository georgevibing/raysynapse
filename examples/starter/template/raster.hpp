#pragma once
#include "host/game.hpp"

#include <engine/device/pipeline.hpp>

namespace raster {
// Set true to reserve both profiles at startup and switch with Enter.
inline constexpr bool switchQuality = false;
inline constexpr engine::gpu::RasterProfile performance{1, 512}, fine{4, 2048};

// What each host::Preset asks of the renderer: low, medium, high. Tune them for your game.
// host::preset is the one in use.
// The host also limits pixel count. See host/web/support.js and host/resolution.hpp.
struct Level {
    unsigned shadowMap; // Pixels along a side.
    float bloom;        // Glow around bright things. Zero skips the pass.
    bool autoExposure;  // Meter the view and adapt like an eye. Off uses Lighting::exposure.
};
inline constexpr Level levels[]{{512, 0, false}, {1024, .15f, true}, {2048, .15f, true}};
inline const Level& level() {
    return levels[unsigned(host::preset)];
}

inline engine::gpu::Quality quality(const engine::materials::Environment& sky) {
    engine::gpu::Quality q{.shadowResolution = level().shadowMap, .photometric = true, .environment = &sky};
    // Automatic exposure and HDR output. See docs/exposure.md. Low has no automatic exposure but
    // keeps the pass so key 5 can turn on HDR. It builds the output pipelines and zeroes two small
    // buffers at startup: about 8 ms of a 320 ms start on the RTX 4090 test machine.
    q.outputPass = true;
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
