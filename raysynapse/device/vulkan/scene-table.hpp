// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-table.hpp"
#include "effects.hpp"

// Descriptor set 0 of the scene programs, created from the table in passes/scene-table.hpp.
namespace raysynapse::gpu::vk {
using passes::scene::Reads;
using passes::scene::SceneTable;

inline SetLayout descriptorLayout(VkDevice d, const SceneTable& table, VkDescriptorType frame = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
    std::vector<Slot> slots;
    table.each([&](const auto& row) {
        slots.push_back({row.slot.number, row.reads == Reads::frame ? frame : descriptorType(row.slot.access),
                         VkShaderStageFlags(VK_SHADER_STAGE_FRAGMENT_BIT | (row.corners ? VK_SHADER_STAGE_VERTEX_BIT : 0))});
    });
    return descriptorLayout(d, slots);
}
// A pool for `each` sets of every table.
inline Pool descriptorPool(VkDevice d, std::initializer_list<SceneTable> tables, unsigned each,
                           VkDescriptorType frame = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
    using enum rhi::BindingAccess;
    std::vector<VkDescriptorPoolSize> sizes;
    for (const auto access : {uniform, storageRead, sample, sampler}) {
        unsigned count = 0;
        for (const auto& table : tables)
            count += table.count(access) * each;
        if (count)
            sizes.push_back({access == uniform ? frame : descriptorType(access), count});
    }
    return descriptorPool(d, unsigned(tables.size()) * each, sizes);
}

// A resource of another kind than the shader declares fails to compile.
template<Reads what>
void bindTo(VkDevice d, VkDescriptorSet set, const Buffer& buffer) {
    constexpr auto slot = passes::scene::row(what).slot;
    static_assert(slot.access == rhi::BindingAccess::uniform || slot.access == rhi::BindingAccess::storageRead);
    bindBuffer(d, set, slot.number, descriptorType(slot.access), buffer);
}
template<Reads what>
void bindTo(VkDevice d, VkDescriptorSet set, const EffectContext::Source& piece) {
    constexpr auto slot = passes::scene::row(what).slot;
    static_assert(slot.access == rhi::BindingAccess::uniform || slot.access == rhi::BindingAccess::storageRead);
    bindBuffer(d, set, slot.number, {piece.buffer, piece.offset, piece.bytes}, descriptorType(slot.access));
}
template<Reads what>
void bindTo(VkDevice d, VkDescriptorSet set, VkImageView view) {
    static_assert(passes::scene::row(what).slot.access == rhi::BindingAccess::sample);
    bindTexture(d, set, passes::scene::row(what).slot.number, view);
}
template<Reads what>
void bindTo(VkDevice d, VkDescriptorSet set, VkSampler sampler) {
    static_assert(passes::scene::row(what).slot.access == rhi::BindingAccess::sampler);
    bindSampler(d, set, passes::scene::row(what).slot.number, sampler);
}

// Appends copies of the entries in `table` from another set.
inline void borrow(std::vector<VkCopyDescriptorSet>& copies, const SceneTable& table, VkDescriptorSet to, VkDescriptorSet from = {}) {
    table.each([&](const auto& row) {
        VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
        copy.srcSet = from;
        copy.dstSet = to;
        copy.srcBinding = copy.dstBinding = row.slot.number;
        copy.descriptorCount = 1;
        copies.push_back(copy);
    });
}
} // namespace raysynapse::gpu::vk
