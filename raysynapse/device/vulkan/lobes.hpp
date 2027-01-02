// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "graphics.hpp"
#include "../passes/scene-copy.hpp"
#include "../passes/scene-table.hpp"
#include "../lobe-maps.hpp"
#include "../transport.hpp"

namespace raysynapse::gpu::vk {
// Six textures fit beside the camera and material groups even with shadow
// pages. Choose the shader variant for the whole scene at each edit.
class LobeMaps {
  public:
    LobeMaps(Context&, const render::Scene&, detail::LobePlan, const TextureSet&, const Config&,
             const LobeMaps* previous = nullptr);
    const detail::LobePlan plan;
    SetLayout layout;
    std::vector<VkDescriptorSet> sets;

  private:
    using Shared = detail::LobeImages<VkImageView, std::shared_ptr<const Image>>;
    Shared shared;
    Pool pool;
};

// Scene sets of a camera for surfaces that sample the copy of the opaque scene: its colour, its distance, and a motion
// copy for transmissive surfaces with reflections.
class CopySets {
  public:
    using Picture = passes::transparency::SceneCopy<EffectContext>::Picture;
    // With `history`, the copied motion is stored there. Otherwise transmissive surfaces use the motion that the scene
    // binds.
    CopySets(Context&, VkDescriptorSetLayout, const passes::scene::SceneTable&, Picture, const std::array<Image, 2>* history);
    // Call before the view is recorded. `scene`: its set for this frame. `write`: the history image that the resolve
    // writes.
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
} // namespace raysynapse::gpu::vk
