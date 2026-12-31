// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../transcode.hpp"
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace engine::gpu::passes::maps {

// None for one that has to be transcoded first, or that is not for a map.
[[nodiscard]] constexpr rhi::Format native(render::Format format) {
    switch (format) {
    case render::Format::rgba8: return rhi::Format::rgba8;
    case render::Format::srgb8: return rhi::Format::srgb8;
    case render::Format::bc7: return rhi::Format::bc7;
    case render::Format::bc7srgb: return rhi::Format::bc7srgb;
    case render::Format::astc4x4: return rhi::Format::astc4x4;
    case render::Format::astc4x4srgb: return rhi::Format::astc4x4srgb;
    case render::Format::etc2: return rhi::Format::etc2;
    case render::Format::etc2srgb: return rhi::Format::etc2srgb;
    default: return rhi::Format::none;
    }
}

// Maps of one size, one after the other in one picture. It has `layers` of them, and the last map counts for those that have
// none. The maps have to stay until the picture is made.
struct Layered {
    rhi::ImageDesc desc{};
    std::vector<std::span<const std::byte>> texels;

    Layered(std::span<const render::Texture* const> maps, unsigned layers, render::CompressionSupport support, std::string_view path) {
        if (maps.empty() || maps.size() > layers)
            throw std::invalid_argument(std::string(path) + " got " + std::to_string(maps.size()) + " maps for " + std::to_string(layers) + " layers");
        resolved.reserve(maps.size());
        for (const auto* map : maps) {
            const auto& next = resolved.emplace_back(detail::resolveTexture(*map, support, path)).texture();
            const auto& first = resolved.front().texture();
            if (next.format != first.format || next.width != first.width || next.height != first.height || next.levels != first.levels)
                throw std::invalid_argument(std::string(path) + " needs layers of one size and format: " + next.name);
            texels.push_back(std::as_bytes(std::span(next.bytes)));
        }
        const auto& first = resolved.front().texture();
        desc = {.size = {first.width, first.height},
                .format = native(first.format),
                .label = maps.front()->name.c_str(),
                .levels = first.levels,
                .shape = layers > 1 ? rhi::Shape::layers : rhi::Shape::flat,
                .depth = layers};
        if (desc.format == rhi::Format::none)
            throw std::invalid_argument(std::string(path) + " cannot use texture format " + render::formatName(first.format) + " in " + first.name);
    }
    Layered(const Layered&) = delete;
    Layered& operator=(const Layered&) = delete;

  private:
    std::vector<detail::ResolvedTexture> resolved;
};

} // namespace engine::gpu::passes::maps
