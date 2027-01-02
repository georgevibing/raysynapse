// SPDX-License-Identifier: MIT
#pragma once

#include "mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace raysynapse::render {
// Before upload, paint the roughness multiplier of a linear RGBA8 ORM map.
// Supply one coverage byte per base texel, row-major, 0 untouched, 255 replace.
// Filter coverage over each mip's footprint, then blend with that authored
// level. No albedo, normal, occlusion, metallic or alpha writes. Calls layer
// in order. The material's roughness factor still applies at draw time.
inline void applyRoughnessMask(Texture& orm, std::span<const std::uint8_t> coverage, float value) {
    mesh_detail::texture(orm);
    mesh_detail::check(orm.format == Format::rgba8, "Supply a linear RGBA8 ORM texture");
    mesh_detail::check(coverage.size() == std::size_t(orm.width) * orm.height,
                       "Supply one coverage byte per base texel");
    mesh_detail::check(value >= 0 && value <= 1, "Roughness multiplier must be finite and in [0,1]");

    // Snapshot once before any writes. The mask may be a slice of the input.
    const std::vector<std::uint8_t> mask(coverage.begin(), coverage.end());
    // Keep integer coverage until the final division. Normalizing first
    // can move exact half-integer codes below the rounding boundary.
    const auto blend = [target = 255.0 * value](std::uint8_t& g, double sum, double area) {
        g = static_cast<std::uint8_t>(std::lround((g * (area - sum) + target * sum) / area));
    };
    for (std::size_t i = 0; i < mask.size(); ++i)
        if (mask[i])
            blend(orm.bytes[4 * i + 1], mask[i], 255.0);

    // In units of 1/w and 1/h of a base texel, every destination rectangle
    // has exactly width*height units of area, including odd and one-pixel tails.
    std::size_t offset = mask.size() * 4;
    for (unsigned level = 1; level < orm.levels; ++level) {
        const auto w = (std::max)(1u, orm.width >> level), h = (std::max)(1u, orm.height >> level);
        for (unsigned y = 0; y < h; ++y) {
            const unsigned top = y * orm.height, bottom = top + orm.height;
            for (unsigned x = 0; x < w; ++x, offset += 4) {
                const unsigned left = x * orm.width, right = left + orm.width;
                std::uint64_t total = 0;
                for (unsigned j = top / h; j * h < bottom; ++j) {
                    const auto dy = (std::min)(bottom, (j + 1) * h) - (std::max)(top, j * h);
                    for (unsigned i = left / w; i * w < right; ++i) {
                        const auto dx = (std::min)(right, (i + 1) * w) - (std::max)(left, i * w);
                        total += std::uint64_t(mask[j * orm.width + i]) * dx * dy;
                    }
                }
                if (total)
                    blend(orm.bytes[offset + 1], double(total), 255.0 * mask.size());
            }
        }
    }
}
} // namespace raysynapse::render
