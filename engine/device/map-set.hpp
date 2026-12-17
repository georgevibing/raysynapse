#pragma once
#include "device.hpp"
#include <bit>
#include <unordered_map>

namespace engine::gpu::detail {

// Prepare the entire batch before allocating, encoding or publishing anything.
// Shared CPU texture pointers become one GPU texture per update.
struct MapSet {
    // At most 1,536 distinct resources for tiny maps. The same charge
    // applies to each backend before device-specific validation.
    static constexpr uint64_t limit = 96ull * 1024 * 1024;
    std::vector<const render::Texture*> images;
    std::vector<unsigned> table;
    uint64_t bytes = 0;

    static uint64_t validate(const render::Texture& t) {
        using render::Format;
        const bool block = t.format == Format::bc7 || t.format == Format::bc7srgb;
        if ((!block && t.format != Format::srgb8 && t.format != Format::rgba8 &&
             t.format != Format::rgba16f) ||
            !t.width || !t.height || t.width > 16384 || t.height > 16384 || !t.levels ||
            t.levels > static_cast<unsigned>(std::bit_width(std::max(t.width, t.height))) ||
            (block && (t.width % 4 || t.height % 4)))
            throw std::invalid_argument("Invalid replacement texture");
        uint64_t expected = 0, padded = 0;
        const unsigned edge = block ? 4u : 1u;
        const unsigned size = block ? 16u : t.format == Format::rgba16f ? 8u : 4u;
        for (unsigned i = 0; i < t.levels; ++i) {
            uint64_t pitch = (std::max(1u, t.width >> i) + edge - 1) / edge * size;
            uint64_t rows = (std::max(1u, t.height >> i) + edge - 1) / edge;
            expected += pitch * rows;
            padded = ((padded + 511) / 512) * 512 + ((pitch + 255) / 256) * 256 * rows;
        }
        if (expected != t.bytes.size())
            throw std::invalid_argument("Invalid replacement mip bytes");
        // Charge at least a committed 64 KiB resource, even for one texel.
        return ((padded + 65535) / 65536) * 65536;
    }

    MapSet(size_t count, std::span<const MaterialMap> maps) {
        if (count > UINT32_MAX / 3 || maps.size() > count * 3)
            throw std::invalid_argument("Too many replacement maps");
        table.resize(count * 3, UINT32_MAX);
        std::unordered_map<const render::Texture*, unsigned> shared;
        for (const auto& map : maps) {
            const unsigned channel = static_cast<unsigned>(map.channel);
            if (map.material >= count || channel >= 3 || !map.pixels)
                throw std::invalid_argument("Invalid map binding");
            const bool srgb =
                map.pixels->format == render::Format::srgb8 || map.pixels->format == render::Format::bc7srgb;
            if (srgb != (map.channel == Channel::albedo))
                throw std::invalid_argument("Use sRGB albedo and linear normal and ORM maps");
            auto& target = table[map.material * 3 + channel];
            if (target != UINT32_MAX)
                throw std::invalid_argument("Duplicate map binding");
            const auto [it, inserted] = shared.emplace(map.pixels, static_cast<unsigned>(images.size()));
            if (inserted) {
                bytes += validate(*map.pixels);
                if (bytes > limit)
                    throw std::invalid_argument("Replacement exceeds the upload budget");
                images.push_back(map.pixels);
            }
            target = it->second;
        }
    }
};
} // namespace engine::gpu::detail
