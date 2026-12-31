// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "geometry.hpp"
#include "material.hpp"

namespace engine::gpu::vk {
// The programs that draw as a shadow page sees it, into the open marks of a shared effect: the shapes of passes/outline.hpp and
// what keeps rain away in passes/falling.hpp.
class PageMarks {
  public:
    // `quality.lobes`: glass is a caster of its own. `numbers`: each draw leaves its number in the stencil.
    PageMarks(Context&, const Config&, const Quality&, const Geometry&, VkSampler, VkRenderPass, VkSampleCountFlagBits, bool numbers);
    // The last submission of this flight has completed, so its set can change.
    void bind(VkDevice, VkCommandBuffer, unsigned flight, const EffectContext::Source& page, const Buffer& instances) const;
    Layout layout;
    MaterialPass programs;

  private:
    SetLayout bindings;
    Pool pool;
    std::array<VkDescriptorSet, Context::maxFlights> sets{};
};
} // namespace engine::gpu::vk
