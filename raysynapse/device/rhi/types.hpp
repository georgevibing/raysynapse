// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <limits>
#include <stdexcept>

namespace raysynapse::gpu::rhi {

struct Domain {
    std::uint64_t device = 0, epoch = 0;
    bool operator==(const Domain&) const = default;
};

struct Identity {
    Domain domain;
    std::uint32_t slot = 0, generation = 0;
    bool operator==(const Identity&) const = default;
};

template<class Tag>
struct Handle {
    Identity id;
    bool operator==(const Handle&) const = default;
};

using Buffer = Handle<struct BufferTag>;
using Image = Handle<struct ImageTag>;
using View = Handle<struct ViewTag>;
using Graphics = Handle<struct GraphicsTag>;

struct ByteRange {
    std::uint64_t offset = 0, size = 0;
    [[nodiscard]] constexpr bool fits(std::uint64_t bytes) const {
        return size && offset <= bytes && size <= bytes - offset;
    }
    bool operator==(const ByteRange&) const = default;
};

// Buffer transfers use byte offsets on both sides. A queue write can use
// the same destination range even when the API owns the staging allocation.
struct CopyRegion {
    std::uint64_t source, destination, bytes;
    [[nodiscard]] constexpr bool fits(std::uint64_t upload, std::uint64_t capacity) const {
        return !((source | destination | bytes) & 3) && ByteRange{source, bytes}.fits(upload) &&
               ByteRange{destination, bytes}.fits(capacity);
    }
    bool operator==(const CopyRegion&) const = default;
};

enum class Aspect : std::uint8_t { color = 1, depth = 2, stencil = 4 };

struct ImageRange {
    std::uint32_t firstMip = 0, mipCount = 1, firstLayer = 0, layerCount = 1;
    Aspect aspects = Aspect::color;
    bool operator==(const ImageRange&) const = default;
};

struct Extent {
    std::uint32_t width = 0, height = 0;
    bool operator==(const Extent&) const = default;
};

// Enabled device limits, including the actual render-target format. Never infer
// these from an OS name or a requested adapter.
struct Limits {
    std::uint64_t maxBufferBytes = 0;
    std::uint32_t maxTexture2D = 0;
    std::uint32_t rgba8Samples = 0; // Bit n represents sample count n (1, 2, 4, ...).
    bool rgba8CopySource = false;
};

struct Footprint {
    std::uint32_t rowBytes, rowPitch;
    std::uint64_t size;
};

[[nodiscard]] inline Footprint rgba8Footprint(Extent extent, const Limits& limits, std::uint32_t alignment) {
    if (!extent.width || !extent.height || extent.width > limits.maxTexture2D ||
        extent.height > limits.maxTexture2D)
        throw std::invalid_argument("Invalid 2D target extent");
    if (!(limits.rgba8Samples & 1u) || !limits.rgba8CopySource)
        throw std::invalid_argument("The device cannot copy a single-sample RGBA8 target");
    if (!alignment || (alignment & (alignment - 1)))
        throw std::invalid_argument("Row alignment must be a power of two");
    const auto row = std::uint64_t{4} * extent.width;
    const auto pitch = (row + alignment - 1) & ~std::uint64_t{alignment - 1};
    if (pitch > std::numeric_limits<std::uint32_t>::max() || pitch > limits.maxBufferBytes / extent.height)
        throw std::length_error("RGBA8 readback exceeds the device's buffer or row limit");
    return {static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(pitch), pitch * extent.height};
}

} // namespace raysynapse::gpu::rhi
