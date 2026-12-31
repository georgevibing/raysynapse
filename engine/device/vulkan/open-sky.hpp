// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"
#include "../pipeline.hpp"
#include "../sky-work.hpp"
#include "../upscaling/cloud-inputs.hpp"

namespace engine::gpu::vk {
class EffectContext;

class OpenSkyPass {
  public:
    OpenSkyPass(Context&, EffectContext&, const Config&, const Quality&, VkRenderPass scenePass, VkDescriptorSetLayout scene);
    ~OpenSkyPass();
    // Same device and sky, new raster attachments. Requires an idle queue.
    void retain(OpenSkyPass& previous) noexcept;
    void plan(unsigned slot, const render::OpenSky&, const render::Perspective&, detail::SkyWork::Inputs,
              const Image& colour, const Image& motion, const Image& depth);
    // Generate the tables and the light shared by all later consumers.
    void encode(VkCommandBuffer);
    void farAir(VkCommandBuffer, const Buffer& air, const detail::AirTable&);
    // Bind scene set 0 before drawing the sky, including in the mirror.
    void draw(VkCommandBuffer, bool mirrored = false) const;
    void over(VkCommandBuffer, VkDescriptorSet scene);
    void submitted() noexcept;
    void release(unsigned slot);
    [[nodiscard]] VkImageView atlas() const;
    [[nodiscard]] const Buffer& shares() const;
    [[nodiscard]] const Buffer* shadow() const;
    [[nodiscard]] float scale() const;
    [[nodiscard]] glm::vec2 carried() const;
    [[nodiscard]] glm::vec3 lightning() const;
    [[nodiscard]] detail::FlashHead strike() const;
    [[nodiscard]] bool mayFlash() const;
    using CloudInputs = upscaling::CloudInputs<VkImageView, VkDescriptorBufferInfo>;
    [[nodiscard]] CloudInputs cloudInputs() const;
    [[nodiscard]] bool marched() const;
    [[nodiscard]] bool cloudy() const;
    [[nodiscard]] bool waits() const;
    [[nodiscard]] bool arrives(unsigned slot) const;
    [[nodiscard]] unsigned age() const;
    [[nodiscard]] uint64_t memory() const;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
