// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "geometry.hpp"
#include "material.hpp"

namespace engine::gpu::vk {
// The programs that draw a shape as a shadow page sees it, into the marks of passes/outline.hpp.
class OutlineMarks {
  public:
    OutlineMarks(Context&, const Config&, const Quality&, const Geometry&, VkSampler, VkRenderPass);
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
