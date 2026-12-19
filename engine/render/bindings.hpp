#pragma once

#include "scene.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace engine::render {
using MaterialMaps = std::array<unsigned, 3>;

// Resolve the immutable texture bindings before upload. Append white and flat
// normal maps only once, including when a second device shares this scene.
inline std::vector<MaterialMaps> bindMaterials(Scene& scene) {
    auto& images = scene.textures;
    if (images.size() > UINT32_MAX - 2)
        throw std::invalid_argument("Too many textures");
    for (const auto& m : scene.materials)
        for (const int index : {m.albedo, m.normal, m.orm})
            if (index < -1 || (index >= 0 && static_cast<size_t>(index) >= images.size()))
                throw std::invalid_argument("Invalid material texture");
    const auto fallback = [&](const char* name, const std::vector<std::uint8_t>& bytes) {
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& t = images[i];
            if (t.format == Format::rgba8 && t.width == 1 && t.height == 1 && t.levels == 1 &&
                t.bytes == bytes)
                return i;
        }
        images.push_back({name, 1, 1, 1, Format::rgba8, bytes});
        return static_cast<unsigned>(images.size() - 1);
    };
    const unsigned white = fallback("white", {255, 255, 255, 255});
    const unsigned flat = fallback("flat", {128, 128, 255, 255});
    std::vector<MaterialMaps> maps;
    maps.reserve(scene.materials.size());
    for (const auto& m : scene.materials)
        maps.push_back({m.albedo < 0 ? white : static_cast<unsigned>(m.albedo),
                        m.normal < 0 ? flat : static_cast<unsigned>(m.normal),
                        m.orm < 0 ? white : static_cast<unsigned>(m.orm)});
    return maps;
}

// The same bindings for a scene whose device already appended the two fallback maps.
// Never changes the scene, so a device can resolve materials added after its creation.
inline std::vector<MaterialMaps> boundMaterials(const Scene& scene) {
    const auto& images = scene.textures;
    const auto find = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& t = images[i];
            if (t.format == Format::rgba8 && t.width == 1 && t.height == 1 && t.levels == 1 &&
                t.bytes == std::vector<std::uint8_t>{r, g, b, 255})
                return i;
        }
        throw std::invalid_argument("Keep the white and flat fallback maps the device appended");
    };
    const unsigned white = find(255, 255, 255), flat = find(128, 128, 255);
    std::vector<MaterialMaps> maps;
    maps.reserve(scene.materials.size());
    for (const auto& m : scene.materials) {
        for (const int index : {m.albedo, m.normal, m.orm})
            if (index < -1 || (index >= 0 && static_cast<size_t>(index) >= images.size()))
                throw std::invalid_argument("Invalid material texture");
        maps.push_back({m.albedo < 0 ? white : static_cast<unsigned>(m.albedo),
                        m.normal < 0 ? flat : static_cast<unsigned>(m.normal),
                        m.orm < 0 ? white : static_cast<unsigned>(m.orm)});
    }
    return maps;
}

template <size_t N>
std::array<unsigned, N> resolveTextures(const Scene& scene, const std::array<const char*, N>& names) {
    std::array<unsigned, N> result{};
    for (size_t i = 0; i < N; ++i) {
        const auto first = std::ranges::find(scene.textures, names[i], &Texture::name);
        if (first == scene.textures.end())
            throw std::invalid_argument(std::string("Missing texture: ") + names[i]);
        result[i] = static_cast<unsigned>(first - scene.textures.begin());
    }
    return result;
}
} // namespace engine::render
