// SPDX-License-Identifier: MIT
#pragma once
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <string_view>

namespace engine::gpu::detail {
// Boolean features and non-default modes. Value ranges, scene lifetimes and
// caller-owned data are validated separately. No adapter or allocation needed.
enum class Option : unsigned {
#define RS_OPTION(owner, field, active, use) owner##_##field,
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
    count
};
inline constexpr std::string_view optionNames[]{
#define RS_OPTION(owner, field, active, use) #owner "::" #field,
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
};
struct Conflict {
    Option a, b;
};
inline constexpr Conflict conflicts[]{
#define RS_OPTION(owner, field, active, use)
#define RS_CONFLICT(a, b) {Option::a, Option::b},
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
};

struct RasterOptions {
    bool active[unsigned(Option::count)]{};
    void validate() const {
        for (auto [a, b] : conflicts) {
            if (!(active[unsigned(a)] && active[unsigned(b)]))
                continue;
            std::string message = std::string(optionNames[unsigned(a)]) + " cannot be combined with " +
                                  std::string(optionNames[unsigned(b)]) + ". ";
            if (a == Option::Pipeline_setTerrainLayers)
                message += "Remove terrain_layers from Quality::shaders or disable the other option.";
            else if (a == Option::Quality_pageFilter || b == Option::Quality_pageFilter)
                message += "Replace PageFilter::compact or PageFilter::hard with PageFilter::soft.";
            else
                message += "Choose one setting and turn one of them off.";
            throw std::invalid_argument(message);
        }
    }
};

inline RasterOptions rasterOptions(const Quality& q, const Effects& fx = {}) {
    return {{
#define RS_OPTION(owner, field, active, use) bool(active),
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
    }};
}

// Resolve before creating the device. An explicitly sized pool is never enlarged.
inline void resolveCascades(Quality& q) {
    if (!q.sunCascades && q.sunDistance == 0)
        return;
    if (q.sunCascades < 1 || q.sunCascades > 4 || !(std::isfinite(q.sunDistance) && q.sunDistance > 0))
        throw std::invalid_argument("Quality::sunCascades and Quality::sunDistance need 1..4 cascades and positive metres, or both zero");
    if (q.shadowPages && q.shadowPages < q.sunCascades)
        throw std::invalid_argument("Increase Quality::shadowPages to cover Quality::sunCascades or leave the pool size zero");
    if (!q.shadowPages)
        q.shadowPages = q.sunCascades;
}
} // namespace engine::gpu::detail
