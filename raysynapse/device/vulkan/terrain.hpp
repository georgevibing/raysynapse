// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/terrain-layers.hpp"
#include "effects.hpp"

namespace raysynapse::gpu::vk {
class Pictures;

// Group 2 has the layers of a terrain material at 0..4 and, when requested, the host pictures
// at 5..6. Every material uses one layout even when both programs are visible.
class TerrainLayers : public passes::terrain::Layers<EffectContext> {
  public:
    TerrainLayers(Context&, EffectContext&, const Pictures*, bool forceUncompressed);
    SetLayout layout;
    [[nodiscard]] VkDescriptorSet set(unsigned material) const { return sets[slot(material)]; }
    uint64_t place(EffectContext&, unsigned material, unsigned slot, const detail::TerrainPack&);

  private:
    VkDevice device;
    Pool pool;
    std::array<VkDescriptorSet, SLOTS> sets{};
    void show(const EffectContext&, unsigned slot);
};
} // namespace raysynapse::gpu::vk
