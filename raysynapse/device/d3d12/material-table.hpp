// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include <span>
#include <utility>
#include <vector>

namespace raysynapse::gpu::d3d12 {

// Image views of all materials in a heap that is not shader-visible. Each new render target copies them into its own heap,
// which costs less than creating every view again. A shader-visible heap cannot be the source of a copy.
class MaterialTable {
  public:
    // Fills the material tables of `to`, which has the layout of `geometry`. `maps` names the first three images of every
    // material. The first call after forget() also creates the views. Throws when the device refuses their heap.
    void copy(ID3D12Device& device, const Geometry& geometry, std::span<const render::MaterialMaps> maps, const Descriptors& to) {
        if (runs.empty())
            make(device, geometry, maps);
        for (const auto& run : runs)
            device.CopyDescriptorsSimple(run.count, to.cpu(run.to), views.cpu(run.from), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    // Call it after an edit that replaces an image or moves a material table. A view does not keep its image alive.
    void forget() noexcept { runs.clear(); }

  private:
    // Descriptors that are contiguous in both heaps.
    struct Run {
        UINT from, to, count;
    };

    void make(ID3D12Device& device, const Geometry& geometry, std::span<const render::MaterialMaps> maps) {
        const auto& offsets = geometry.materialOffset;
        const UINT stride = geometry.stride;
        if (offsets.empty())
            return;
        views.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, UINT(offsets.size()) * stride, Descriptors::Use::copies);
        std::vector<Run> found;
        for (UINT m = 0; m < offsets.size(); ++m) {
            const UINT first = m * stride;
            for (UINT j = 0; j < stride; ++j) {
                const auto image = j < 3 ? maps[m][j] : geometry.lobeMaps.at(m)[j - 3];
                device.CreateShaderResourceView(geometry.textures.at(image).Get(), nullptr, views.cpu(first + j));
            }
            // An edit can move a table away from its neighbours.
            if (!found.empty() && found.back().to + found.back().count == offsets[m])
                found.back().count += stride;
            else
                found.push_back({first, offsets[m], stride});
        }
        runs = std::move(found);
    }

    Descriptors views;
    std::vector<Run> runs; // Empty while the views are missing or out of date.
};

} // namespace raysynapse::gpu::d3d12
