// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/pictures.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
// Shared by all raster profiles and scene replacements. Group 2 of host surface programs has them at 5 and 6, after the
// layers of a terrain material. See material.slang.
class Pictures : public passes::Pictures<EffectContext> {
  public:
    Pictures(Context&, EffectContext&, std::span<const HostPicture>);
    static constexpr unsigned FIRST = 5;
    SetLayout layout;
    VkDescriptorSet set{};

  private:
    Pool pool;
};
} // namespace engine::gpu::vk
