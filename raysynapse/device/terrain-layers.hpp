#pragma once
// Data that Pipeline::setTerrainLayers passes to each backend: the layers' maps by kind, the
// factors that the terrain_layers program reads and the RGBA8 weight map.

#include "../render/terrain-layers.hpp"
#include "../render/terrain.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::gpu::detail {

// Mirrors TerrainPlacement in shaders/terrain-layers.slang: float4s only, 160 bytes.
struct TerrainPlacementData {
    glm::vec4 grid;   // World x and z of sample (0, 0), samples a metre, layer count.
    glm::vec4 extent; // Columns, rows, 1 / columns, 1 / rows.
    struct Layer {
        glm::vec4 base, factors; // Base colour and Material::wetting; roughness, metallic, normal scale, repeats a metre.
    } layers[4];
};
static_assert(sizeof(TerrainPlacementData) == 160);

// Maximum number of materials with terrain layers in one Pipeline, and maximum side of the weight map. Each descriptor
// table of a pipeline reserves five places for every material. The images exist only for the materials in use.
inline constexpr unsigned maxTerrainMaterials = 32;
inline constexpr std::uint32_t maxTerrainWeightSide = 8192; // WebGPU's default maxTextureDimension2D.

struct TerrainPack {
    // Maps of each kind (albedo, normal, orm) in layer order. Empty: the backend binds a
    // one-texel default for every layer (white, flat, white).
    std::array<std::vector<const render::Texture*>, 3> maps;
    TerrainPlacementData placement{};
    std::uint32_t columns = 0, rows = 0;
    std::vector<std::uint8_t> weights; // RGBA8, columns * rows texels.
};

// RGBA8 weights of a rectangle of the terrain's samples, row by row.
inline std::vector<std::uint8_t> terrainWeights(const render::Terrain& terrain, std::uint32_t column, std::uint32_t row,
                                                std::uint32_t columns, std::uint32_t rows) {
    std::vector<std::uint8_t> out(std::size_t(columns) * rows * 4);
    std::size_t at = 0;
    for (std::uint32_t r = row; r < row + rows; ++r)
        for (std::uint32_t c = column; c < column + columns; ++c) {
            const auto w = terrain.weight(0, c, r);
            for (int k = 0; k < 4; ++k)
                out[at++] = std::uint8_t(std::lround(w[k] * 255));
        }
    return out;
}

inline TerrainPack packTerrain(const render::TerrainLayers& layers, const render::Terrain& terrain) {
    render::checkTerrainLayers(layers);
    if (terrain.empty() || !terrain.weighted())
        throw std::invalid_argument("Pipeline::setTerrainLayers needs a terrain built with Heights::weights: "
                                    "the layers are blended by its weight map");
    if (terrain.columns() > maxTerrainWeightSide || terrain.rows() > maxTerrainWeightSide)
        throw std::invalid_argument("Pipeline::setTerrainLayers samples the weight map as one texture of at most 8192 "
                                    "texels a side; this terrain's Heights::columns and Heights::rows are " +
                                    std::to_string(terrain.columns()) + " and " + std::to_string(terrain.rows()));
    TerrainPack pack;
    for (int kind = 0; kind < 3; ++kind)
        pack.maps[std::size_t(kind)] = render::terrainMaps(layers, kind);
    pack.columns = terrain.columns();
    pack.rows = terrain.rows();
    pack.placement.grid = {terrain.origin().x, terrain.origin().z, 1 / terrain.spacing(), float(layers.layers.size())};
    pack.placement.extent = {float(pack.columns), float(pack.rows), 1.f / float(pack.columns), 1.f / float(pack.rows)};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& layer = layers.layers[std::min(i, layers.layers.size() - 1)];
        const auto& m = layer.material;
        pack.placement.layers[i] = {glm::vec4(glm::vec3(m.base), float(m.wetting)),
                                    {m.roughness, m.metallic, m.normal < 0 ? 0.f : m.normalScale, 1 / layer.tiling}};
    }
    pack.weights = terrainWeights(terrain, 0, 0, pack.columns, pack.rows);
    return pack;
}

// One-texel defaults for a kind no layer has a map of, and for materials without layers.
inline render::Texture terrainDefault(int kind) {
    static constexpr std::uint8_t texel[3][4] = {{255, 255, 255, 255}, {128, 128, 255, 255}, {255, 255, 255, 255}};
    return {std::string("terrain default ") + (kind == 0 ? "albedo" : kind == 1 ? "normal" : "orm"), 1, 1, 1,
            kind == 0 ? render::Format::srgb8 : render::Format::rgba8,
            std::vector<std::uint8_t>(texel[kind], texel[kind] + 4)};
}
inline TerrainPlacementData terrainDefaultPlacement() {
    TerrainPlacementData p{};
    p.grid = {0, 0, 1, 1};
    p.extent = {1, 1, 1, 1};
    for (auto& layer : p.layers)
        layer = {glm::vec4(1, 1, 1, float(render::Wetting::automatic)), {1, 0, 0, 1}};
    return p;
}
} // namespace raysynapse::gpu::detail
