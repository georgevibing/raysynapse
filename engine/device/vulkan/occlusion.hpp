// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"
#include "../transport.hpp"
#include "../passes/mixed.hpp"
#include "../passes/lighting.hpp"
#include "../passes/occlusion.hpp"

namespace engine::gpu::vk {
// The camera normally consumes its previous filtered field. On a cut,
// traced light points can supply a fresh field before the colour pass.
class Occlusion {
    SetLayout bindings, rayBindings;
    Layout layout, rayLayout;
    Sampler nearest;
    Program horizon, traced, filter;
    Program pointRays, pointSmooth, pointFilter;
    Buffer empty;

  public:
    Occlusion(Context&, const Config&, unsigned samples, bool grid, std::string_view airPrefix = {});
    class Camera {
        detail::OcclusionTrack track;
        passes::occlusion::Work work;
        passes::occlusion::Choice choice;
        Buffer uniforms, scratch;
        std::array<Buffer, 2> fields;
        Pool pool;
        std::array<VkDescriptorSet, 2> sets{};
        VkDescriptorSet rays{};

      public:
        void prepare(const Occlusion&, Context&, const render::FrameView&, detail::Constants&, const Effects&,
                     bool cut, bool reverse, const Image& depth, const Image& motion, VkDescriptorSet scene,
                     const Buffer* probes, bool lampMoved, const passes::lighting::Points& atPoints = {},
                     unsigned firstByte = 0, bool mirror = false, const Buffer* cloudShadow = nullptr);
        void encode(const Occlusion&, VkCommandBuffer, VkExtent2D);
        [[nodiscard]] bool active() const { return work.step.run; }
        [[nodiscard]] bool current() const { return work.step.current; }
        void submitted();
    };
};

// Shared by depth-pyramid culling, contact shadows and early lighting passes.
Pass depthOnlyPass(VkDevice device, VkFormat depth, VkSampleCountFlagBits samples, bool load = false);
void beginDepth(VkCommandBuffer, VkRenderPass, VkFramebuffer, VkExtent2D, bool reverse, bool load = false);
void restoreDepth(VkCommandBuffer, const Image& depth);
} // namespace engine::gpu::vk
