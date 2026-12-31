// SPDX-License-Identifier: MIT
#include "cloud-layer.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto readDepth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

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

struct CloudLayer::State {
    Context& context;
    const uint32_t first;
    Buffer pieces;
    Pass overlay;
    Framebuffer frame;
    Pool pool;
    struct Layer {
        SetLayout bindings;
        Layout layout;
        VkDescriptorSet set{};
        Program pipeline;
    } sky, rays, bolts;
    Program nearClouds;

    State(Context& ctx, const Config& cfg, VkRenderPass scenePass, VkDescriptorSetLayout scene,
          VkSampleCountFlagBits samples, bool reversed, VkSampler smooth)
        : context(ctx), first(reversed ? 3 : 0), overlay(createOverlay(ctx, samples, reversed)) {
        const auto d = ctx.device;
        pool = descriptorPool(d, 3, {{uniform, 6}, {filter, 3}, {texture, 9}, {storage, 1}});
        const auto bind = [&](Layer& layer, std::initializer_list<Slot> fields) {
            std::vector<Slot> slots{
                {0, uniform, fs | vs}, {1, filter, fs}, {2, texture, fs}, {3, texture, fs}, {5, uniform, fs}};
            slots.insert(slots.end(), fields);
            layer.bindings = descriptorLayout(d, slots);
            layer.layout = pipelineLayout(d, {scene, layer.bindings});
            layer.set = allocate(d, pool, layer.bindings);
            bindSampler(d, layer.set, 1, smooth);
        };
        bind(sky, {});
        bind(rays, {{4, texture, fs}, {6, texture, fs}, {7, texture, fs}});
        bind(bolts, {{4, storage, vs}});
        const auto load = [&](const char* name) {
            return shader(d, cfg.shaderDirectory / ("open-sky-" + std::string(name) + ".spv"));
        };
        const auto vertex = load("vs");
        const auto draw = [&](const Layer& layer, const char* name, VkCompareOp compare, bool moves) {
            const auto ps = load(name);
            return graphics(ctx, {.pass = &layer == &sky ? scenePass : VkRenderPass(overlay),
                                .layout = layer.layout,
                                .vs = vertex,
                                .ps = ps,
                                .mesh = false,
                                .twoSided = true,
                                .depthWrite = false,
                                .dual = true,
                                .samples = samples,
                                .compare = compare,
                                .cloud = true,
                                .cloudMotion = moves});
        };
        sky.pipeline = draw(sky, "over-whole", VK_COMPARE_OP_EQUAL, false);
        rays.pipeline = draw(rays, "over-plane", VK_COMPARE_OP_EQUAL, true);
        nearClouds = draw(rays, samples == VK_SAMPLE_COUNT_4_BIT ? "over-near-many" : "over-near",
                          VK_COMPARE_OP_NOT_EQUAL, false);
        const auto line = load("bolts-vs"), light = load("bolts-ps");
        bolts.pipeline =
            graphics(ctx, {.pass = overlay,
                         .layout = bolts.layout,
                         .vs = line,
                         .ps = light,
                         .mesh = false,
                         .twoSided = true,
                         .depthWrite = false,
                         .dual = true,
                         .samples = samples,
                         .compare = reversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL,
                         .additive = true});
    }
};

CloudLayer::CloudLayer(Context& ctx, const Config& config, VkRenderPass scenePass,
                       VkDescriptorSetLayout scene, VkSampleCountFlagBits samples, bool reversed,
                       VkSampler smooth)
    : state(std::make_unique<State>(ctx, config, scenePass, scene, samples, reversed, smooth)) {}
CloudLayer::~CloudLayer() = default;

void CloudLayer::prepare(const SkyTables& tables, EffectContext& effects, const Image& color, const Image& motion,
                         const Image& depth) {
    auto& p = *state;
    const auto& clouds = tables.work.clouds;
    const auto view = [&](uint32_t id) { return tables.cloud(effects, id).view; };
    const auto d = p.context.device;
    for (const auto* layer : {&p.sky, &p.rays, &p.bolts}) {
        bindBuffer(d, layer->set, 0, constants(tables.frame(effects)), uniform);
        bindBuffer(d, layer->set, 5, constants(tables.over(effects)), uniform);
    }
    bindTexture(d, p.sky.set, 2, view(clouds.whole[0]));
    bindTexture(d, p.sky.set, 3, view(clouds.whole[1]));
    if (clouds.mayFlash && !p.pieces.buffer)
        p.pieces = Buffer(p.context, detail::boltMost * sizeof(detail::BoltPiece),
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (!clouds.marched)
        return;
    p.frame = framebuffer(d, p.overlay, color.extent, std::array{color.view, motion.view, depth.view});
    for (unsigned i = 0; i < 2; ++i) {
        bindTexture(d, p.rays.set, 2 + i * 4, view(clouds.picture[i]));
        bindTexture(d, p.rays.set, 3 + i * 4, view(clouds.distances[i]));
    }
    const VkDescriptorImageInfo info{VK_NULL_HANDLE, depth.view, readDepth};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = p.rays.set;
    write.dstBinding = 4;
    write.descriptorCount = 1;
    write.descriptorType = texture;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
    if (!clouds.bolts.empty()) {
        const auto bytes = std::as_bytes(std::span(clouds.bolts));
        p.pieces.write(bytes.data(), bytes.size());
        bindBuffer(d, p.bolts.set, 4, storage, p.pieces);
        bindTexture(d, p.bolts.set, 2, view(clouds.picture[clouds.flashes]));
        bindTexture(d, p.bolts.set, 3, view(clouds.distances[clouds.flashes]));
    }
}

void CloudLayer::whole(VkCommandBuffer cmd) const {
    const auto& p = *state;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sky.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sky.layout, 1, 1, &p.sky.set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, p.first, 0);
}

void CloudLayer::over(VkCommandBuffer cmd, VkDescriptorSet scene, VkExtent2D viewport, unsigned bolts) const {
    const auto& p = *state;
    beginPass(cmd, p.overlay, p.frame, viewport, {}, true);
    const std::array sets{scene, p.rays.set};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.rays.layout, 0, 2, sets.data(), 0,
                            nullptr);
    for (const auto* surface : {&p.rays.pipeline, &p.nearClouds}) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *surface);
        vkCmdDraw(cmd, 3, 1, p.first, 0);
    }
    if (bolts) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.bolts.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.bolts.layout, 1, 1, &p.bolts.set, 0,
                                nullptr);
        vkCmdDraw(cmd, 6, bolts, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
}

uint64_t CloudLayer::memory() const {
    return state->pieces.size;
}
} // namespace engine::gpu::vk
