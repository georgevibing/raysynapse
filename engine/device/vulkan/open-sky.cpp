// SPDX-License-Identifier: MIT
#include "open-sky.hpp"
#include "../../materials/environment.hpp"

#include <stdexcept>
#include <utility>

namespace engine::gpu::vk {
namespace {
constexpr auto written = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto readDepth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

// Stars read the tables while their corners are placed, and copies take the light. The effects order compute and pixels only.
void share(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, written, written | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         1, &memory, 0, nullptr, 0, nullptr);
}

// Camera depth is both the fragment shader's input and the read-only
// attachment that tests the far plane and the lightning geometry.
Pass createOverlay(Context& ctx, VkSampleCountFlagBits samples, bool reversed) {
    const auto load = [&](VkFormat format) {
        return VkAttachmentDescription{0,
                                       format,
                                       samples,
                                       VK_ATTACHMENT_LOAD_OP_LOAD,
                                       VK_ATTACHMENT_STORE_OP_STORE,
                                       VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                       sampled,
                                       sampled};
    };
    const auto camera = depthFormat(ctx, {sampledDepthUsage, samples, reversed});
    const VkAttachmentDescription attachments[]{load(hdr), load(hdr), load(camera)};
    const VkAttachmentReference colors[]{{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                         {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference depth{2, readDepth};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 2;
    subpass.pColorAttachments = colors;
    subpass.pDepthStencilAttachment = &depth;
    constexpr auto raster = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    constexpr auto external = raster | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    constexpr auto writes =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto reads = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                           VK_ACCESS_SHADER_READ_BIT;
    const VkSubpassDependency dependencies[]{
        {VK_SUBPASS_EXTERNAL, 0, external, raster, writes | VK_ACCESS_SHADER_READ_BIT, reads | writes},
        {0, VK_SUBPASS_EXTERNAL, raster, external, writes | VK_ACCESS_SHADER_READ_BIT, reads | writes}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 3;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return Pass::make(ctx.device, "Create Vulkan cloud overlay", vkCreateRenderPass, &info);
}
} // namespace

OpenSkyPass::OpenSkyPass(Context& ctx, EffectContext& shared, const Quality& quality, const EffectContext::SceneLayout& target)
    : context(ctx), effects(shared), scene(target) {
    const auto& limits = ctx.properties.limits;
    if (!ctx.features.independentBlend || limits.maxComputeWorkGroupInvocations < 256 ||
        limits.maxComputeWorkGroupSize[0] < 256)
        throw std::invalid_argument("Open sky needs Vulkan independentBlend and 256-lane compute groups");
    overlay = createOverlay(ctx, scene.samples, scene.reversed);
    auto over = scene;
    over.pass = overlay;
    const auto* probe = quality.probeEnvironment;
    create(effects, probe ? materials::ibl::tileSize(probe->width, probe->height) : detail::skyTile,
           probe ? std::span<const std::uint16_t>(probe->rgba16f) : std::span<const std::uint16_t>{},
           1 + unsigned(maxTargets), std::array{Passes{scene, over}});
}

void OpenSkyPass::adopt(OpenSkyPass& camera) noexcept {
    // Keep the tables, graph and scheduling together. In particular, a cut
    // invalidates per-view rays but does not restart the weather simulation.
    Shared::adopt(camera);
    std::swap(scene, camera.scene);
    std::swap(overlay, camera.overlay);
    // The framebuffer belongs to the old camera. plan() makes another and
    // supplies all external graph inputs again, before any dispatch.
    frame = {};
}

void OpenSkyPass::plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera,
                       detail::SkyWork::Inputs inputs, const vk::Image& color, const vk::Image& motion,
                       const vk::Image& surfaces) {
    // A previous attempt can fail after planning but before submit. Rebuild
    // temporal tables on retry, never publish an unrecorded scattering turn.
    if (pending) {
        work.track.forget();
        work.clouds.forget();
        lost();
    } else
        next(effects);
    pending = true;
    Shared::plan(slot, sky, camera, inputs, [&] {
        if (!context.features.shaderStorageImageExtendedFormats)
            throw std::invalid_argument("Vulkan clouds need storage image extended formats");
        return true;
    });
    prepare(effects);
    viewport = {inputs.size.x, inputs.size.y};
    depth = effects.source(surfaces), tested = effects.tested(surfaces);
    if (marched())
        frame = framebuffer(context.device, overlay, color.extent, std::array{color.view, motion.view, surfaces.view});
}

void OpenSkyPass::encode(VkCommandBuffer cmd) {
    EffectContext::Recorder recorder(cmd);
    record(effects, recorder);
    share(cmd);
}

void OpenSkyPass::farAir(VkCommandBuffer cmd, const vk::Buffer& air, const detail::AirTable& table) {
    share(cmd);
    EffectContext::Recorder recorder(cmd);
    Shared::farAir(effects, recorder, {effects.source(air), true}, table);
    share(cmd);
}

void OpenSkyPass::draw(VkCommandBuffer cmd, bool mirrored) {
    EffectContext::Scene open{cmd};
    Shared::draw(effects, open, scene.samples, scene.reversed, mirrored);
}

void OpenSkyPass::over(VkCommandBuffer cmd, VkDescriptorSet set) {
    EffectContext::Recorder recorder(cmd);
    march(effects, recorder, depth);
    beginPass(cmd, overlay, frame, viewport, {}, true);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene.layout, 0, 1, &set, 0, nullptr);
    EffectContext::Scene open{cmd};
    lay(effects, open, tested, scene.samples, scene.reversed);
    vkCmdEndRenderPass(cmd);
}

OpenSkyPass::CloudInputs OpenSkyPass::cloudInputs() const {
    auto in = moving<CloudInputs>(effects, [](const EffectContext::Source& source) { return source.view; });
    if (in.active) {
        const auto sky = Shared::frame(effects);
        in.sky = {sky.buffer, sky.offset, sky.bytes};
    }
    return in;
}
} // namespace engine::gpu::vk
