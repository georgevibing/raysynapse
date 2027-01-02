#pragma once
// The terrain_layers program on WebGPU: the layers of each terrain material as bind group 2.
#include "../passes/terrain-layers.hpp"
#include "effects.hpp"

namespace raysynapse::webgpu {

class TerrainLayerSet : public gpu::passes::terrain::Layers<EffectContext> {
  public:
    wgpu::BindGroupLayout layout;

    void create(EffectContext& effects, const Device& gpu, render::CompressionSupport support) {
        device = gpu;
        Layers::create(effects, support);
        const std::array entries{sampled(0, false, true), sampled(1, false, true), sampled(2, false, true), sampled(3), storage(4, FRAGMENT)};
        const wgpu::BindGroupLayoutDescriptor d{.entryCount = entries.size(), .entries = entries.data()};
        layout = device.CreateBindGroupLayout(&d);
        show(effects, 0);
    }
    std::uint64_t place(EffectContext& effects, unsigned material, unsigned slot, const gpu::detail::TerrainPack& pack) {
        const auto bytes = Layers::place(effects, material, slot, pack);
        show(effects, slot + 1);
        return bytes;
    }
    [[nodiscard]] const wgpu::BindGroup& group(unsigned material) const { return groups[slot(material)]; }

  private:
    Device device;
    std::array<wgpu::BindGroup, SLOTS> groups;
    void show(const EffectContext& effects, unsigned slot) {
        const auto shown = sources(effects, slot);
        const std::array entries{bind(0, shown[0].view), bind(1, shown[1].view), bind(2, shown[2].view), bind(3, shown[3].view), bind(4, shown[4].buffer)};
        const wgpu::BindGroupDescriptor d{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        groups[slot] = device.CreateBindGroup(&d);
    }
};
} // namespace raysynapse::webgpu
