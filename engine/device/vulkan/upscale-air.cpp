// SPDX-License-Identifier: MIT
#include "upscale-air.hpp"
#include "open-sky.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto image = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
} // namespace

UpscaleAir::UpscaleAir(Context& ctx, const std::filesystem::path& directory, const Image& scratch,
                       const Image& motion, const Image& masks, VkExtent2D render)
    : device(ctx.device), extent(render), snapshot(scratch.image),
      constants(ctx, sizeof(upscaling::CloudConstants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
      smooth(sampler(device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE)),
      wrap(sampler(device, VK_SAMPLER_ADDRESS_MODE_REPEAT)),
      pictureBindings(descriptorLayout(device, {{0, uniform, compute},
                                                {1, uniform, compute},
                                                {2, filter, compute},
                                                {4, filter, compute},
                                                {5, texture, compute},
                                                {6, texture, compute},
                                                {7, texture, compute},
                                                {8, texture, compute},
                                                {9, texture, compute},
                                                {10, image, compute}})),
      maskBindings(descriptorLayout(device, {{0, uniform, fragment},
                                             {1, uniform, fragment},
                                             {2, filter, fragment},
                                             {5, texture, fragment},
                                             {6, texture, fragment},
                                             {7, texture, fragment}})),
      pictureLayout(pipelineLayout(device, {pictureBindings})),
      maskLayout(pipelineLayout(device, {maskBindings})), pass(overlayPass(device, VK_FORMAT_R8G8_UNORM)),
      response(framebuffer(device, pass, extent, std::array{masks.view})),
      descriptors(descriptorPool(device, 2, {{uniform, 4}, {texture, 8}, {filter, 3}, {image, 1}})) {
    const auto load = [&](const char* name) { return shader(device, directory / name); };
    picture = computePipeline(ctx, pictureLayout, load("upscale-cloud-picture.spv"));
    mask = graphics(ctx, {.pass = pass,
                             .layout = maskLayout,
                             .vs = load("upscale-bridge-vs.spv"),
                             .ps = load("upscale-cloud-mask.spv"),
                             .mesh = false,
                             .twoSided = true,
                             .depth = false,
                             .maskMaximum = true});
    pictureSet = allocate(device, descriptors, pictureBindings);
    maskSet = allocate(device, descriptors, maskBindings);
    for (auto set : {pictureSet, maskSet}) {
        bindBuffer(device, set, 1, uniform, constants);
        bindSampler(device, set, 2, smooth);
    }
    bindSampler(device, pictureSet, 4, wrap);
    bindStorageImage(device, pictureSet, 10, scratch.view);
    bindTexture(device, maskSet, 6, scratch.view);
    bindTexture(device, maskSet, 7, motion.view);
}

void UpscaleAir::record(VkCommandBuffer cmd, const OpenSkyPass* sky, bool cut) {
    recorded = true;
    active = false;
    if (!sky)
        return;
    const auto in = sky->cloudInputs();
    if (!in.active)
        return;
    pending = *in.high;
    active = true;
    const auto values = upscaling::cloudConstants(pending, previous, in.used, valid && !cut);
    if (!values.mode.x)
        return;
    if (in.used.x > float(extent.width) || in.used.y > float(extent.height))
        throw std::logic_error("The high cloud picture exceeds the upscaling snapshot");

    // Use this view's light and exposure to isolate drift. The graph can
    // replace its atlases between views, so refresh its borrowed descriptors.
    constants.write(&values, sizeof(values));
    for (auto set : {pictureSet, maskSet})
        bindBuffer(device, set, 0, in.sky, uniform);
    for (unsigned i = OpenSkyPass::CloudInputs::air; i != OpenSkyPass::CloudInputs::count; ++i)
        bindTexture(device, pictureSet, 4 + i, in.images[i]);
    bindTexture(device, maskSet, 5, in.images[OpenSkyPass::CloudInputs::picture]);

    constexpr auto cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    constexpr auto ps = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = snapshot;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, ps | cs | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, cs, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    dispatch(cmd, pictureLayout, picture, pictureSet, (unsigned(in.used.x) + 7) / 8,
             (unsigned(in.used.y) + 7) / 8);
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = sampled;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, cs, ps, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    beginPass(cmd, pass, response, extent, {}, false, -1.f);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mask);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, maskLayout, 0, 1, &maskSet, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}

void UpscaleAir::submitted() noexcept {
    if (recorded) {
        valid = active;
        if (active)
            previous = pending;
        recorded = false;
    }
}

void UpscaleAir::reset() noexcept {
    valid = recorded = active = false;
}
} // namespace engine::gpu::vk
