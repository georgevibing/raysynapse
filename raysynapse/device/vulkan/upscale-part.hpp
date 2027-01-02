// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "../passes/upscale-view.hpp"
#include "../transport.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace raysynapse::gpu::vk {
// The FSR 3.1 format tier that this device supports, or none, and the device limits for its shaders.
[[nodiscard]] UpscaleFormatTier upscaleTier(const Context&) noexcept;
[[nodiscard]] upscaling::Limits upscaleLimits(const Context&) noexcept;

struct UpscaleFrame {
    bool fsr{}; // False selects the spatial filter.
    upscaling::Extent render{};
    unsigned phase{};
    glm::vec2 clipPlanes{};
};

// Render pass for blended surfaces that also write the upscaler mask as the third colour attachment. Loads all
// attachments.
[[nodiscard]] Pass maskPass(Context&);

// Vulkan parts of passes/upscale-view.hpp: the framebuffers of one camera. The queue is idle whenever a view changes, so
// no resource of a previous size is in use.
struct UpscaleLoans {
    using Commands = VkCommandBuffer;
    using Lent = EffectContext::Lent;
    using Picture = passes::upscale::Picture;
    static constexpr bool overlaps = false; // A new size takes effect immediately.
    struct Camera {
        const Image &color, &motion, &depth;
        const Image& shown; // Final target without an output pass.
        VkImageLayout rest; // Resting layout of `shown`.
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
    // Loads the content. begin() clears the mask in a separate pass.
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
    // Same estimate as the memory plan of a view.
    [[nodiscard]] std::uint64_t cost(UpscaleFormatTier tier, passes::upscale::Extent render, passes::upscale::Extent full, bool compares) const {
        return upscaling::memory(render, full, tier, compares).totalBytes;
    }
    [[nodiscard]] std::false_type leaves() const { return {}; }

    Context* context;
    EffectContext* effects;
    PassTimer* timing;
    VkRenderPass masks;
    Framebuffer blended; // The camera and its mask, for `masks`.

  private:
    std::array<VkImageView, 3> scene;
    Pass shows;
    Framebuffer shown, marked, kept;
};
using UpscalePart = passes::upscale::Upscaler<EffectContext, UpscaleLoans>;
} // namespace raysynapse::gpu::vk
