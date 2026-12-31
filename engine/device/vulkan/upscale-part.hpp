// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "../passes/upscale-view.hpp"
#include "../transport.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace engine::gpu::vk {
// Into which formats FSR 3.1 can store on this device, or none, and what a device allows one of its programs.
[[nodiscard]] UpscaleFormatTier upscaleTier(const Context&) noexcept;
[[nodiscard]] upscaling::Limits upscaleLimits(const Context&) noexcept;

struct UpscaleFrame {
    bool fsr{}; // Otherwise the spatial filter.
    upscaling::Extent render{};
    unsigned phase{};
    glm::vec2 clipPlanes{};
};

// The pass of blended surfaces that also mark what they cover, in a third image. All of its images keep what they have.
[[nodiscard]] Pass maskPass(Context&);

// What Vulkan adds to passes/upscale-view.hpp: the framebuffers of one camera. The queue is idle whenever a view changes, so
// nothing of an earlier size is left.
struct UpscaleLoans {
    using Commands = VkCommandBuffer;
    using Lent = EffectContext::Lent;
    using Picture = passes::upscale::Picture;
    static constexpr bool overlaps = false; // The next size is there at once.
    struct Camera {
        const Image &color, &motion, &depth;
        const Image& shown; // Without an output pass the view ends in this one.
        VkImageLayout rest; // Of that image.
    };

    UpscaleLoans(Context& owner, EffectContext& shared, const Camera& camera, VkRenderPass marking, PassTimer& timer)
        : context(&owner), effects(&shared), timing(&timer), masks(marking), scene{camera.color.view, camera.motion.view, camera.depth.view},
          shows(colorPass(owner.device, VK_FORMAT_UNDEFINED, camera.rest, camera.shown.format)),
          shown(framebuffer(owner.device, shows, camera.shown.extent, std::array{camera.shown.view})) {}

    [[nodiscard]] EffectContext::Recorder recorder(VkCommandBuffer list) const { return EffectContext::Recorder(list, timing); }
    [[nodiscard]] Lent lent(passes::upscale::Resource, const EffectContext::Source& from, graph::State) const { return {from}; }
    [[nodiscard]] Lent lent(const EffectContext::Image& image, graph::State use) const {
        const bool stores = use.access == graph::Access::storageWrite;
        return {effects->source(image), stores, stores ? image.image : VK_NULL_HANDLE};
    }
    // Over what is there. begin() clears the mask through its own pass.
    [[nodiscard]] EffectContext::Target target(Picture one) const {
        return one == Picture::mask ? EffectContext::Target{effects->over(VK_FORMAT_R8G8_UNORM), marked} : EffectContext::Target{effects->over(hdr), kept};
    }
    [[nodiscard]] EffectContext::Target screen() const { return {shows, shown}; }
    void made(const passes::upscale::Pictures<EffectContext>& own) {
        const auto over = [&](Picture one) { return framebuffer(context->device, target(one).pass, own[one].extent, std::array{own[one].view}); };
        const auto& mask = own[Picture::mask];
        blended = framebuffer(context->device, masks, mask.extent, std::array{scene[0], scene[1], mask.view, scene[2]});
        marked = over(Picture::mask);
        if (own.compares)
            kept = over(Picture::before);
    }
    // As the plan of a view counts it.
    [[nodiscard]] std::uint64_t cost(UpscaleFormatTier tier, passes::upscale::Extent render, passes::upscale::Extent full, bool compares) const {
        return upscaling::memory(render, full, tier, compares).totalBytes;
    }
    [[nodiscard]] std::false_type leaves() const { return {}; }

    Context* context;
    EffectContext* effects;
    PassTimer* timing;
    VkRenderPass masks;
    Framebuffer blended; // The camera with its mask, for that pass.

  private:
    std::array<VkImageView, 3> scene;
    Pass shows;
    Framebuffer shown, marked, kept;
};
using UpscalePart = passes::upscale::Upscaler<EffectContext, UpscaleLoans>;
} // namespace engine::gpu::vk
