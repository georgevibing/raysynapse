#pragma once
#include <engine/device/pipeline.hpp>

namespace raster {
// Set true to reserve both profiles at startup and switch with Enter.
inline constexpr bool switchQuality = false;
inline constexpr engine::gpu::RasterProfile performance{1, 512}, fine{4, 2048};

inline engine::gpu::Quality quality(const engine::materials::Environment& sky) {
    engine::gpu::Quality q{.shadowResolution = 2048, .photometric = true, .environment = &sky};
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
