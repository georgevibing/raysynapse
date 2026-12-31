// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/reflection-trace.hpp"
#include "../passes/scene-table.hpp"
#include "../passes/view-plan.hpp"
#include "../transport.hpp"
#include "effects.hpp"
#include "light-surfaces.hpp"
#include <optional>

namespace engine::gpu::vk {
// The part of the reflections that draws with the programs of the scene. The front surfaces go into the ordinary scene
// attachments, and a mirrored camera into its own. ../passes/reflection-trace.hpp follows the rays before the current
// view is lit.
class ReflectionPass {
  public:
    using Trace = passes::reflection::TracePass<EffectContext>;
    static constexpr unsigned flights = Context::maxFlights;
    ReflectionPass(Context&, EffectContext&, const Quality&, VkImageView empty, VkDescriptorSetLayout sceneBindings,
                   std::span<const VkDescriptorSet, flights> scenes, const passes::scene::SceneTable&, VkRenderPass,
                   VkFormat depthType, VkImageUsageFlags depthUsage);
    std::array<VkDescriptorSet, flights> surfaceSets{}, mirrorSets{};
    [[nodiscard]] VkDeviceSize mirrorBytes(unsigned width, unsigned height) const noexcept;
    [[nodiscard]] bool mirrors() const noexcept { return mirrored; }
    [[nodiscard]] bool blends() const noexcept { return resolves; }

    class Camera {
      public:
        Camera(Context&, EffectContext&, const ReflectionPass&, VkExtent2D, bool reserveMirror);
        [[nodiscard]] bool hasMirror() const noexcept { return bool(drawn); }
        void prepare(ReflectionPass&, const render::Perspective&, const Effects&, const passes::view::Prepared<detail::Constants>&,
                     bool accumulating, bool wet, VkExtent2D viewport, const detail::Mirror&, VkDescriptorSet sceneSet, unsigned flight);
        [[nodiscard]] const passes::reflection::History& before() const { return view.past; }
        [[nodiscard]] EffectContext::Source reflected(const EffectContext& gpu) const { return gpu.source(view.result); }
        [[nodiscard]] bool reusesHistory() const noexcept { return attempt.usable; }
        void beginMirror(const ReflectionPass&, VkCommandBuffer, const detail::Mirror&) const;
        // With the front surfaces and the picture before.
        void encode(EffectContext&, const ReflectionPass&, VkCommandBuffer, Trace::Loans, unsigned write);
        void submitted() noexcept { Trace::submitted(view, attempt); }

      private:
        Trace::View view;
        // Of a mirrored camera. It is clipped to the selected plane. Reduced tiers can use a smaller viewport.
        std::optional<LightSurfaces> drawn;
        // Of the frame that is being recorded.
        passes::reflection::Trace attempt;
        detail::ReflectionConstants constants{};
        bool planar = false;
    };

  private:
    VkDevice device;
    VkImageView blank;
    VkRenderPass scenePass;
    VkFormat depthFormat;
    VkSampleCountFlagBits samples;
    VkImageUsageFlags depthUsage;
    bool reversed, mirrored, resolves;
    std::array<Buffer, flights> surfaceFrame, mirrorFrame;
    Pool pool;
    std::array<std::vector<VkCopyDescriptorSet>, flights> copies;
    Trace trace;
};
} // namespace engine::gpu::vk
