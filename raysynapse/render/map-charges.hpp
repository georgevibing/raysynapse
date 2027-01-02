// SPDX-License-Identifier: MIT
#pragma once

#include "scene.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace raysynapse::render::map_detail {
// Throws unless a GPU can hold a texture of this size. `name`: of the texture, or empty.
inline void validateSize(std::uint32_t width, std::uint32_t height, std::uint32_t levels, Format format, const std::string& name = {}) {
    const auto texture = "The texture " + (name.empty() ? std::string("of a material map") : name);
    if (!isKnownFormat(format))
        throw std::invalid_argument(texture + " has the unsupported format " + formatName(format));
    const bool block = isBlockFormat(format);
    const auto most = (std::max)(1u, static_cast<unsigned>(std::bit_width((std::max)(width, height))));
    if (!width || !height || width > 16384 || height > 16384 || !levels || levels > most || (block && (width % 4 || height % 4)))
        throw std::invalid_argument(texture + " is " + std::to_string(width) + " x " + std::to_string(height) + " with " +
                                    std::to_string(levels) + " mip levels. Each side must be 1 to 16384" +
                                    (block ? " and a multiple of 4" : "") + ", with 1 to " + std::to_string(most) + " levels");
}

// Padded size in GPU memory of a texture that is uploaded in the format `target`.
inline std::uint64_t chargeForFormat(std::uint32_t width, std::uint32_t height, std::uint32_t levels, Format target) {
    validateSize(width, height, levels, target);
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

// Validates a material map before an upload and returns its padded size in GPU memory: padded rows and mip placements, with
// each image rounded up separately.
inline std::uint64_t charge(const Texture& t) {
    if (t.source)
        throw std::invalid_argument("The texture " + t.name + " still reads its pixels from a file. Load them before it replaces a material map");
    validateSize(t.width, t.height, t.levels, t.format, t.name);
    const std::uint64_t expected = textureByteSize(t.format, t.width, t.height, t.levels);
    if (expected != t.bytes.size())
        throw std::invalid_argument("The texture " + t.name + " has " + std::to_string(t.bytes.size()) + " bytes. Its size, format and " +
                                    std::to_string(t.levels) + " mip levels need " + std::to_string(expected));
    return chargeForFormat(t.width, t.height, t.levels, t.format);
}

// Charge the resolved GPU footprint (accounting for UASTC transcode to BC7/ASTC/RGBA8).
inline std::uint64_t charge(const Texture& t, CompressionSupport support) {
    (void)charge(t);
    return chargeForFormat(t.width, t.height, t.levels, selectTextureFormat(t.format, support));
}
} // namespace raysynapse::render::map_detail
