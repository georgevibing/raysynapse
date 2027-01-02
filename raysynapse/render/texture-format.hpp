// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>
#include <string_view>

namespace raysynapse::render {
// Must match FORMAT in raysynapse/assets/textures.mjs and raysynapse/assets/pack.mjs.
// Values 0..4 preserve SCENE001 compatibility for packs written before compressed
// cross-platform texture support. Values 5..10 are 4x4 16-byte block formats.
enum class Format : std::uint32_t {
    rgba8 = 0,
    srgb8 = 1,
    rgba16f = 2,
    bc7 = 3,
    bc7srgb = 4,
    astc4x4 = 5,
    astc4x4srgb = 6,
    etc2 = 7,
    etc2srgb = 8,
    uastc = 9,
    uastcsrgb = 10,
};

[[nodiscard]] constexpr bool isKnownFormat(Format format) noexcept {
    return static_cast<std::uint32_t>(format) <= static_cast<std::uint32_t>(Format::uastcsrgb);
}

[[nodiscard]] constexpr bool isSrgbFormat(Format format) noexcept {
    switch (format) {
    case Format::srgb8:
    case Format::bc7srgb:
    case Format::astc4x4srgb:
    case Format::etc2srgb:
    case Format::uastcsrgb:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] constexpr bool isBlockFormat(Format format) noexcept {
    switch (format) {
    case Format::bc7:
    case Format::bc7srgb:
    case Format::astc4x4:
    case Format::astc4x4srgb:
    case Format::etc2:
    case Format::etc2srgb:
    case Format::uastc:
    case Format::uastcsrgb:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] constexpr bool isUniversalFormat(Format format) noexcept {
    return format == Format::uastc || format == Format::uastcsrgb;
}

[[nodiscard]] inline std::string formatName(Format format) {
    switch (format) {
    case Format::rgba8:
        return "rgba8";
    case Format::srgb8:
        return "srgb8";
    case Format::rgba16f:
        return "rgba16f";
    case Format::bc7:
        return "bc7";
    case Format::bc7srgb:
        return "bc7srgb";
    case Format::astc4x4:
        return "astc4x4";
    case Format::astc4x4srgb:
        return "astc4x4srgb";
    case Format::etc2:
        return "etc2";
    case Format::etc2srgb:
        return "etc2srgb";
    case Format::uastc:
        return "uastc";
    case Format::uastcsrgb:
        return "uastcsrgb";
    }
    return "unknown(" + std::to_string(static_cast<std::uint32_t>(format)) + ")";
}

[[nodiscard]] constexpr std::uint32_t blockEdge(Format format) noexcept {
    return isBlockFormat(format) ? 4u : 1u;
}

[[nodiscard]] constexpr std::uint32_t blockBytes(Format format) noexcept {
    if (isBlockFormat(format))
        return 16u;
    return format == Format::rgba16f ? 8u : 4u;
}

[[nodiscard]] constexpr std::uint64_t mipByteSize(Format format, std::uint32_t width, std::uint32_t height) noexcept {
    const std::uint64_t edge = blockEdge(format);
    const std::uint64_t bytes = blockBytes(format);
    return ((width + edge - 1) / edge) * ((height + edge - 1) / edge) * bytes;
}

[[nodiscard]] constexpr std::uint64_t textureByteSize(Format format, std::uint32_t width, std::uint32_t height,
                                                      std::uint32_t levels) noexcept {
    std::uint64_t total = 0;
    for (std::uint32_t mip = 0; mip < levels; ++mip) {
        const std::uint32_t w = (std::max)(width >> mip, 1u);
        const std::uint32_t h = (std::max)(height >> mip, 1u);
        total += mipByteSize(format, w, h);
    }
    return total;
}

// Device compressed texture capability set reported by D3D12 or WebGPU.
// Both D3D12 (BC7_UNORM_SRGB) and WebGPU (texture-compression-{bc,astc,etc2})
// guarantee sRGB format variants whenever the corresponding base feature is enabled.
struct CompressionSupport {
    bool bc = false;
    bool astc = false;
    bool etc2 = false;
    bool forceUncompressed = false;
    bool operator==(const CompressionSupport&) const = default;
};

// Preferred target format family for UASTC universal textures.
// Priority matches three.js KTX2Loader and Filament for UASTC:
// ASTC 4x4 (lossless UASTC subset) > BC7 > uncompressed RGBA8.
// Devices exposing only ETC2 (neither ASTC nor BC) fall back to uncompressed RGBA8
// for universal UASTC textures because 4 bpp shared-luminance ETC2 RGBA8 misses the
// quality bar on mipmaps (mips 1+ drop to 15-37 dB colour and 1-14 deg normal error).
// Pre-authored native Format::etc2/etc2srgb textures still upload natively on ETC2 devices.
[[nodiscard]] constexpr Format selectCompressionFormat(CompressionSupport support, bool srgb = false) noexcept {
    if (support.forceUncompressed)
        return srgb ? Format::srgb8 : Format::rgba8;
    if (support.astc)
        return srgb ? Format::astc4x4srgb : Format::astc4x4;
    if (support.bc)
        return srgb ? Format::bc7srgb : Format::bc7;
    return srgb ? Format::srgb8 : Format::rgba8;
}

[[nodiscard]] constexpr Format selectTextureFormat(Format source, CompressionSupport support) noexcept {
    if (!isUniversalFormat(source))
        return source;
    return selectCompressionFormat(support, isSrgbFormat(source));
}

[[nodiscard]] constexpr bool supportsNativeFormat(Format format, CompressionSupport support) noexcept {
    switch (format) {
    case Format::rgba8:
    case Format::srgb8:
    case Format::rgba16f:
        return true;
    case Format::bc7:
    case Format::bc7srgb:
        return support.bc;
    case Format::astc4x4:
    case Format::astc4x4srgb:
        return support.astc;
    case Format::etc2:
    case Format::etc2srgb:
        return support.etc2;
    case Format::uastc:
    case Format::uastcsrgb:
        return false; // Universal formats must be transcoded before GPU upload.
    }
    return false;
}

[[nodiscard]] inline std::string compressionFallbackReason(CompressionSupport support) {
    if (support.forceUncompressed)
        return "forced uncompressed";
    if (support.astc || support.bc)
        return {};
    if (support.etc2)
        return "ETC2 RGBA8 falls below quality bar on mipmaps; using uncompressed RGBA8";
    return "no hardware block compression supported";
}

[[nodiscard]] inline std::string compressionSummary(CompressionSupport support) {
    if (support.forceUncompressed)
        return "rgba8 (forced uncompressed)";
    if (support.astc)
        return "astc4x4";
    if (support.bc)
        return "bc7";
    if (support.etc2)
        return "rgba8 (ETC2 below quality bar; fell back from etc2)";
    return "rgba8 (no hardware compression)";
}

[[nodiscard]] inline std::string formatListFromMask(std::uint32_t mask) {
    if (!mask)
        return "none";
    std::string out;
    for (std::uint32_t i = 0; i <= static_cast<std::uint32_t>(Format::uastcsrgb); ++i) {
        if ((mask & (1u << i)) == 0)
            continue;
        if (!out.empty())
            out += ", ";
        out += formatName(static_cast<Format>(i));
    }
    return out;
}
} // namespace raysynapse::render
