// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/reflection-trace.hpp"
#include "../passes/scene-table.hpp"
#include "../passes/view-plan.hpp"
#include "../transport.hpp"
#include "effects.hpp"
#include "light-surfaces.hpp"
#include "scene-view.hpp"
#include <optional>

namespace raysynapse::gpu::vk {
// Parts of the reflections that use scene programs. Front surfaces draw into the regular scene attachments, and a
// mirrored camera into its own. ../passes/reflection-trace.hpp traces the rays before the current view is shaded.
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
    [[nodiscard]] const Trace& tracing() const noexcept { return trace; }

    class Camera {
      public:
        Camera(Context&, EffectContext&, const ReflectionPass&, VkExtent2D, bool reserveMirror);
        [[nodiscard]] bool hasMirror() const noexcept { return bool(drawn); }
        void prepare(ReflectionPass&, const passes::view::Prepared<detail::Constants>&, const detail::Mirror&, VkDescriptorSet sceneSet, unsigned flight);
        [[nodiscard]] const passes::reflection::History& before() const { return view.past; }
        [[nodiscard]] EffectContext::Source reflected(const EffectContext& gpu) const { return gpu.source(view.result); }
        [[nodiscard]] bool reusesHistory() const noexcept { return attempt.usable; }
        // The mirrored view, for draws with this layout. At reduced quality or with an upscaler it uses only the upper
        // left part of the images. The clear covers them completely, because the smaller mips span the whole image.
        [[nodiscard]] ScenePlace mirror(const ReflectionPass& pass, VkPipelineLayout layout, unsigned flight, const detail::Mirror& plane) const {
            return {pass.scenePass, drawn->frame, drawn->a.extent, layout, pass.mirrorSets[flight], 2, pass.reversed ? 0.f : 1.f, {plane.size.x, plane.size.y}};
        }
        [[nodiscard]] Trace::View& traced() noexcept { return view; }
        [[nodiscard]] Trace::Loans::Mirror lend(const EffectContext& gpu, const ReflectionPass& pass) const {
            return {{gpu.source(drawn->a)}, {gpu.source(drawn->b)}, gpu.source(pass.mirrorFrame[gpu.flight()]), {}};
        }
        // Call after the trace. The next scene pass reuses the images and the depth of the front surfaces.
        static void rest(VkCommandBuffer);
        void submitted() noexcept { Trace::submitted(view, attempt); }

      private:
        Trace::View view;
        // Of a mirrored camera. It is clipped to the selected plane. Reduced tiers can use a smaller viewport.
        std::optional<LightSurfaces> drawn;
        // For the frame being recorded.
        passes::reflection::Trace attempt;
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
} // namespace raysynapse::gpu::vk
