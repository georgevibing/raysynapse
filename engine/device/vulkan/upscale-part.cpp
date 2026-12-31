// SPDX-License-Identifier: MIT
#include "upscale-part.hpp"
#include "../passes/temporal.hpp"
#include <algorithm>
#include <array>

namespace engine::gpu::vk {
namespace {
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto coverage = VK_FORMAT_R8G8_UNORM;

// Keep the scene, motion and depth produced by the opaque pass. Clear only
// the mask, even on a frame without transparent draws, then sample all four.
Pass coveragePass(Context& ctx, bool keepMask = false) {
    constexpr auto load = VK_ATTACHMENT_LOAD_OP_LOAD;
    constexpr auto clear = VK_ATTACHMENT_LOAD_OP_CLEAR;
    const auto attachment = [](VkFormat format, VkAttachmentLoadOp op) {
        return VkAttachmentDescription{0,
                                       format,
                                       VK_SAMPLE_COUNT_1_BIT,
                                       op,
                                       VK_ATTACHMENT_STORE_OP_STORE,
                                       VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                       op == load ? sampled : VK_IMAGE_LAYOUT_UNDEFINED,
                                       sampled};
    };
    // TransportPasses::prepareUpscale only creates this pass for a sampled D32 camera.
    const VkAttachmentDescription attachments[]{attachment(hdr, load), attachment(hdr, load),
                                                attachment(coverage, keepMask ? load : clear),
                                                attachment(VK_FORMAT_D32_SFLOAT, load)};
    const VkAttachmentReference colors[]{{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                         {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                         {2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference depth{3, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 3;
    subpass.pColorAttachments = colors;
    subpass.pDepthStencilAttachment = &depth;
    constexpr auto raster = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto shaders = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    constexpr auto writes =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto reads = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkSubpassDependency dependencies[]{
        {VK_SUBPASS_EXTERNAL, 0, raster | shaders, raster, writes | VK_ACCESS_SHADER_READ_BIT,
         reads | writes},
        {0, VK_SUBPASS_EXTERNAL, raster, shaders, writes, VK_ACCESS_SHADER_READ_BIT}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 4;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return Pass::make(ctx.device, "Create Vulkan upscaling mask pass", vkCreateRenderPass, &info);
}

} // namespace

upscaling::Limits upscaleLimits(const Context& context) noexcept {
    const auto& l = context.properties.limits;
    VkPhysicalDeviceMaintenance3Properties memory{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &memory;
    vkGetPhysicalDeviceProperties2(context.physical, &properties);
    return {
        .sampledTextures = std::min(l.maxPerStageDescriptorSampledImages, l.maxDescriptorSetSampledImages),
        .storageTextures = std::min(l.maxPerStageDescriptorStorageImages, l.maxDescriptorSetStorageImages),
        .storageBuffers = std::min(l.maxPerStageDescriptorStorageBuffers, l.maxDescriptorSetStorageBuffers),
        .uniformBuffers = std::min(l.maxPerStageDescriptorUniformBuffers, l.maxDescriptorSetUniformBuffers),
        .samplers = std::min(l.maxPerStageDescriptorSamplers, l.maxDescriptorSetSamplers),
        .bindGroups = l.maxBoundDescriptorSets,
        .invocations = l.maxComputeWorkGroupInvocations,
        .workgroupSizeX = l.maxComputeWorkGroupSize[0],
        .workgroupStorage = l.maxComputeSharedMemorySize,
        .textureDimension2D = l.maxImageDimension2D,
        .storageBindingBytes = l.maxStorageBufferRange,
        .bufferBytes = memory.maxMemoryAllocationSize};
}

UpscaleFormatTier upscaleTier(const Context& context) noexcept {
    const auto supports = [&](VkFormat format, VkFormatFeatureFlags needed) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context.physical, format, &properties);
        return (properties.optimalTilingFeatures & needed) == needed;
    };
    constexpr auto storage = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                             VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    constexpr auto filtered = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    constexpr auto blend =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    if (!supports(hdr, storage | filtered | blend) ||
        !supports(VK_FORMAT_R8G8B8A8_UNORM, storage | filtered) || !supports(VK_FORMAT_R32_SFLOAT, storage) ||
        !supports(VK_FORMAT_R8G8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | filtered | blend) ||
        !supports(VK_FORMAT_D32_SFLOAT,
                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        return UpscaleFormatTier::none;
    if (context.features.shaderStorageImageExtendedFormats &&
        supports(VK_FORMAT_R8_UNORM, storage | filtered) &&
        supports(VK_FORMAT_R16_SFLOAT, storage | filtered) &&
        supports(VK_FORMAT_R16G16_SFLOAT, storage | filtered))
        return UpscaleFormatTier::narrow;
    return UpscaleFormatTier::wide;
}

UpscaleCamera::UpscaleCamera(Context& ctx, const std::filesystem::path& directory, const Quality& quality,
                             Graphics base, const std::string& vertex, const std::string& pixel,
                             const std::string& host, VkRenderPass depth, VkPipelineLayout lobeLayout,
                             VkRenderPass scatterPass)
    : pass(coveragePass(ctx)), keep(coveragePass(ctx, true)), openSky(quality.openSky) {
    MaterialShaders load(ctx, directory, quality);
    const auto vs = load(vertex), opaque = load("upscale-camera-" + pixel);
    base.vs = vs;
    base.ps = opaque;
    base.upscale = true;
    solids.build(load, base, "scene", host, lobeLayout);
    if (quality.shadowPages && quality.diffuseGrid && !quality.differentialMotion) {
        // The prepass placed the probes for the visible front surface. Keep
        // the upscaler's material bias, but skip a second per-pixel search.
        auto front = base;
        front.cameraParts =
            (base.cameraParts ? base.cameraParts : unsigned(detail::PART_ALL)) & ~detail::PART_PROBES;
        pointSolids.emplace().build(load, front, "scene", host, lobeLayout);
    }
    if (depth) {
        const auto cut = load("upscale-camera-cut-depth-ps");
        auto first = base;
        first.pass = depth;
        first.ps = cut;
        first.dual = false;
        first.depthOnly = true;
        holes.build(load, first, "scene", "cut-depth-ps");
    }
    if (scatterPass) {
        const auto camera = MaterialPass::camera(quality, base.rayShadows);
        const auto ps =
            load("upscale-camera-" + camera.name(quality.shadowPages ? "lobes-packed-scatter-center-pages-ps"
                                                                     : "lobes-packed-scatter-scene-ps"));
        auto skin = base;
        skin.pass = scatterPass;
        skin.ps = ps;
        skin.layout = lobeLayout;
        skin.scatterSurface = true;
        scatter.stock.build(load, skin);
    }
    const auto transparent = load("upscale-camera-blend-" + pixel);
    base.ps = transparent;
    base.pass = pass;
    base.blended = true;
    base.emitter = true;
    blends.build(load, base, "scene", host, lobeLayout);
    base.invalidateMotion = true;
    emitters.build(load, base, "scene", host, lobeLayout);
}

struct UpscalePart::State {
    using Picture = passes::upscale::Picture;
    EffectContext& effects;
    const Programs& programs;
    const Extent render, displaySize;
    const UpscaleFormatTier tier;
    const UpscaleCamera* camera;
    std::array<Image, unsigned(Picture::count)> images;
    Pass clears, shows;
    Framebuffer cleared, marked, kept, blended, shown;
    passes::upscale::View<EffectContext> view;
    Source color, motion, depth, numbers, reflected;
    const Extent sceneSize;
    passes::reconstruction::View<EffectContext> fsr;
    passes::temporal::Sample last, next;
    bool valid{};
    uint64_t charge{};

    State(Context& ctx, EffectContext& shared, const Programs& made, const Scene& scene, const UpscaleCamera* cameras, Extent r, Extent o,
          UpscaleFormatTier format, bool compares)
        : effects(shared), programs(made), render(r), displaySize(o), tier(format), camera(cameras), view(shared, made.around),
          color(shared.source(scene.color)), motion(shared.source(scene.motion)), depth(shared.source(scene.depth)),
          sceneSize{scene.color.extent.width, scene.color.extent.height} {
        const auto d = ctx.device;
        shows = colorPass(d, VK_FORMAT_UNDEFINED, scene.rest, scene.shown.format);
        shown = framebuffer(d, shows, scene.shown.extent, std::array{scene.shown.view});
        view.create(compares);
        if (format == UpscaleFormatTier::none)
            return;
        if (!camera)
            throw std::logic_error("Missing Vulkan upscaling camera");
        const VkExtent2D size{render.width, render.height};
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& image = passes::upscale::images[i];
            if (Picture(i) != Picture::before || compares)
                images[i] = Image(ctx, image.shown ? scene.color.extent : size, i == unsigned(Picture::mask) ? coverage : hdr,
                                  VK_IMAGE_USAGE_SAMPLED_BIT | (image.stored ? VK_IMAGE_USAGE_STORAGE_BIT : 0) |
                                      (image.drawn ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0));
        }
        const auto &before = own(Picture::before), &mask = own(Picture::mask);
        blended = framebuffer(d, camera->pass, scene.color.extent,
                              std::array{scene.color.view, scene.motion.view, mask.view, scene.depth.view});
        if (compares) {
            clears = colorPass(d, VK_FORMAT_UNDEFINED, sampled, coverage);
            cleared = framebuffer(d, clears, size, std::array{mask.view});
            marked = framebuffer(d, effects.over(coverage), size, std::array{mask.view});
            kept = framebuffer(d, effects.over(hdr), size, std::array{before.view});
        }
        if (fsr.prepare(effects, programs.fsr, render, sceneSize) != rhi::Fit::yes)
            throw OutOfMemory("Vulkan FSR 3.1 histories");
        fsr.accept(effects);
        charge = upscaling::memory(render, displaySize, tier, compares).totalBytes;
    }
    [[nodiscard]] const Image& own(Picture one) const { return images[unsigned(one)]; }
    [[nodiscard]] EffectContext::Lent lent(Picture one, bool stores) const {
        const auto& image = own(one);
        return {effects.source(image), stores, stores ? image.image : VK_NULL_HANDLE};
    }
    [[nodiscard]] passes::bridge::Constants area() const { return passes::bridge::prepare(render, displaySize, bool(fsr), true); }
    [[nodiscard]] bool compares() const noexcept { return own(Picture::before).view; }
    [[nodiscard]] Target marks() { return {effects.over(coverage), marked}; }
    void record(VkCommandBuffer cmd, auto&& step, const Source& exposure = {}) {
        using R = passes::upscale::Resource;
        const auto lend = [&](R one, graph::State use) -> EffectContext::Lent {
            const auto mine = [&](Picture picture) { return lent(picture, use.access == graph::Access::storageWrite); };
            switch (one) {
            case R::frame: return {numbers};
            case R::colour: return {color};
            case R::motion: return {motion};
            case R::reflected: return {reflected};
            case R::exposure: return {exposure};
            case R::before: return mine(Picture::before);
            case R::composed: return mine(Picture::composed);
            case R::result: return mine(Picture::result);
            default: throw std::logic_error("A step of the upscaling asks for what the view does not lend");
            }
        };
        EffectContext::Recorder recorder(cmd);
        step(recorder, lend);
    }
};

UpscalePart::UpscalePart(Context& ctx, EffectContext& effects, const Programs& programs, const Scene& scene, const UpscaleCamera* cameras,
                         Extent render, Extent displaySize, UpscaleFormatTier tier, bool compares)
    : state(std::make_unique<State>(ctx, effects, programs, scene, cameras, render, displaySize, tier, compares)) {}
UpscalePart::~UpscalePart() = default;

bool UpscalePart::matches(Extent render, Extent displaySize, UpscaleFormatTier tier, bool compares) const noexcept {
    const auto& p = *state;
    return p.render == render && p.displaySize == displaySize && p.tier == tier && p.compares() == compares;
}
VkExtent2D UpscalePart::viewport() const noexcept {
    return {state->render.width, state->render.height};
}
bool UpscalePart::active() const noexcept {
    return bool(state->fsr);
}
uint64_t UpscalePart::bytes() const noexcept {
    return state->charge;
}

const Image& UpscalePart::feedback() const noexcept {
    return state->own(State::Picture::result);
}

bool UpscalePart::hasHistory() const noexcept {
    return state->valid;
}

void UpscalePart::begin(const Source& numbers, const Source& reflected) {
    state->numbers = numbers, state->reflected = reflected;
    state->view.discarded();
}

void UpscalePart::reflections(VkCommandBuffer cmd, bool compare) {
    auto& p = *state;
    if (!p.compares())
        return;
    const Target clean{p.clears, p.cleared};
    p.record(cmd, [&](auto& recorder, const auto& lend) {
        if (compare && p.valid)
            p.view.reflections(recorder, lend, clean, p.area());
        else
            recorder.open(clean, {p.render.width, p.render.height}), recorder.close(clean);
    });
}

void UpscalePart::clouds(VkCommandBuffer cmd, const CloudInputs& sky, bool cut) {
    auto& p = *state;
    if (!p.view.take(sky, p.compares()))
        throw std::logic_error("High clouds need the snapshot of the Vulkan upscaling");
    p.record(cmd, [&](auto& recorder, const auto& lend) { (void)p.view.drift(recorder, lend, p.marks(), p.area(), cut || !p.valid); });
}

void UpscalePart::snapshot(VkCommandBuffer cmd) {
    auto& p = *state;
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.snapshot(recorder, lend, p.area()); });
}

void UpscalePart::beginMasks(VkCommandBuffer cmd, bool resume) const {
    const auto& p = *state;
    if (p.compares() || resume) {
        // The transparency pass MAX-blends over earlier mask contributions.
        beginPass(cmd, p.camera->keep, p.blended, viewport(), {}, true, -1.f);
        return;
    }
    // The third clear value is all zeros. The fourth attachment loads depth.
    beginPass(cmd, p.camera->pass, p.blended, viewport(), {}, true, 0.f);
}

void UpscalePart::composite(VkCommandBuffer cmd) {
    auto& p = *state;
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.composite(recorder, lend, p.marks(), p.area()); });
}

void UpscalePart::remember(VkCommandBuffer cmd) {
    auto& p = *state;
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.remember(recorder, lend, {p.effects.over(hdr), p.kept}, p.area()); });
}

void UpscalePart::encode(VkCommandBuffer cmd, const UpscaleFrame& plan, const detail::Constants& frame,
                         const render::Perspective& eye, bool reversed, bool reset) {
    auto& p = *state;
    const auto size = viewport();
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.compose(recorder, lend, p.area()); });
    p.next = passes::temporal::Sample::from(glm::vec2(frame.jitter), size.width, size.height,
                                           frame.eyeTime.w, frame.reserved[1].x);
    reset |= !p.valid || p.next.seconds < p.last.seconds;
    const auto constants = passes::temporal::camera(p.next, reset ? p.next : p.last, plan.clipPlanes,
                                                     eye.halfExtent(), plan.phase, reversed, reset);
    using Picture = State::Picture;
    (void)p.fsr.discarded(p.fsr.pending()); // Of a list that was given up. Nobody says so here.
    const EffectContext::Lent composed = p.lent(Picture::composed, false), mask = p.lent(Picture::mask, false),
                              result = p.lent(Picture::result, true), depth{p.depth}, motion{p.motion};
    EffectContext::Recorder recorder(cmd);
    (void)p.fsr.record(p.effects, recorder, p.programs.fsr,
                       {.color = composed, .depth = depth, .motion = motion, .masks = mask, .result = result, .scene = p.sceneSize}, constants);
}

void UpscalePart::finish(VkCommandBuffer cmd) {
    auto& p = *state;
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.finish(recorder, lend, {p.shows, p.shown}, p.area(), false); });
}
void UpscalePart::finish(VkCommandBuffer cmd, const Target& linear, const Source& exposure) {
    auto& p = *state;
    p.record(cmd, [&](auto& recorder, const auto& lend) { p.view.finish(recorder, lend, linear, p.area(), true); }, exposure);
}

void UpscalePart::submitted() noexcept {
    auto& p = *state;
    if (p.fsr.submitted(p.fsr.pending())) {
        p.view.submitted();
        p.last = p.next;
        p.valid = true;
    }
}
void UpscalePart::reset() noexcept {
    state->view.cut();
    (void)state->fsr.discarded(state->fsr.pending());
    state->fsr.reset();
    state->valid = false;
}
} // namespace engine::gpu::vk

// Native staging retains this object with the same symbol on both platforms.
extern "C" const int raysynapse_upscaling = 1;
