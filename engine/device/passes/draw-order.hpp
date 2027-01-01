// SPDX-License-Identifier: MIT
#pragma once

#include "../../render/scene.hpp"
#include <algorithm>
#include <cstddef>
#include <span>
#include <tuple>
#include <vector>

namespace engine::gpu::passes {

// Puts the draws of one material next to each other, and the materials of one program too, so that a recorder binds each
// once and can join its draws. Only for a pass that keeps the nearest depth and nothing else, because the order does not
// change that. Draws of one material keep their order, and with it the runs of copies. One for each thread. Its memory
// grows with the largest scene and list and is kept.
class DrawOrder {
  public:
    // `ids` in groups, valid until the next call. `ids` itself for a short list, with Scene::preserveOpaqueOrder and for a
    // number outside the scene, which the loop over the draws reports.
    [[nodiscard]] std::span<const unsigned> group(std::span<const unsigned> ids, std::span<const render::Draw> draws,
                                                  const render::Scene& scene) {
        if (ids.size() < kFewest || scene.preserveOpaqueOrder)
            return ids;
        reserve(ids.size(), scene.materials.size());
        const bool known = count(ids, draws, scene.materials.size());
        if (known)
            place(ids, draws, scene.materials);
        for (const auto material : used_)
            places_[material] = 0;
        return known ? std::span<const unsigned>(ordered_) : ids;
    }

  private:
    static constexpr std::size_t kFewest = 32; // A choice. Grouping a shorter list saves only a few calls.

    // All memory, before anything counts. A failed allocation then leaves no count behind.
    void reserve(std::size_t ids, std::size_t materials) {
        used_.clear();
        used_.reserve(materials);
        if (places_.size() < materials)
            places_.resize(materials);
        ordered_.resize(ids);
    }
    // False for a number outside the scene.
    bool count(std::span<const unsigned> ids, std::span<const render::Draw> draws, std::size_t materials) {
        for (const auto id : ids) {
            if (id >= draws.size() || draws[id].material >= materials)
                return false;
            const auto material = draws[id].material;
            if (!places_[material])
                used_.push_back(material);
            ++places_[material];
        }
        return true;
    }
    void place(std::span<const unsigned> ids, std::span<const render::Draw> draws, std::span<const render::Material> materials) {
        std::ranges::sort(used_, {}, [&](unsigned material) {
            const auto& of = materials[material];
            return std::tuple(of.shader, of.lobes.active(), of.doubleSided, material);
        });
        std::size_t next = 0;
        for (const auto material : used_) {
            const auto many = places_[material];
            places_[material] = next;
            next += many;
        }
        for (const auto id : ids) {
            auto& at = places_[draws[id].material];
            ordered_[at] = id;
            ++at;
        }
    }

    std::vector<std::size_t> places_; // For each material its count, then the place of its next draw. Zero between calls.
    std::vector<unsigned> used_, ordered_;
};

} // namespace engine::gpu::passes
