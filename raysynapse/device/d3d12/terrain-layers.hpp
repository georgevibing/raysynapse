#pragma once
// The terrain_layers program on D3D12. The five views of each slot sit in the reserved prefix of every shader-visible heap,
// and a terrain draw points the MAPS table (t10 to t14, unused by raster programs) at its slot.
#include "../passes/terrain-layers.hpp"
#include "effects.hpp"

namespace raysynapse::gpu::d3d12 {

class TerrainLayerSet : public passes::terrain::Layers<EffectContext> {
  public:
    static constexpr UINT VIEWS = std::tuple_size_v<Sources>;
    static constexpr UINT DESCRIPTORS = VIEWS * SLOTS;
    UINT base = 0; // First descriptor of the block in the reserved prefix.

    // Writes the views of every slot into the reserved block of `table`. Call again after each place().
    void views(ID3D12Device& gpu, const EffectContext& effects, const Descriptors& table) const {
        for (UINT s = 0; s < SLOTS; ++s) {
            const auto shown = sources(effects, s);
            const auto at = [&](UINT view) { return table.cpu(base + s * VIEWS + view); };
            for (UINT kind = 0; kind < 3; ++kind)
                effects.show(shown[kind], at(kind), rhi::Shape::layers);
            effects.show(shown[3], at(3));
            D3D12_SHADER_RESOURCE_VIEW_DESC factors{DXGI_FORMAT_UNKNOWN, D3D12_SRV_DIMENSION_BUFFER, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
            factors.Buffer = {0, 1, sizeof(detail::TerrainPlacementData), D3D12_BUFFER_SRV_FLAG_NONE};
            gpu.CreateShaderResourceView(shown[4].resource.Get(), &factors, at(4));
        }
    }
    // The first of the five views a material's terrain draws read.
    [[nodiscard]] UINT first(unsigned material) const { return base + slot(material) * VIEWS; }
};
} // namespace raysynapse::gpu::d3d12
