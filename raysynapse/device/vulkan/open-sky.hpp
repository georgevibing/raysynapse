// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "../passes/open-sky.hpp"
#include "../pipeline.hpp"
#include "../upscaling/cloud-inputs.hpp"

namespace raysynapse::gpu::vk {

// Quality::openSky of the Vulkan Pipeline: the Vulkan parts of passes/open-sky.hpp. Only one frame is in flight at a
// time.
class OpenSkyPass : public passes::sky::OpenSky<EffectContext> {
    using Shared = passes::sky::OpenSky<EffectContext>;

  public:
    OpenSkyPass(Context&, EffectContext&, const Quality&, const EffectContext::SceneLayout& scene);
    // Takes over the attachments of a new camera, whose own sky gets the old ones. Requires an idle queue.
    void adopt(OpenSkyPass& camera) noexcept;
    void plan(unsigned slot, const render::OpenSky&, const render::Perspective&, detail::SkyWork::Inputs,
              const vk::Image& colour, const vk::Image& motion, const vk::Image& depth);
    // Same as passes::sky::OpenSky. Afterwards every stage can read the tables and the light.
    void record(EffectContext&, EffectContext::Recorder&);
    void farAir(EffectContext&, EffectContext::Recorder&, const EffectContext::Lent& air, const detail::AirTable&);
    // Bind scene set 0 before drawing the sky, including in the mirror.
    void draw(VkCommandBuffer, bool mirrored = false);
    void over(VkCommandBuffer, VkDescriptorSet scene);
    using CloudInputs = upscaling::CloudInputs<EffectContext::Source, EffectContext::Source>;
    [[nodiscard]] CloudInputs cloudInputs() const;

  private:
    Context& context;
    EffectContext& effects;
    EffectContext::SceneLayout scene;
    Pass overlay;
    Framebuffer frame;
    VkExtent2D viewport{};
    EffectContext::Source depth, tested; // Depth of this frame, where clouds end: `depth` for shaders, `tested` for shaders while the pass also tests against it.
};
} // namespace raysynapse::gpu::vk
