// SPDX-License-Identifier: MIT
#include "reflection.hpp"

namespace engine::gpu::vk {

ReflectionPass::ReflectionPass(Context& ctx, EffectContext& effects, const Quality& quality, VkImageView empty,
                               VkDescriptorSetLayout sceneBindings, std::span<const VkDescriptorSet, flights> scenes,
                               std::span<const Slot> slots, VkRenderPass renderPass, VkFormat depthType,
                               VkImageUsageFlags usageFlags)
    : device(ctx.device), blank(empty), scenePass(renderPass), depthFormat(depthType),
      samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
      depthUsage(usageFlags), reversed(quality.reversedDepth),
      mirrored(quality.reflectionTechnique == ReflectionTechnique::automatic && !quality.reflectionPlanes.empty()),
      // The FSR camera also resolves its virtual view before reducing
      // the mirror, even with no stock temporal scale selected.
      resolves(mirrored && (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value()))) {
    constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    // Both captures use the camera shaders and scene bindings with their own
    // uniforms. Neither may sample the trace that will consume their outputs.
    const unsigned setsPerFlight = mirrored ? 2 : 1;
    const unsigned sets = setsPerFlight * flights;
    const auto count = unsigned(slots.size()) * sets;
    pool = descriptorPool(device, sets,
                          {{uniform, sets}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count}, {texture, count}, {VK_DESCRIPTOR_TYPE_SAMPLER, count}});
    const auto capture = [&](unsigned flight, const Buffer& frame) {
        const auto set = allocate(device, pool, sceneBindings);
        bindBuffer(device, set, 0, uniform, frame);
        bindTexture(device, set, 14, blank);
        bindTexture(device, set, 19, blank);
        for (const auto& slot : slots) {
            if (slot.binding == 0 || slot.binding == 14 || slot.binding == 19)
                continue;
            VkCopyDescriptorSet copy{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
            copy.srcSet = scenes[flight];
            copy.dstSet = set;
            copy.srcBinding = copy.dstBinding = slot.binding;
            copy.descriptorCount = 1;
            copies[flight].push_back(copy);
        }
        return set;
    };
    for (unsigned k = 0; k < flights; ++k) {
        surfaceFrame[k] = Buffer(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        surfaceSets[k] = capture(k, surfaceFrame[k]);
        if (mirrored) {
            mirrorFrame[k] = Buffer(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            mirrorSets[k] = capture(k, mirrorFrame[k]);
        }
    }
    trace.create(effects, {unsigned(samples), resolves, quality.weather});
}

VkDeviceSize ReflectionPass::mirrorBytes(unsigned width, unsigned height) const noexcept {
    if (!mirrored || !detail::canMirror(width, height, unsigned(samples), resolves))
        return 0;
    return detail::mirrorBytes(width, height, unsigned(samples), resolves);
}

ReflectionPass::Camera::Camera(Context& ctx, EffectContext& effects, const ReflectionPass& pass, VkExtent2D size, bool reserveMirror) {
    detail::requireBuffer(detail::reflectionTiles(size.width, size.height), ctx.properties.limits.maxStorageBufferRange,
                          "Vulkan reflection tiles");
    view = pass.trace.view(effects, {size.width, size.height});
    if (!reserveMirror || !pass.mirrorBytes(size.width, size.height))
        return;
    const auto wanted = detail::mirrorExtent(size.width, size.height);
    const VkExtent2D extent{wanted.x, wanted.y};
    constexpr auto attachments = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    radiance = Image(ctx, extent, hdr, attachments, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, pass.samples);
    motion = Image(ctx, extent, hdr, attachments, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, pass.samples);
    depth = Image(ctx, extent, pass.depthFormat, pass.depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1, pass.samples);
    frame = framebuffer(ctx.device, pass.scenePass, extent, std::array{radiance.view, motion.view, depth.view});
    pass.trace.addMirror(effects, view, {wanted.x, wanted.y});
}

bool ReflectionPass::Camera::prepare(ReflectionPass& pass, const render::Perspective& camera, const Effects& effects,
                                     detail::Constants& scene, bool cut, bool accumulating, bool wet, VkExtent2D viewport,
                                     const detail::Mirror& plane, VkDescriptorSet sceneSet, unsigned flight) {
    const glm::uvec2 size{view.result.extent.width, view.result.extent.height};
    attempt = passes::reflection::prepare(view.past, detail::reflectionStrength(effects), camera, scene.reserved[1].x, size, cut, plane);
    bindTexture(pass.device, sceneSet, 14, attempt.active ? view.result.view : pass.blank);
    // The single-sample motion attachment transports a moving reflected
    // solid's velocity to its receiver. The virtual view itself writes it.
    const bool carry = attempt.active && plane.moving && hasMirror() && pass.samples == VK_SAMPLE_COUNT_1_BIT;
    bindTexture(pass.device, sceneSet, 19, carry ? motion.view : pass.blank);
    if (!attempt.active)
        return false;
    constants = attempt.constants(view.past, camera, effects.screenReflections, {viewport.width, viewport.height}, view.before.levels,
                                  accumulating, wet);
    planar = plane.index != UINT32_MAX;
    if (planar) {
        if (plane.size.x > radiance.extent.width || plane.size.y > radiance.extent.height)
            throw std::logic_error("Planar reflection exceeds Vulkan mirror reservation");
        const auto mirror = detail::mirrorConstants(scene, plane, view.past.source, cut);
        pass.mirrorFrame[flight].write(&mirror, sizeof(mirror));
        detail::mirrorTrace(constants, plane, scene, effects.reflections);
    }
    detail::enableReflections(scene, effects.screenReflections, plane.moving);
    auto front = scene;
    front.occlusion.y = -1.f;
    pass.surfaceFrame[flight].write(&front, sizeof(front));
    vkUpdateDescriptorSets(pass.device, 0, nullptr, unsigned(pass.copies[flight].size()),
                           pass.copies[flight].data());
    return true;
}

void ReflectionPass::Camera::beginMirror(const ReflectionPass& pass, VkCommandBuffer cmd,
                                         const detail::Mirror& plane) const {
    // Clear the whole reserved area. Lower quality tiers or reconstruction
    // use only its top left, but the mip reductions still span the reservation.
    beginPass(cmd, pass.scenePass, frame, radiance.extent, {}, true, pass.reversed ? 0.f : 1.f);
    const VkViewport viewport{0, float(plane.size.y), float(plane.size.x), -float(plane.size.y), 0, 1};
    const VkRect2D bounds{{0, 0}, {plane.size.x, plane.size.y}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &bounds);
}

void ReflectionPass::Camera::encode(EffectContext& effects, const ReflectionPass& pass, VkCommandBuffer cmd, Trace::Loans loans,
                                    unsigned write) {
    if (planar)
        loans.mirror = {{effects.source(radiance)}, {effects.source(motion)}, effects.source(pass.mirrorFrame[effects.flight()]), {}};
    EffectContext::Recorder recorder(cmd);
    pass.trace.record(effects, recorder, view, loans, constants, write);

    // The following scene pass reuses the two front-surface attachments and depth.
    constexpr auto tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | tests, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | tests, 0, 1,
                         &ready, 0, nullptr, 0, nullptr);
}
} // namespace engine::gpu::vk
