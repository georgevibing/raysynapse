#pragma once

#include "scene.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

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

// Where a device appended the two fallback maps. Anywhere until somebody has looked.
struct FallbackMaps {
    unsigned white = UINT32_MAX, flat = UINT32_MAX;
};
// Looks first where they were, so an edit does not search the images of the scene again.
inline FallbackMaps fallbackMaps(const Scene& scene, FallbackMaps last = {}) {
    const auto& images = scene.textures;
    const auto find = [&](unsigned at, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const auto shows = [&](const Texture& t) {
            return t.format == Format::rgba8 && t.width == 1 && t.height == 1 && t.levels == 1 &&
                   std::ranges::equal(t.bytes, std::array<std::uint8_t, 4>{r, g, b, 255});
        };
        if (at < images.size() && shows(images[at]))
            return at;
        const auto found = std::ranges::find_if(images, shows);
        if (found == images.end())
            throw std::invalid_argument("Keep the white and flat fallback maps the device appended");
        return static_cast<unsigned>(found - images.begin());
    };
    return {find(last.white, 255, 255, 255), find(last.flat, 128, 128, 255)};
}
inline MaterialMaps boundMaterial(const Scene& scene, const Material& m, const FallbackMaps& fallback) {
    for (const int index : {m.albedo, m.normal, m.orm})
        if (index < -1 || (index >= 0 && static_cast<size_t>(index) >= scene.textures.size()))
            throw std::invalid_argument("Invalid material texture");
    return {m.albedo < 0 ? fallback.white : static_cast<unsigned>(m.albedo),
            m.normal < 0 ? fallback.flat : static_cast<unsigned>(m.normal),
            m.orm < 0 ? fallback.white : static_cast<unsigned>(m.orm)};
}
// The same bindings for a scene whose device already appended the two fallback maps.
// Never changes the scene, so a device can resolve materials added after its creation.
inline std::vector<MaterialMaps> boundMaterials(const Scene& scene) {
    const auto fallback = fallbackMaps(scene);
    std::vector<MaterialMaps> maps;
    maps.reserve(scene.materials.size());
    for (const auto& m : scene.materials)
        maps.push_back(boundMaterial(scene, m, fallback));
    return maps;
}
// All of them after an edit, or none when each material binds what `last` says. Most edits only move vertices, and then
// nothing is allocated. A scene grows under its device, so there are never fewer materials than before.
inline std::vector<MaterialMaps> reboundMaterials(const Scene& scene, std::span<const MaterialMaps> last,
                                                  const FallbackMaps& fallback) {
    std::vector<MaterialMaps> maps;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        const auto row = boundMaterial(scene, scene.materials[i], fallback);
        if (maps.empty()) {
            if (i < last.size() && row == last[i])
                continue;
            maps.reserve(scene.materials.size());
            maps.assign(last.begin(), last.begin() + std::ptrdiff_t(i));
        }
        maps.push_back(row);
    }
    return maps;
}

// MaterialLobes maps for Quality::lobes, in MaterialLobes::maps() order. A missing map binds
// white, except the anisotropy direction, which binds a 1 x 1 half-float (1, 0.5, 1, 1): the
// tangent direction at full strength, and the coat normal, which binds the flat normal map. The
// factors then draw unchanged. A material scatters or transmits, so scatterMap binds in the place
// of transmissionMap and needs none of its own.
using LobeMaps = std::array<unsigned, MaterialLobes::mapCount - 1>;
inline constexpr const char* lobeDirectionName = "lobe direction";
inline std::vector<std::uint8_t> lobeDirectionBytes() {
    // IEEE halves: 1 = 0x3c00, 0.5 = 0x3800, little endian.
    return {0x00, 0x3c, 0x00, 0x38, 0x00, 0x3c, 0x00, 0x3c};
}
// The bindings of a material without lobe maps, in a scene that already has the white, flat and
// direction fallbacks.
inline LobeMaps plainLobeMaps(const Scene& scene) {
    const auto& images = scene.textures;
    const auto find = [&](Format format, const std::vector<std::uint8_t>& bytes) {
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& t = images[i];
            if (t.format == format && t.width == 1 && t.height == 1 && t.levels == 1 && t.bytes == bytes)
                return i;
        }
        throw std::invalid_argument("Keep the white, flat and lobe direction maps the device appended");
    };
    LobeMaps maps{};
    maps.fill(find(Format::rgba8, {255, 255, 255, 255}));
    maps[3] = find(Format::rgba16f, lobeDirectionBytes());
    maps[8] = find(Format::rgba8, {128, 128, 255, 255});
    return maps;
}
// The same bindings for every material. Throws naming the material and the map for an index outside
// the scene.
inline std::vector<LobeMaps> boundLobeMaps(const Scene& scene) {
    const auto plain = plainLobeMaps(scene);
    const auto& images = scene.textures;
    std::vector<LobeMaps> maps;
    maps.reserve(scene.materials.size());
    for (const auto& m : scene.materials) {
        const auto given = m.lobes.maps();
        auto bound = plain;
        for (size_t i = 0; i < given.size(); ++i) {
            if (given[i] < -1 || (given[i] >= 0 && static_cast<size_t>(given[i]) >= images.size()))
                throw std::invalid_argument("Material '" + m.name + "': MaterialLobes::" +
                                            MaterialLobes::mapNames[i] + " is not a scene texture");
            if (given[i] >= 0)
                bound[i < bound.size() ? i : 0] = static_cast<unsigned>(given[i]);
        }
        maps.push_back(bound);
    }
    return maps;
}
// Appends the direction fallback once. Call after bindMaterials, which appends white.
inline std::vector<LobeMaps> bindLobeMaps(Scene& scene) {
    const auto bytes = lobeDirectionBytes();
    if (std::ranges::none_of(scene.textures, [&](const Texture& t) {
            return t.format == Format::rgba16f && t.width == 1 && t.height == 1 && t.levels == 1 && t.bytes == bytes;
        }))
        scene.textures.push_back({lobeDirectionName, 1, 1, 1, Format::rgba16f, bytes});
    return boundLobeMaps(scene);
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
