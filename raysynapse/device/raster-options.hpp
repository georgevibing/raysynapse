// SPDX-License-Identifier: MIT
#pragma once
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <string_view>

namespace raysynapse::gpu::detail {
inline RasterOptions rasterOptions(const Quality& q, const Effects& fx = {}) {
    return {{
#define RS_OPTION(owner, field, active, use) bool(active),
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
    }};
}

// Update only the per-draw part of the validated construction settings.
inline RasterOptions frameOptions(RasterOptions selected, const Effects& fx, bool directional) {
#define RS_READ_Quality(field, value)
#define RS_READ_Pipeline(field, value)
#define RS_READ_Effects(field, value) selected[Option::Effects_##field] = bool(value);
#define RS_OPTION(owner, field, value, use) RS_READ_##owner(field, value)
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
#undef RS_READ_Effects
#undef RS_READ_Pipeline
#undef RS_READ_Quality
    selected[Option::Pipeline_setSunCascades] = directional;
    return selected;
}

// Resolve before creating the device. An explicitly sized pool is never enlarged.
inline void resolveCascades(Quality& q) {
    if (!q.sunCascades && q.sunDistance == 0 && q.sunReach == 0)
        return;
    if (q.sunCascades < 1 || q.sunCascades > 4 || !(std::isfinite(q.sunDistance) && q.sunDistance > 0))
        throw std::invalid_argument("Quality::sunCascades and Quality::sunDistance need 1..4 cascades and positive metres, or both zero");
    if (q.sunReach != 0 && !(std::isfinite(q.sunReach) && q.sunReach > q.sunDistance))
        throw std::invalid_argument("Quality::sunReach needs more metres than Quality::sunDistance, or zero");
    const unsigned pages = q.sunCascades + (q.sunReach > 0 ? render::shadows::WIDE_MAPS : 0u);
    if (q.shadowPages && q.shadowPages < pages)
        throw std::invalid_argument("Increase Quality::shadowPages to cover Quality::sunCascades, and two more with "
                                    "Quality::sunReach, or leave the pool size zero");
    if (!q.shadowPages)
        q.shadowPages = pages;
}
} // namespace raysynapse::gpu::detail
