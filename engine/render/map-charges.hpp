// SPDX-License-Identifier: MIT
#pragma once

#include "scene.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>

namespace engine::render::map_detail {
inline constexpr std::uint64_t limit = 96ull * 1024 * 1024;

// Common admission check for live material maps on both devices. Charge
// padded rows and mip placements, rounding each distinct image separately.
inline std::uint64_t charge(const Texture& t) {
    if (!isKnownFormat(t.format))
        throw std::invalid_argument("Unsupported replacement texture format " + formatName(t.format));
    const bool block = isBlockFormat(t.format);
    if (!t.width || !t.height || t.width > 16384 || t.height > 16384 || !t.levels ||
        t.levels > static_cast<unsigned>(std::bit_width((std::max)(t.width, t.height))) ||
        (block && (t.width % 4 || t.height % 4)))
        throw std::invalid_argument("Invalid replacement texture");
    std::uint64_t expected = 0, padded = 0;
    const unsigned edge = blockEdge(t.format);
    const unsigned size = blockBytes(t.format);
    for (unsigned i = 0; i < t.levels; ++i) {
        std::uint64_t pitch = ((std::max)(1u, t.width >> i) + edge - 1) / edge * size;
        std::uint64_t rows = ((std::max)(1u, t.height >> i) + edge - 1) / edge;
        expected += pitch * rows;
        padded = ((padded + 511) / 512) * 512 + ((pitch + 255) / 256) * 256 * rows;
    }
    if (expected != t.bytes.size())
        throw std::invalid_argument("Invalid replacement mip bytes");
    // Charge at least a committed 64 KiB resource, even for one texel.
    return ((padded + 65535) / 65536) * 65536;
}
} // namespace engine::render::map_detail
