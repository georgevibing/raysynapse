// SPDX-License-Identifier: MIT
#include "terrain.hpp"
#include "pictures.hpp"

namespace raysynapse::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
} // namespace

TerrainLayers::TerrainLayers(Context& context, EffectContext& effects, const Pictures* host, bool forceUncompressed) : device(context.device) {
    auto readable = support(context);
    readable.forceUncompressed = forceUncompressed;
    create(effects, readable);
    std::vector<vk::Slot> bindings;
    for (unsigned i = 0; i < 4; ++i)
        bindings.push_back({i, texture, fragment});
    bindings.push_back({4, storage, fragment});
    for (unsigned i = 0; host && i < maxHostPictures; ++i)
        bindings.push_back({5 + i, texture, fragment});
    layout = descriptorLayout(device, bindings);
    pool = descriptorPool(device, SLOTS, {{texture, SLOTS * unsigned(bindings.size() - 1)}, {storage, SLOTS}});
    for (auto& set : sets) {
        set = allocate(device, pool, layout);
        if (!host)
            continue;
        const VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, host->set, 5, 0, set, 5, 0, maxHostPictures};
        vkUpdateDescriptorSets(device, 0, nullptr, 1, &copy);
    }
    show(effects, 0);
}

uint64_t TerrainLayers::place(EffectContext& effects, unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    const auto bytes = Layers::place(effects, material, slot, pack);
    show(effects, slot + 1);
    return bytes;
}

void TerrainLayers::show(const EffectContext& effects, unsigned slot) {
    const auto shown = sources(effects, slot);
    for (unsigned i = 0; i < 4; ++i)
        bindTexture(device, sets[slot], i, shown[i].view);
    bindBuffer(device, sets[slot], 4, {shown[4].buffer, 0, VK_WHOLE_SIZE});
}
} // namespace raysynapse::gpu::vk
