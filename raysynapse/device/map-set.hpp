#pragma once
#include "device.hpp"
#include "../render/map-charges.hpp"
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace raysynapse::gpu::detail {

// Memory for the replaced maps of a device that does not report free memory, with every set that frames in flight still
// use. The browser build has the same number in retirement.js, for all renderers of one GPUDevice.
inline constexpr uint64_t mapBudget = 512ull << 20;

// `needed`: bytes of a new set of maps. `room`: what a device without a report has left of mapBudget, or the optional share
// of the free memory.
inline void requireMaps(uint64_t needed, uint64_t room) {
    if (needed > room)
        throw std::length_error("setMaterialMaps needs " + std::to_string((needed >> 20) + (needed % (1 << 20) != 0)) +
                                " MiB of GPU memory and " + std::to_string(room >> 20) +
                                " MiB are available. Use smaller or compressed maps, or retry after frames in flight finish. The previous maps stay in use");
}

// Prepare the entire batch before allocating, encoding or publishing anything.
// Shared CPU texture pointers become one GPU texture per update.
struct MapSet {
    std::vector<const render::Texture*> images;
    std::vector<unsigned> table;

    MapSet(size_t count, std::span<const MaterialMap> maps) {
        if (count > UINT32_MAX / 3 || maps.size() > count * 3)
            throw std::invalid_argument("Too many replacement maps");
        table.resize(count * 3, UINT32_MAX);
        std::unordered_map<const render::Texture*, unsigned> shared;
        for (const auto& map : maps) {
            const unsigned channel = static_cast<unsigned>(map.channel);
            if (map.material >= count || channel >= 3 || !map.pixels)
                throw std::invalid_argument("Invalid map binding");
            if (!render::isKnownFormat(map.pixels->format))
                throw std::invalid_argument("setMaterialMaps does not support texture format " +
                                            render::formatName(map.pixels->format));
            const bool srgb = render::isSrgbFormat(map.pixels->format);
            if (srgb != (map.channel == Channel::albedo))
                throw std::invalid_argument("Use sRGB albedo and linear normal and ORM maps");
            auto& target = table[map.material * 3 + channel];
            if (target != UINT32_MAX)
                throw std::invalid_argument("Duplicate map binding");
            const auto [it, inserted] = shared.emplace(map.pixels, static_cast<unsigned>(images.size()));
            if (inserted) {
                (void)render::map_detail::charge(*map.pixels); // Validates the size, the format and the mip bytes.
                images.push_back(map.pixels);
            }
            target = it->second;
        }
    }
};
} // namespace raysynapse::gpu::detail
