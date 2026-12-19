// SPDX-License-Identifier: MIT
#pragma once

#include "scene.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>

namespace engine::render::map_detail {
inline constexpr std::uint64_t limit = 96ull * 1024 * 1024;

// Compute the padded GPU resource charge for a validated texture uploaded in `target` format.
inline std::uint64_t chargeForFormat(std::uint32_t width, std::uint32_t height, std::uint32_t levels, Format target) {
    if (!isKnownFormat(target))
        throw std::invalid_argument("Unsupported replacement texture format " + formatName(target));
    const bool block = isBlockFormat(target);
    if (!width || !height || width > 16384 || height > 16384 || !levels ||
        levels > static_cast<unsigned>(std::bit_width((std::max)(width, height))) ||
        (block && (width % 4 || height % 4)))
        throw std::invalid_argument("Invalid replacement texture");
    std::uint64_t padded = 0;
    const unsigned edge = blockEdge(target);
    const unsigned size = blockBytes(target);
    for (unsigned i = 0; i < levels; ++i) {
        std::uint64_t pitch = ((std::max)(1u, width >> i) + edge - 1) / edge * size;
        std::uint64_t rows = ((std::max)(1u, height >> i) + edge - 1) / edge;
        padded = ((padded + 511) / 512) * 512 + ((pitch + 255) / 256) * 256 * rows;
    }
    // Charge at least a committed 64 KiB resource, even for one texel.
    return ((padded + 65535) / 65536) * 65536;
}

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
    const std::uint64_t expected = textureByteSize(t.format, t.width, t.height, t.levels);
    if (expected != t.bytes.size())
        throw std::invalid_argument("Invalid replacement mip bytes");
    return chargeForFormat(t.width, t.height, t.levels, t.format);
}

// Charge the resolved GPU footprint (accounting for UASTC transcode to BC7/ASTC/RGBA8).
inline std::uint64_t charge(const Texture& t, CompressionSupport support) {
    (void)charge(t);
    return chargeForFormat(t.width, t.height, t.levels, selectTextureFormat(t.format, support));
}
} // namespace engine::render::map_detail
