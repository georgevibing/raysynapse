// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>

namespace raysynapse::gpu::d3d12::texture_share {

inline constexpr std::size_t MAX_BUCKET = 4;

struct Key {
    std::uint32_t rawFormat = 0, targetFormat = 0, width = 0, height = 0, levels = 0;
    std::uint64_t bytes = 0, sample0 = 0, sample1 = 0;
    bool operator==(const Key&) const = default;
};
struct KeyHash {
    [[nodiscard]] std::size_t operator()(const Key& k) const noexcept {
        return static_cast<std::size_t>(k.sample0 ^ (k.sample1 * 0x9e3779b97f4a7c15ull));
    }
};
[[nodiscard]] inline constexpr std::uint64_t mix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
// Restrict exact sharing to stable in-memory non-placeholder 2D originals.
// Skip all source-backed textures, streams, external 3D volumes and 1x1 placeholders.
[[nodiscard]] inline bool eligible(const render::Texture& texture, std::size_t index,
                                   std::span<const Volume> volumes) noexcept {
    if (texture.source || texture.finer || texture.bytes.empty() || (texture.width <= 1 && texture.height <= 1))
        return false;
    for (const auto& volume : volumes)
        if (volume.index == index) return false;
    return true;
}
// Deterministic metadata + bounded-sample fingerprint over raw in-memory bytes (<= 1 KiB touched).
[[nodiscard]] inline Key fingerprint(const render::Texture& input, render::Format targetFormat) noexcept {
    const auto bytes = std::span<const std::uint8_t>(input.bytes);
    const auto rawFmt = static_cast<std::uint32_t>(input.format);
    const auto dstFmt = static_cast<std::uint32_t>(targetFormat);
    std::uint64_t h0 = mix64(std::uint64_t(bytes.size()) ^ ((std::uint64_t(input.width) << 32) | input.height));
    std::uint64_t h1 = mix64(((std::uint64_t(input.levels) << 32) | rawFmt) ^ (std::uint64_t(dstFmt) << 48) ^ 0xd6e8feb86659fd93ull);
    const auto feed = [&](const std::uint8_t* ptr, std::size_t count) noexcept {
        std::size_t pos = 0;
        for (std::uint64_t word = 0; pos + 8 <= count; pos += 8) {
            std::memcpy(&word, ptr + pos, 8);
            h0 = mix64(h0 ^ word);
            h1 = mix64((h1 * 0x9e3779b97f4a7c15ull) ^ word);
        }
        if (pos < count) {
            std::uint64_t tail = 0;
            std::memcpy(&tail, ptr + pos, count - pos);
            h0 = mix64(h0 ^ tail ^ std::uint64_t(count));
            h1 = mix64(h1 ^ (tail + 0x517cc1b727220a95ull));
        }
    };
    constexpr std::size_t windows = 16, window = 64;
    if (bytes.size() <= windows * window) {
        if (!bytes.empty()) feed(bytes.data(), bytes.size());
    } else {
        const std::uint64_t span = bytes.size() - window;
        for (std::size_t k = 0; k < windows; ++k)
            feed(bytes.data() + static_cast<std::size_t>((std::uint64_t(k) * span) / (windows - 1)), window);
    }
    return {rawFmt, dstFmt, input.width, input.height, input.levels, bytes.size(), h0, h1};
}
// Exact raw in-memory equality (same raw format, extents, mip count and every byte).
[[nodiscard]] inline bool exactEqual(const render::Texture& a, const render::Texture& b) noexcept {
    return !a.source && !b.source && !a.finer && !b.finer &&
           a.format == b.format && a.width == b.width && a.height == b.height && a.levels == b.levels &&
           !a.bytes.empty() && a.bytes.size() == b.bytes.size() &&
           std::memcmp(a.bytes.data(), b.bytes.data(), a.bytes.size()) == 0;
}
// Aliases are direct ComPtr<ID3D12Resource> copies (no QI tear-offs), so pointer identity is exact.
[[nodiscard]] inline bool stillShared(std::span<const Resource> images, std::size_t slot) noexcept {
    if (slot >= images.size()) return false;
    const auto* const target = images[slot].Get();
    if (!target) return false;
    for (std::size_t i = 0; i < images.size(); ++i)
        if (i != slot && images[i].Get() == target) return true;
    return false;
}

class Index {
  public:
    [[nodiscard]] std::optional<std::size_t> find(const Key& key, const render::Texture& current,
                                                  std::span<const render::Texture> textures) const noexcept {
        const auto it = buckets_.find(key);
        if (it == buckets_.end()) return std::nullopt;
        for (std::size_t pos = 0; pos < it->second.count; ++pos) {
            const std::size_t candidate = it->second.slots[pos];
            if (candidate < textures.size() && exactEqual(textures[candidate], current))
                return candidate;
        }
        return std::nullopt;
    }
    void remember(const Key& key, std::size_t slot) {
        auto& bucket = buckets_[key];
        if (bucket.count < MAX_BUCKET) bucket.slots[bucket.count++] = slot;
    }

  private:
    struct Bucket {
        std::array<std::size_t, MAX_BUCKET> slots{};
        std::size_t count = 0;
    };
    std::unordered_map<Key, Bucket, KeyHash> buckets_;
};

} // namespace raysynapse::gpu::d3d12::texture_share
