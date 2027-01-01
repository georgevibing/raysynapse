// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include <span>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

// The image views of all materials in a heap that shaders do not see. Each new render target copies them into a heap of its
// own. That costs less than making a view of every image again, and a heap that shaders see cannot be the source of a copy.
class MaterialTable {
  public:
    // Fills the material tables of `to`, which has the layout of `geometry`. `maps` names the first three images of every
    // material. The first call after forget() also makes the views. Throws when Windows refuses the heap for them.
    void copy(ID3D12Device& device, const Geometry& geometry, std::span<const render::MaterialMaps> maps, const Descriptors& to) {
        if (runs.empty())
            make(device, geometry, maps);
        for (const auto& run : runs)
            device.CopyDescriptorsSimple(run.count, to.cpu(run.to), views.cpu(run.from), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    // Call it after an edit that replaces an image or moves a material table. A view does not keep its image alive.
    void forget() noexcept { runs.clear(); }

  private:
    // Views that follow each other in both heaps.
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
    std::vector<Run> runs; // None while the views are missing or out of date.
};

} // namespace engine::gpu::d3d12
