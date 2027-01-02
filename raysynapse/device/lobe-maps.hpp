// SPDX-License-Identifier: MIT
#pragma once

#include "../render/bindings.hpp"
#include "lobe-packing.hpp"
#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace raysynapse::gpu::detail {

// Map bindings of the materials of a scene for Quality::lobes where a program has six map slots, as on Vulkan and in a
// browser. Two maps of a material then share an image, without resampling. When some pair cannot share, the whole scene
// draws its lobes with other programs, which have a slot for each of the first six maps and none for the maps of a
// coat.
struct LobePlan {
    static constexpr std::size_t PLACES = 6;
    struct Pair {
        int first, second; // Maps of the scene. One of them may be missing.
        bool coat;         // Strength and roughness of a coat. Otherwise a colour and what belongs in its alpha.
        auto operator<=>(const Pair&) const = default;
    };
    struct Place {
        unsigned map = 0; // Of the scene.
        int pair = -1;    // Instead of it one of `pairs`.
        bool operator==(const Place&) const = default;
    };
    using Row = std::array<Place, PLACES>;
    bool packed = true;
    bool coatsLimited = false; // Some coat uses constant values, because there is no slot for its maps.
    std::vector<Pair> pairs;
    std::vector<Row> rows; // Of each material.
    Row plain{};           // Of one without lobes.
    bool operator==(const LobePlan&) const = default;

    LobePlan() = default;
    // After render::bindLobeMaps. Refuses a map that is not in the scene.
    explicit LobePlan(const render::Scene& scene) : packed(packs(scene)) {
        const auto maps = render::boundLobeMaps(scene);
        const auto none = render::plainLobeMaps(scene);
        for (const auto& m : scene.materials)
            asked.push_back(asks(m));
        const auto single = [&](const render::LobeMaps& of) -> Row {
            if (packed)
                return {{{of[0]}, {of[1]}, {of[3]}, {of[5]}, {of[6]}, {of[8]}}};
            return {{{of[0]}, {of[1]}, {of[2]}, {of[3]}, {of[4]}, {of[5]}}};
        };
        plain = single(none);
        std::map<Pair, int> known;
        const auto share = [&](Place& place, const Pair& pair) {
            const auto [at, added] = known.try_emplace(pair, int(pairs.size()));
            if (added)
                pairs.push_back(pair);
            place.pair = at->second;
        };
        rows.reserve(maps.size());
        for (std::size_t m = 0; m < maps.size(); ++m) {
            const auto& l = scene.materials[m].lobes;
            auto& row = rows.emplace_back(l.active() ? single(maps[m]) : plain);
            if (!l.active())
                continue;
            if (!packed) {
                coatsLimited |= l.coatMap >= 0 || l.coatRoughnessMap >= 0 || l.coatNormalMap >= 0;
                continue;
            }
            // One image for both binds as it is.
            if (l.sheenColourMap != l.sheenRoughnessMap)
                share(row[1], {l.sheenColourMap, l.sheenRoughnessMap, false});
            if (l.specularColourMap != l.specularMap)
                share(row[3], {l.specularColourMap, l.specularMap, false});
            if (l.coatMap < 0)
                row[4] = {maps[m][7]};
            else if (l.coatRoughnessMap >= 0 && l.coatMap != l.coatRoughnessMap) {
                if (coatPackable(texture(scene, l.coatMap), texture(scene, l.coatRoughnessMap)))
                    share(row[4], {l.coatMap, l.coatRoughnessMap, true});
                else
                    row[4] = plain[4], row[5] = plain[5], coatsLimited = true;
            }
        }
    }
    [[nodiscard]] static bool packs(const render::Scene& scene) {
        return std::ranges::all_of(scene.materials, [&](const auto& m) {
            const auto& l = m.lobes;
            return !l.active() || (packable(texture(scene, l.sheenColourMap), texture(scene, l.sheenRoughnessMap)) &&
                                   packable(texture(scene, l.specularColourMap), texture(scene, l.specularMap)));
        });
    }
    // The texels that a pair shares.
    [[nodiscard]] static render::Texture together(const render::Scene& scene, const Pair& pair) {
        const auto* const first = texture(scene, pair.first);
        const auto* const second = texture(scene, pair.second);
        return pair.coat ? packCoatPair(*first, *second) : packLobePair(first, second);
    }
    // Whether each material still names the maps that it had. The plan then stays as it is, unless an image is another one.
    // Never for a scene that a new plan refuses, also where the material with the wrong map has no lobes.
    [[nodiscard]] bool serves(const render::Scene& scene) const {
        const auto there = [images = int(scene.textures.size())](int map) { return map >= -1 && map < images; };
        return std::ranges::equal(scene.materials, asked, {}, asks) &&
               std::ranges::all_of(scene.materials, [&](const auto& m) { return std::ranges::all_of(m.lobes.maps(), there); });
    }
    // Whether some material shows one of the maps that `changed` names.
    [[nodiscard]] bool reads(auto&& changed) const {
        return std::ranges::any_of(rows, [&](const Row& row) {
                   return std::ranges::any_of(row, [&](const Place& place) { return place.pair < 0 && changed(place.map); });
               }) ||
               std::ranges::any_of(pairs, [&](const Pair& pair) {
                   return (pair.first >= 0 && changed(unsigned(pair.first))) || (pair.second >= 0 && changed(unsigned(pair.second)));
               });
    }
    // Whether this only adds materials without lobes to an earlier plan, so that what they bind is there.
    [[nodiscard]] bool extends(const LobePlan& old) const {
        return packed == old.packed && pairs == old.pairs && plain == old.plain && rows.size() >= old.rows.size() &&
               std::equal(old.rows.begin(), old.rows.end(), rows.begin()) &&
               std::all_of(rows.begin() + std::ptrdiff_t(old.rows.size()), rows.end(), [&](const Row& row) { return row == plain; });
    }

