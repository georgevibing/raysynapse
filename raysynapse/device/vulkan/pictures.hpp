// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/pictures.hpp"
#include "effects.hpp"

namespace raysynapse::gpu::vk {
// Shared by all raster profiles and scene replacements. Host surface shaders read them from set 2, bindings 5 and 6,
// after the layers of a terrain material. See material.slang.
class Pictures : public passes::Pictures<EffectContext> {
  public:
    Pictures(Context&, EffectContext&, std::span<const HostPicture>);
    static constexpr unsigned FIRST = 5;
    SetLayout layout;
    VkDescriptorSet set{};

  private:
    Pool pool;
};
} // namespace raysynapse::gpu::vk
