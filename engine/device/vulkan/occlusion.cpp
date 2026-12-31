// SPDX-License-Identifier: MIT
#include "occlusion.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;

void publish(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
                         &memory, 0, nullptr, 0, nullptr);
}
} // namespace

Occlusion::Occlusion(Context& ctx, const Config& config, unsigned samples, bool grid,
                     std::string_view airPrefix)
    : empty(ctx, grid && !airPrefix.empty() ? 64 : 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) {
    constexpr std::array<unsigned, 16> zero{};
    empty.write(zero.data(), size_t(empty.size));
    const auto d = ctx.device;
    bindings = descriptorLayout(d, {{0, uniform, compute},
                                    {1, texture, compute},
                                    {2, texture, compute},
                                    {3, storage, compute},
                                    {4, storage, compute},
                                    {5, storage, compute},
                                    {6, storage, compute},
                                    {7, VK_DESCRIPTOR_TYPE_SAMPLER, compute}});
    layout = pipelineLayout(d, {bindings});
    if (grid && !airPrefix.empty()) {
        // The cloud map and the filter output are never needed by the same
        // dispatch. Split them to stay within four storage buffers per stage.
        rayBindings = descriptorLayout(d, {{0, uniform, compute},
                                           {1, texture, compute},
                                           {3, storage, compute},
                                           {4, storage, compute},
                                           {6, storage, compute},
                                           {7, VK_DESCRIPTOR_TYPE_SAMPLER, compute},
                                           {8, storage, compute}});
        rayLayout = pipelineLayout(d, {rayBindings});
    }
    const auto program = [&](std::string pass, bool trace = false) {
        const auto name = (trace ? std::string(airPrefix) : "") + "ambient-occlusion-" + pass +
                          (samples == 4 ? "4.spv" : ".spv");
        return computePipeline(ctx, trace && rayLayout ? rayLayout.value : layout.value,
                               shader(d, config.shaderDirectory / name));
    };
    horizon = program("horizon");
    if (grid) {
        traced = program("traced", true);
        pointRays = program("point-rays", true);
        pointFilter = program("point-filter");
        pointSmooth = computePipeline(
            ctx, layout, shader(d, config.shaderDirectory / "ambient-occlusion-point-smooth.spv"));
    }
    filter = program("filter");
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    nearest = Sampler::make(d, "Create Vulkan depth gather sampler", vkCreateSampler, &info);
}

