#pragma once
// Textured layers for heightfield terrain: up to four ordinary materials blended per pixel by
// the terrain's RGBA8 weight map. The caller supplies every texture; the engine ships none.
// gpu::Pipeline::setTerrainLayers uploads them for a material drawn by the engine's
// terrain_layers program. Needs GLM only. See docs/terrain.md#textured-layers.

#include "material.hpp"
#include "scene.hpp"
#include "texture-format.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::render {

// One layer: an ordinary material and how many metres one repeat of its textures covers.
// The material's base colour, roughness, metallic and normalScale factors and its wetting apply as on any
// mesh, and its albedo, normal and orm indices refer to TerrainLayers::textures (-1: none).
// Its ORM map is occlusion, roughness and metallic in red, green and blue; alpha is unused.
struct TerrainLayer {
    Material material;
    float tiling = 4; // Metres of ground under one repeat of the layer's textures.
};

// Layer i is weighted by channel i of Heights::weights: red, green, blue, alpha. The layers replace the colour, maps,
// roughness, metallic and wetting of the material that the terrain is drawn with.
struct TerrainLayers {
    std::vector<TerrainLayer> layers; // 1 to 4.
    std::vector<Texture> textures;    // Copied by setTerrainLayers. Free them after the call.
};

// The layers' maps of one kind (0 albedo, 1 normal, 2 orm), in layer order, or empty when no
// layer has one. Call checkTerrainLayers first.
[[nodiscard]] inline std::vector<const Texture*> terrainMaps(const TerrainLayers& t, int kind) {
    std::vector<const Texture*> maps;
    for (const auto& layer : t.layers) {
        const int index = kind == 0 ? layer.material.albedo : kind == 1 ? layer.material.normal : layer.material.orm;
        if (index < 0)
            return {};
        maps.push_back(&t.textures[std::size_t(index)]);
    }
    return maps;
}

// Throws std::invalid_argument naming the layer and the field when the layers cannot be
// drawn: a count outside 1 to 4, a tiling that is not a positive length, a material setting
// the layer program does not draw, a map index outside `textures`, or maps of one kind that
// one texture array cannot hold because some layers lack them or they differ in size, mip
// count or format.
inline void checkTerrainLayers(const TerrainLayers& t) {
    if (t.layers.empty() || t.layers.size() > 4)
        throw std::invalid_argument("TerrainLayers::layers holds " + std::to_string(t.layers.size()) +
                                    " layers; give 1 to 4, one for each weight channel");
    const auto named = [&](std::size_t i) {
        const auto& name = t.layers[i].material.name;
        return "TerrainLayers layer " + std::to_string(i) + (name.empty() ? std::string() : " (" + name + ")");
    };
    for (std::size_t i = 0; i < t.layers.size(); ++i) {
        const auto& layer = t.layers[i];
        const auto& m = layer.material;
        if (!(layer.tiling > 0) || !std::isfinite(layer.tiling) || layer.tiling > 1e4f)
            throw std::invalid_argument(named(i) + " tiling must be from above 0 to 10000 metres");
        const auto refuse = [&](bool set, const char* field) {
            if (set)
                throw std::invalid_argument(named(i) + " sets Material::" + field +
                                            ". Terrain layers draw base colour, normal, roughness, metallic and "
                                            "occlusion only; leave it at its default");
        };
        refuse(m.blend, "blend");
        refuse(m.doubleSided, "doubleSided");
        refuse(m.wireframe, "wireframe");
        refuse(m.unlit, "unlit");
        refuse(m.cutoff != 0, "cutoff");
        refuse(m.emissive != glm::vec3(0), "emissive");
        refuse(m.coat >= 0, "coat");
        refuse(m.reflection != 1, "reflection");
        refuse(m.shader != -1, "shader");
        refuse(m.displacement != 0, "displacement");
        refuse(m.lobes != MaterialLobes{}, "lobes");
        if (!std::isfinite(m.roughness) || !std::isfinite(m.metallic) || !std::isfinite(m.normalScale) ||
            !std::isfinite(m.base.r) || !std::isfinite(m.base.g) || !std::isfinite(m.base.b))
            throw std::invalid_argument(named(i) + " has a factor that is not finite");
        for (const int index : {m.albedo, m.normal, m.orm})
            if (index < -1 || (index >= 0 && std::size_t(index) >= t.textures.size()))
                throw std::invalid_argument(named(i) + " refers to texture " + std::to_string(index) +
                                            " outside TerrainLayers::textures");
    }
    static constexpr const char* kinds[] = {"albedo", "normal", "orm"};
    for (int kind = 0; kind < 3; ++kind) {
        const auto index = [&](std::size_t i) {
            const auto& m = t.layers[i].material;
            return kind == 0 ? m.albedo : kind == 1 ? m.normal : m.orm;
        };
        const bool any = index(0) >= 0;
        for (std::size_t i = 1; i < t.layers.size(); ++i)
            if ((index(i) >= 0) != any) {
                const auto with = any ? 0 : i, without = any ? i : 0;
                throw std::invalid_argument(named(without) + " has no " + kinds[kind] + " map while " + named(with) +
                                            " has one. One texture array holds every layer's " + kinds[kind] +
                                            " map: give each layer one or none" +
                                            (kind == 1 ? " (a flat normal map is 128, 128, 255)" : ""));
            }
        if (!any)
            continue;
        const auto& first = t.textures[std::size_t(index(0))];
        const auto describe = [](const Texture& x) {
            return std::to_string(x.width) + " x " + std::to_string(x.height) + ", " + std::to_string(x.levels) +
                   " levels, " + formatName(x.format);
        };
        for (std::size_t i = 1; i < t.layers.size(); ++i) {
            const auto& other = t.textures[std::size_t(index(i))];
            if (other.width != first.width || other.height != first.height || other.levels != first.levels ||
                other.format != first.format)
                throw std::invalid_argument(named(i) + " " + kinds[kind] + " map is " + describe(other) + " and " +
                                            named(0) + "'s is " + describe(first) + ". One texture array holds " +
                                            "every layer's " + kinds[kind] + " map: resize or re-encode " +
                                            named(i) + "'s to match");
        }
        if (kind > 0 && isSrgbFormat(first.format))
            throw std::invalid_argument(named(0) + " " + kinds[kind] + " map is " + formatName(first.format) +
                                        "; normal and ORM maps hold linear values. Use a linear format");
    }
}
} // namespace raysynapse::render
