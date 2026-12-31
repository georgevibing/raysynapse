// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "graphics.hpp"
#include "../passes/scene-copy.hpp"
#include "../passes/scene-table.hpp"
#include "../transport.hpp"
#include <map>
#include <tuple>

namespace engine::gpu::vk {
// Six textures fit beside the camera and material groups even with shadow
// pages. Choose the shader variant for the whole scene at each edit.
class LobeMaps {
  public:
    LobeMaps(Context&, const render::Scene&, const TextureSet&, const Config&,
             const LobeMaps* previous = nullptr);
    SetLayout layout;
    std::vector<VkDescriptorSet> sets;
    bool packed = true, coatMapsLimited = false;

  private:
    struct Pair {
        VkImageView first{}, second{};
        std::shared_ptr<const Image> image;
    };
    std::map<std::tuple<bool, int, int>, Pair> pairs;
    Pool pool;
};

// The scene sets of a camera for surfaces that sample the copy of the solid scene: its picture, its distance, and the
// motion that was copied for glass with reflections.
class CopySets {
  public:
    using Picture = passes::transparency::SceneCopy<EffectContext>::Picture;
    // `history` keeps the copied motion. Without it glass takes the motion that the scene has bound.
    CopySets(Context&, VkDescriptorSetLayout, const passes::scene::SceneTable&, Picture, const std::array<Image, 2>* history);
    // Before the view records. `scene` is its set of this frame, and `write` the image of its history that the resolve writes.
    void prepare(VkDescriptorSet scene, unsigned write, bool reflecting);
    [[nodiscard]] VkDescriptorSet set(bool glass, bool behind) const;
    [[nodiscard]] bool paired() const { return glassy; }
    const Picture picture;

  private:
    VkDevice device;
    Pool pool;
    std::array<VkDescriptorSet, 4> sets{};
    std::array<VkImageView, 2> travel{};
    std::vector<VkCopyDescriptorSet> copies;
    bool glassy = false;
};
} // namespace engine::gpu::vk
