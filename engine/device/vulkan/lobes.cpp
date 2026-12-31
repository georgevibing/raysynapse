// SPDX-License-Identifier: MIT
#include "lobes.hpp"
#include "../lobe-packing.hpp"
#include "../../render/bindings.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr unsigned countMaps = 6;

} // namespace

LobeMaps::LobeMaps(Context& ctx, const render::Scene& scene, const TextureSet& textures, const Config& config,
                   const LobeMaps* previous) {
    const auto d = ctx.device;
    std::array<Slot, countMaps> bindings{};
    for (unsigned i = 0; i < countMaps; ++i)
        bindings[i] = {i, texture, fragment};
    layout = descriptorLayout(d, bindings);
    const auto maps = render::boundLobeMaps(scene);
    if (maps.empty())
        return;
    if (maps.size() > UINT32_MAX / countMaps)
        throw std::invalid_argument("Too many materials for Vulkan lobe descriptors");
    const auto fallback = render::plainLobeMaps(scene);
    const auto source = [&](int id) { return id < 0 ? nullptr : &scene.textures.at(size_t(id)); };
    for (const auto& material : scene.materials) {
        const auto& l = material.lobes;
        if (l.active() && (!detail::packable(source(l.sheenColourMap), source(l.sheenRoughnessMap)) ||
                           !detail::packable(source(l.specularColourMap), source(l.specularMap)))) {
            packed = false;
            break;
        }
    }

    // Keep an upload when both original views survived the edit. The staging
    // batch contains just changed pairs, never downsampled or recompressed.
    std::vector<render::Texture> made;
    std::vector<Pair*> uploads;
    const auto view = [&](int id) { return id < 0 ? VkImageView{} : textures.images.at(size_t(id)).view(); };
    const auto combine = [&](int first, int second, bool coat) -> const Pair* {
        const auto key = std::tuple{coat, first, second};
        auto [where, added] = pairs.try_emplace(key);
        auto& next = where->second;
        if (!added)
            return &next;
        next.first = view(first);
        next.second = view(second);
        if (previous) {
            const auto prior = previous->pairs.find(key);
            if (prior != previous->pairs.end() && prior->second.first == next.first &&
                prior->second.second == next.second)
                next.image = prior->second.image;
        }
        if (!next.image) {
            made.push_back(coat ? detail::packCoatPair(*source(first), *source(second))
                                : detail::packLobePair(source(first), source(second)));
            uploads.push_back(&next);
        }
        return &next;
    };
    struct Map {
        unsigned id{};
        const Pair* pair{};
    };
    std::vector<std::array<Map, countMaps>> rows(maps.size());
    for (size_t m = 0; m < maps.size(); ++m) {
        const auto& l = scene.materials[m].lobes;
        const auto& ids = l.active() ? maps[m] : fallback;
        auto& row = rows[m];
        if (!packed) {
            for (unsigned i = 0; i < countMaps; ++i)
                row[i].id = ids[i];
            coatMapsLimited |=
                l.active() && (l.coatMap >= 0 || l.coatRoughnessMap >= 0 || l.coatNormalMap >= 0);
            continue;
        }
        row[0].id = ids[0];
        row[1].id = ids[1];
        row[2].id = ids[3];
        row[3].id = ids[5];
        row[4].id = ids[6];
        row[5].id = ids[8];
        if (!l.active())
            continue;
        if (l.sheenColourMap != l.sheenRoughnessMap)
            row[1].pair = combine(l.sheenColourMap, l.sheenRoughnessMap, false);
        if (l.specularColourMap != l.specularMap)
            row[3].pair = combine(l.specularColourMap, l.specularMap, false);
        if (l.coatMap < 0)
            row[4].id = ids[7];
        else if (l.coatRoughnessMap >= 0 && l.coatMap != l.coatRoughnessMap) {
            if (detail::coatPackable(source(l.coatMap), source(l.coatRoughnessMap)))
                row[4].pair = combine(l.coatMap, l.coatRoughnessMap, true);
            else {
                coatMapsLimited = true;
                row[4].id = fallback[6];
                row[5].id = fallback[8];
            }
        }
    }
    if (!made.empty()) {
        const TextureSet batch(ctx, std::span<const render::Texture>(made), config);
        for (size_t i = 0; i < uploads.size(); ++i)
            uploads[i]->image = batch.images[i].texture;
    }
    pool = descriptorPool(d, unsigned(rows.size()), {{texture, countMaps * unsigned(rows.size())}});
    sets.reserve(rows.size());
    for (const auto& row : rows) {
        const auto set = allocate(d, pool, layout);
        for (unsigned i = 0; i < countMaps; ++i) {
            const auto& map = row[i];
            bindTexture(d, set, i, map.pair ? map.pair->image->view : textures.images.at(map.id).view());
        }
        sets.push_back(set);
    }
}

CopySets::CopySets(Context& ctx, VkDescriptorSetLayout layout, std::span<const Slot> slots, Picture made,
                   const std::array<Image, 2>* history)
    : picture(std::move(made)), device(ctx.device) {
    const bool seen = bool(picture.distance.view);
    const unsigned count = (seen ? 2u : 1u) * (history ? 2u : 1u), copied = unsigned(slots.size()) * count;
    pool = descriptorPool(device, count, {{uniform, count}, {texture, copied}, {storage, copied}, {filter, copied}});
    if (history)
        travel = {(*history)[0].view, (*history)[1].view};
    // Bits select the two optional replacements. Keep distinct sets so an
    // earlier draw still sees its own descriptors when another follows.
    for (unsigned variant = 0; variant < sets.size(); ++variant) {
        const bool glass = (variant & 2) != 0, behind = (variant & 1) != 0;
        if ((glass && !history) || (behind && !seen))
            continue;
        const auto group = sets[variant] = allocate(device, pool, layout);
        bindTexture(device, group, 18, picture.colour.view);
        if (behind)
            bindTexture(device, group, 19, picture.distance.view);
        for (const auto& slot : slots) {
            if (slot.binding == 18 || (behind && slot.binding == 19) || (glass && slot.binding == 14))
                continue;
            VkCopyDescriptorSet c{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
            c.dstSet = group;
            c.srcBinding = c.dstBinding = slot.binding;
            c.descriptorCount = 1;
            copies.push_back(c);
        }
    }
}

void CopySets::prepare(VkDescriptorSet scene, unsigned write, bool reflecting) {
    glassy = reflecting && travel[0];
    for (unsigned i = 2; glassy && i < sets.size(); ++i)
        if (sets[i])
            bindTexture(device, sets[i], 14, travel.at(write));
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
} // namespace engine::gpu::vk
