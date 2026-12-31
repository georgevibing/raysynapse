// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "geometry.hpp"
#include "scene-programs.hpp"
#include "scene-view.hpp"

namespace engine::gpu::vk {
// The programs that draw as a shadow page sees it, into the open marks of a shared effect: the shapes of passes/outline.hpp and
// what keeps rain away in passes/falling.hpp.
class PageMarks {
  public:
    // `look`: rhi::Look::marks, or page. `quality.lobes`: glass is a caster of its own.
    PageMarks(Context&, const Config&, const Quality&, const Geometry&, VkSampler, VkRenderPass, rhi::Look look);
    // The last submission of this flight has completed, so its set can change.
    void bind(VkDevice, VkCommandBuffer, unsigned flight, const EffectContext::Source& page, const Buffer& instances) const;
    // passes::scene::SceneView for open marks. `list` has no clusters. `lobes`: glass lets light through.
    [[nodiscard]] auto view(const SceneFrame& frame, const passes::SceneDraws& list, bool lobes) const {
        return SceneView(frame, list, [](const rhi::Opening&) { return ScenePlace{}; }, // The effect has opened the place.
                         [this, lobes](rhi::Look look) { return SceneLook{&programs, look, {}, lobes}; });
    }

  private:
    Layout layout;
    ScenePrograms programs;
    SetLayout bindings;
    Pool pool;
    std::array<VkDescriptorSet, Context::maxFlights> sets{};
};
} // namespace engine::gpu::vk