  private:
    using Asked = decltype(render::MaterialLobes{}.maps());
    [[nodiscard]] static Asked asks(const render::Material& m) {
        Asked none;
        none.fill(-1);
        return m.lobes.active() ? m.lobes.maps() : none;
    }
    std::vector<Asked> asked; // By each material.
    [[nodiscard]] static const render::Texture* texture(const render::Scene& scene, int map) {
        return map < 0 ? nullptr : &scene.textures.at(std::size_t(map));
    }
};

// The images of the pairs. `View` identifies the image of a map in the scene. An identifier must not be reused while
// this exists: a browser keeps the image through it, and Vulkan creates the next images before it releases the old
// ones.
template<class View, class Image>
class LobeImages {
  public:
    LobeImages() = default;
    // An image of `old` stays while both of its maps do. `make` gets the other pairs and returns an image for each of them.
    LobeImages(const LobePlan& plan, const LobeImages& old, auto&& view, auto&& make) {
        const auto shown = [&](int map) { return map < 0 ? View{} : View(view(unsigned(map))); };
        std::vector<LobePlan::Pair> missing;
        for (const auto& pair : plan.pairs) {
            Entry next{shown(pair.first), shown(pair.second), {}};
            if (const auto kept = old.images.find(pair); kept != old.images.end() && kept->second.first == next.first && kept->second.second == next.second)
                next.image = kept->second.image;
            else
                missing.push_back(pair);
            images.emplace(pair, std::move(next));
        }
        if (missing.empty())
            return;
        auto made = make(std::span<const LobePlan::Pair>(missing));
        for (std::size_t i = 0; i < missing.size(); ++i)
            images.at(missing[i]).image = std::move(made.at(i));
    }
    [[nodiscard]] const Image& at(const LobePlan::Pair& pair) const { return images.at(pair).image; }

  private:
    struct Entry {
        View first, second;
        Image image;
    };
    std::map<LobePlan::Pair, Entry> images;
};

} // namespace raysynapse::gpu::detail
