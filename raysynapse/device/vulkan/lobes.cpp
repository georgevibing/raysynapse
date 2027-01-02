// SPDX-License-Identifier: MIT
#include "lobes.hpp"
#include "scene-table.hpp"

namespace raysynapse::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
} // namespace

LobeMaps::LobeMaps(Context& ctx, const render::Scene& scene, detail::LobePlan wanted, const TextureSet& textures,
                   const Config& config, const LobeMaps* previous)
    : plan(std::move(wanted)) {
    const auto d = ctx.device;
    constexpr auto count = unsigned(detail::LobePlan::PLACES);
    std::array<Slot, count> bindings{};
    for (unsigned i = 0; i < count; ++i)
        bindings[i] = {i, texture, fragment};
    layout = descriptorLayout(d, bindings);
    if (plan.rows.empty())
        return;
    // All maps share one staging batch.
    shared = Shared(plan, previous ? previous->shared : Shared(), [&](unsigned map) { return textures.images.at(map).view(); },
                    [&](std::span<const detail::LobePlan::Pair> pairs) {
        std::vector<render::Texture> texels;
        for (const auto& pair : pairs)
            texels.push_back(plan.together(scene, pair));
        std::vector<std::shared_ptr<const Image>> made;
        for (const auto& image : TextureSet(ctx, std::span<const render::Texture>(texels), config).images)
            made.push_back(image.texture);
        return made;
    });
    const auto materials = unsigned(plan.rows.size());
    pool = descriptorPool(d, materials, {{texture, count * materials}});
    sets.reserve(materials);
    for (const auto& row : plan.rows) {
        const auto set = sets.emplace_back(allocate(d, pool, layout));
        for (unsigned i = 0; i < count; ++i)
            bindTexture(d, set, i, row[i].pair < 0 ? textures.images.at(row[i].map).view() : shared.at(plan.pairs[size_t(row[i].pair)])->view);
    }
}

CopySets::CopySets(Context& ctx, VkDescriptorSetLayout layout, const SceneTable& table, Picture made,
                   const std::array<Image, 2>* history)
    : picture(std::move(made)), device(ctx.device) {
    const bool seen = bool(picture.distance.view);
    pool = descriptorPool(device, {table}, (seen ? 2u : 1u) * (history ? 2u : 1u));
    if (history)
        travel = {(*history)[0].view, (*history)[1].view};
    // Bits select the two optional replacements. Keep distinct sets so an
    // earlier draw still sees its own descriptors when another follows.
    for (unsigned variant = 0; variant < sets.size(); ++variant) {
        const bool glass = (variant & 2) != 0, behind = (variant & 1) != 0;
        if ((glass && !history) || (behind && !seen))
            continue;
        const auto group = sets[variant] = allocate(device, pool, layout);
        bindTo<Reads::sceneColour>(device, group, picture.colour.view);
        auto rest = table.without({Reads::sceneColour});
        if (behind) {
            bindTo<Reads::reflectedMotion>(device, group, picture.distance.view);
            rest = rest.without({Reads::reflectedMotion});
        }
        if (glass) // Changes every frame.
            rest = rest.without({Reads::reflectionImage});
        borrow(copies, rest, group);
    }
}

void CopySets::prepare(VkDescriptorSet scene, unsigned write, bool reflecting) {
    glassy = reflecting && travel[0];
    for (unsigned i = 2; glassy && i < sets.size(); ++i)
        if (sets[i])
            bindTo<Reads::reflectionImage>(device, sets[i], travel.at(write));
    for (auto& c : copies)
        c.srcSet = scene;
    vkUpdateDescriptorSets(device, 0, nullptr, unsigned(copies.size()), copies.data());
}

VkDescriptorSet CopySets::set(bool glass, bool behind) const {
    const auto result = sets[(glass && glassy ? 2u : 0u) + (behind ? 1u : 0u)];
    if (!result)
        throw std::logic_error("Vulkan scene copy missing the requested depth or motion variant");
    return result;
}
} // namespace raysynapse::gpu::vk
