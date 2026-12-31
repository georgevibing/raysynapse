// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-table.hpp"
#include "effects.hpp"

// The first group of the programs that draw the scene, made from the list in passes/scene-table.hpp.
namespace engine::webgpu {
using gpu::passes::scene::Reads;
using gpu::passes::scene::SceneTable;

[[nodiscard]] inline std::vector<wgpu::BindGroupLayoutEntry> layoutEntries(const SceneTable& table) {
    std::vector<wgpu::BindGroupLayoutEntry> made;
    table.each([&](const auto& row) { made.push_back(EffectContext::entry(row.slot, row.corners ? BOTH : FRAGMENT)); });
    return made;
}

// Another kind of resource than the shaders read there does not compile.
template<Reads what>
[[nodiscard]] wgpu::BindGroupEntry bindTo(const wgpu::Buffer& buffer) {
    constexpr auto slot = gpu::passes::scene::row(what).slot;
    static_assert(slot.access == gpu::rhi::BindingAccess::uniform || slot.access == gpu::rhi::BindingAccess::storageRead);
    return bind(slot.number, buffer);
}
template<Reads what>
[[nodiscard]] wgpu::BindGroupEntry bindTo(const wgpu::TextureView& view) {
    static_assert(gpu::passes::scene::row(what).slot.access == gpu::rhi::BindingAccess::sample);
    return bind(gpu::passes::scene::row(what).slot.number, view);
}
template<Reads what>
[[nodiscard]] wgpu::BindGroupEntry bindTo(const wgpu::Sampler& sampler) {
    static_assert(gpu::passes::scene::row(what).slot.access == gpu::rhi::BindingAccess::sampler);
    return bind(gpu::passes::scene::row(what).slot.number, sampler);
}

// Takes from `all` what the table has. The rest can be empty.
[[nodiscard]] inline wgpu::BindGroup sceneGroup(const wgpu::Device& device, const wgpu::BindGroupLayout& layout, const SceneTable& table,
                                                std::initializer_list<wgpu::BindGroupEntry> all) {
    std::vector<wgpu::BindGroupEntry> held;
    table.each([&](const auto& row) {
        const auto found = std::ranges::find(all, row.slot.number, &wgpu::BindGroupEntry::binding);
        if (found == all.end())
            throw std::logic_error("Nothing is bound for " + std::string(row.name));
        held.push_back(*found);
    });
    const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = held.size(), .entries = held.data()};
    return device.CreateBindGroup(&desc);
}
} // namespace engine::webgpu
