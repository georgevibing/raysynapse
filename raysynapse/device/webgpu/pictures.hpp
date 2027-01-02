#pragma once
// Quality::hostPictures on WebGPU, bound as group 2 of host surface programs. Queue order applies: a write takes
// effect after the frames already submitted and before the next.
#include "../passes/pictures.hpp"
#include "effects.hpp"

namespace raysynapse::webgpu {

class PictureSet : public gpu::passes::Pictures<EffectContext> {
  public:
    wgpu::BindGroupLayout layout;
    wgpu::BindGroup group;

    void create(EffectContext& effects, const Device& device, std::span<const gpu::HostPicture> shapes) {
        Pictures::create(effects, shapes);
        const std::array slots{sampled(FIRST), sampled(FIRST + 1)};
        const wgpu::BindGroupLayoutDescriptor d{.label = "Host pictures", .entryCount = slots.size(), .entries = slots.data()};
        layout = device.CreateBindGroupLayout(&d);
        const std::array entries{bind(FIRST, source(effects, 0).view), bind(FIRST + 1, source(effects, 1).view)};
        const wgpu::BindGroupDescriptor g{.label = "Host pictures", .layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        group = device.CreateBindGroup(&g);
    }

  private:
    static constexpr unsigned FIRST = 5; // After the terrain layers in the same group. See material.slang.
};
} // namespace raysynapse::webgpu
