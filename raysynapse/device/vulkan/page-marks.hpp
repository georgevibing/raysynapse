// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "geometry.hpp"
#include "scene-programs.hpp"
#include "scene-view.hpp"

namespace raysynapse::gpu::vk {
// Programs that draw with the projection of a shadow page into a marking pass of a shared effect: outlines
// (passes/outline.hpp) and the rain cover of passes/falling.hpp.
class PageMarks {
  public:
    // `look`: rhi::Look::marks or page. With `quality.lobes`, transmissive surfaces have separate caster programs.
    PageMarks(Context&, const Config&, const Quality&, const Geometry&, VkSampler, VkRenderPass, rhi::Look look);
    // The last submission of this flight has completed, so its set can change.
    void bind(VkDevice, VkCommandBuffer, unsigned flight, const EffectContext::Source& page, const Buffer& instances) const;
    // passes::scene::SceneView inside an open marking pass. `list` contains no clusters. `lobes`: transmissive surfaces
    // let light through.
    [[nodiscard]] auto view(const SceneFrame& frame, const passes::SceneDraws& list, bool lobes) const {
        return SceneView(frame, list, [](const rhi::Opening&) { return ScenePlace{}; }, // The effect has opened the pass.
                         [this, lobes](rhi::Look look) { return SceneLook{&programs, look, {}, lobes}; });
    }

  private:
    Layout layout;
    ScenePrograms programs;
    SetLayout bindings;
    Pool pool;
    std::array<VkDescriptorSet, Context::maxFlights> sets{};
};
} // namespace raysynapse::gpu::vk