void Occlusion::Camera::prepare(const Occlusion& programs, Context& ctx, const render::FrameView& view,
                                detail::Constants& frame, const Effects& effects, bool cut, bool reverse,
                                const Image& depth, const Image& motion, VkDescriptorSet scene,
                                const Buffer* probes, bool lampMoved, const passes::lighting::Points& atPoints,
                                unsigned firstByte, bool mirror, const Buffer* cloudShadow) {
    const auto d = ctx.device;
    // The full-size attachments may contain a reduced scene viewport.
    const auto width = unsigned(view.screen.x), height = unsigned(view.screen.y);
    // The shared fallback uses the high horizon tier when there are no probe trees.
    const auto settings = detail::supportedOcclusion(effects.ambientOcclusion, probes != nullptr);
    choice = passes::occlusion::choose(atPoints, settings, true, mirror);
    if (choice.source != passes::occlusion::Source::field) {
        // The horizon kernels wrote this camera's points into its light buffer.
        if (choice.source == passes::occlusion::Source::points)
            frame.occlusion = detail::pointOcclusion(settings.strength, firstByte / 4, width, height);
        bindBuffer(d, scene, 13, storage, programs.empty);
        work = {};
        return;
    }
    const passes::occlusion::Layout size(width, height, choice.rays);
    work = {size, track, settings, cut, view.reset,
            detail::occlusionCamera(view.inverseVP, glm::vec3(view.eyeTime)),
            view.sampling == render::Sampling::temporal, choice.early};
    const auto& step = work.step;
    const auto lens = work.lens(frame, reverse, lampMoved, firstByte, probes ? probes->size : 0);
    const auto raw = std::max(size.scratch, scratch.size);
    const auto bytes = size.field;
    detail::requireBuffer(raw, ctx.properties.limits.maxStorageBufferRange,
                          "Vulkan ambient occlusion scratch");
    const auto inspect = [&](const Buffer& buffer) {
        return passes::occlusion::Buffer{buffer.storageOn(ctx) ? std::uint64_t(buffer.buffer) : 0, buffer.size};
    };
    if (fields[0].size < bytes) {
        detail::requireBuffer(bytes, ctx.properties.limits.maxStorageBufferRange,
                              "Vulkan ambient occlusion fields");
        // Grow only after a larger viewport is selected. Keep the existing
        // bindings usable until every allocation and descriptor has succeeded.
        Camera next;
        next.uniforms = Buffer(ctx, sizeof(detail::OcclusionFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        next.scratch = Buffer(ctx, raw, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
        for (auto& field : next.fields)
            field = Buffer(ctx, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
        const unsigned groups = programs.rayBindings ? 3u : 2u;
        next.pool = descriptorPool(d, groups,
                                   {{uniform, groups},
                                    {texture, 2 * groups},
                                    {storage, 4 * groups},
                                    {VK_DESCRIPTOR_TYPE_SAMPLER, groups}});
        if (programs.rayBindings) {
            next.rays = allocate(d, next.pool, programs.rayBindings);
            bindBuffer(d, next.rays, 0, uniform, next.uniforms);
            bindTexture(d, next.rays, 1, depth.view);
            bindSampler(d, next.rays, 7, programs.nearest);
        }
        for (unsigned i = 0; i < 2; ++i) {
            const auto set = next.sets[i] = allocate(d, next.pool, programs.bindings);
            bindBuffer(d, set, 0, uniform, next.uniforms);
            bindTexture(d, set, 1, depth.view);
            bindBuffer(d, set, 3, storage, next.scratch);
            bindBuffer(d, set, 4, storage, next.fields[1 - i]);
            bindBuffer(d, set, 5, storage, next.fields[i]);
            bindSampler(d, set, 7, programs.nearest);
        }
        size.check(inspect(next.scratch), inspect(next.fields[0]), inspect(next.fields[1]));
        next.work = work;
        next.choice = choice;
        next.track.frames = track.frames;
        *this = std::move(next);
    } else if (scratch.size < raw) {
        // Switching to a ray per pixel grows scratch independently of the
        // full-size fields. Keep their history when the camera is unchanged.
        Buffer next(ctx, raw, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
        size.check(inspect(next), inspect(fields[0]), inspect(fields[1]));
        scratch = std::move(next);
        for (auto set : sets)
            bindBuffer(d, set, 3, storage, scratch);
    }
    frame.occlusion = work.constant();
    bindBuffer(d, scene, 13, storage,
               step.apply || step.current ? fields[step.cameraField()] : programs.empty);
    // A fresh field never reads motion. The camera has not rendered it yet,
    // so bind the readable multisample-compatible depth image in its place.
    bindTexture(d, sets[step.write], 2, step.current ? depth.view : motion.view);
    bindBuffer(d, sets[step.write], 6, storage, probes ? *probes : programs.empty);
    if (rays && work.traced()) {
        bindBuffer(d, rays, 3, storage, scratch);
        bindBuffer(d, rays, 4, storage, fields[step.read]);
        bindBuffer(d, rays, 6, storage, *probes);
        bindBuffer(d, rays, 8, storage, cloudShadow ? *cloudShadow : programs.empty);
    }
    uniforms.write(&lens, sizeof(lens));
}

void Occlusion::Camera::encode(const Occlusion& programs, VkCommandBuffer cmd, VkExtent2D extent) {
    if (!active())
        return;
    if (work.size.view != rhi::Extent{extent.width, extent.height})
        throw std::invalid_argument("Occlusion viewport changed after preparation");
    work.record(programs.horizon, programs.traced, programs.filter, programs.pointRays, programs.pointSmooth,
                programs.pointFilter, false, [&](const Program& pass, glm::uvec3 groups, bool first, bool) {
        const bool cloud = first && rays && work.traced();
        dispatch(cmd, cloud ? programs.rayLayout.value : programs.layout.value, pass,
                 cloud ? rays : sets[work.step.write], groups.x, groups.y, groups.z);
        publish(cmd);
    });
}

void Occlusion::Camera::submitted() {
    if (choice.retires())
        *this = Camera{};
    else
        work.submitted(track);
}

Pass depthOnlyPass(VkDevice device, VkFormat depth, VkSampleCountFlagBits samples, bool load) {
    const VkAttachmentDescription z{0,
                                    depth,
                                    samples,
                                    load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    VK_ATTACHMENT_STORE_OP_STORE,
                                    VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                    VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                    load ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkAttachmentReference attachment{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &attachment;
    const auto tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkSubpassDependency ready{0,
                                    VK_SUBPASS_EXTERNAL,
                                    tests,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                    VK_ACCESS_SHADER_READ_BIT};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    // A second prepass may reuse depth just sampled by the visibility
    // pyramid or written by the reflection surface pass.
    const VkSubpassDependency reuse{VK_SUBPASS_EXTERNAL,
                                    0,
                                    tests | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    tests,
                                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    const std::array dependencies{reuse, ready};
    info.attachmentCount = info.subpassCount = 1;
    info.dependencyCount = uint32_t(dependencies.size());
    info.pAttachments = &z;
    info.pSubpasses = &subpass;
    info.pDependencies = dependencies.data();
    return Pass::make(device, load ? "Create Vulkan depth load prepass" : "Create Vulkan depth prepass",
                      vkCreateRenderPass, &info);
}

void beginDepth(VkCommandBuffer cmd, VkRenderPass depthPass, VkFramebuffer frame, VkExtent2D extent,
                bool reverse, bool load) {
    VkClearValue clearDepth{};
    clearDepth.depthStencil.depth = reverse ? 0.f : 1.f;
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = depthPass;
    pass.framebuffer = frame;
    pass.renderArea.extent = extent;
    pass.clearValueCount = load ? 0u : 1u;
    pass.pClearValues = load ? nullptr : &clearDepth;
    vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
}

void restoreDepth(VkCommandBuffer cmd, const Image& depth) {
    // Reuse prepass depth in the camera pass after the last compute read or depth load pass.
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = depth.image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    constexpr auto range = passes::mixed::Contacts::depthRange;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, range.firstMip, range.mipCount, range.firstLayer, range.layerCount};
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | tests, tests, 0, 0, nullptr, 0, nullptr,
                         1, &barrier);
}
} // namespace engine::gpu::vk
