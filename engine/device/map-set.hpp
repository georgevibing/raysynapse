#pragma once
#include "device.hpp"
#include "../render/map-charges.hpp"
#include <unordered_map>

namespace engine::gpu::detail {

// Prepare the entire batch before allocating, encoding or publishing anything.
// Shared CPU texture pointers become one GPU texture per update.
struct MapSet {
    // At most 1,536 distinct resources for tiny maps. The same charge
    // applies to each backend before device-specific validation.
    static constexpr uint64_t limit = render::map_detail::limit;
    std::vector<const render::Texture*> images;
    std::vector<unsigned> table;
    uint64_t bytes = 0;

    static uint64_t validate(const render::Texture& t) { return render::map_detail::charge(t); }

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
