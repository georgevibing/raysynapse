// SPDX-License-Identifier: MIT
#include "weather-pass.hpp"
#include "weather-drops.hpp"
#include "geometry.hpp"
#include "material.hpp"
#include "../passes/view-plan.hpp"
#include "../../render/encode.hpp"

namespace engine::gpu::vk {
void AirVolume::begin(VkCommandBuffer cmd) const {
    const auto copy = sky.shadow ? passes::weather::cloudCopy(table, sky.shadow->size, buffer.size)
                                 : passes::weather::Transfer{};
    VkMemoryBarrier prior{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    prior.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    prior.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &prior, 0, nullptr, 0, nullptr);
    const auto header = detail::airHeader(table);
    vkCmdUpdateBuffer(cmd, buffer.buffer, 0, sizeof(header), header.data());
    if (sky.shadow) {
        const VkBufferCopy region{copy.source, copy.target, copy.bytes};
        vkCmdCopyBuffer(cmd, sky.shadow->buffer, buffer.buffer, 1, &region);
    }
}

namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto transferStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto computeStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto depth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr auto format = VK_FORMAT_D32_SFLOAT;
constexpr auto across = detail::shelterAcross;
constexpr VkExtent2D shelterSize{across, across};
constexpr auto airUse = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

Pass shelterPass(VkDevice device) {
    const VkAttachmentDescription z{0,
                                    format,
                                    VK_SAMPLE_COUNT_1_BIT,
                                    VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    VK_ATTACHMENT_STORE_OP_STORE,
                                    VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                    VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                    VK_IMAGE_LAYOUT_UNDEFINED,
                                    sampled};
    const VkAttachmentReference target{0, depth};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &target;
    const VkSubpassDependency ready{0,
                                    VK_SUBPASS_EXTERNAL,
                                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                    computeStage,
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                    VK_ACCESS_SHADER_READ_BIT};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = info.subpassCount = info.dependencyCount = 1;
    info.pAttachments = &z;
    info.pSubpasses = &subpass;
    info.pDependencies = &ready;
    return Pass::make(device, "Create Vulkan shelter pass", vkCreateRenderPass, &info);
}

void publish(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags writes, VkPipelineStageFlags dst,
             VkAccessFlags reads) {
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = writes;
    ready.dstAccessMask = reads;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &ready, 0, nullptr, 0, nullptr);
}
} // namespace

struct WeatherPass::State {
    Context& context;
    std::optional<WeatherDrops> rain;
    Sampler wrap;
    Pass shelter;
    SetLayout bindings, computeBindings;
    Layout layout, computeLayout;
    Pool pool;
    VkDescriptorSet set{}, packSet{};
    MaterialPass casters;
    Program pack, squares, mask, sky, shade;
    Buffer page;
    AirVolume air;
    Image heights;
    Framebuffer target;

    struct View {
        Buffer map;
        unsigned generation{};
        detail::ShadeHeld shade;
    };
    std::array<View, maxTargets + 1> views;
    struct Held {
        detail::AirTable table;
        unsigned slot{}, generation{};
    } held{}, next{};
    passes::weather::Camera camera;
    passes::weather::Uploads uploads;
    bool changed{}, lobes{}, shadeChanged{};
    detail::ShadeHeld flash;

    State(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry,
          VkRenderPass scenePass, VkPipelineLayout sceneLayout, const Buffer& frame, const Image& normals,
          const Pages* pages)
        : context(ctx) {
        if (!quality.weather)
            return;
        rain.emplace(ctx, config, frame, normals, pages);
        const auto d = ctx.device;
        const auto load = [&](const char* name) { return shader(d, config.shaderDirectory / name); };
        const bool split = !ctx.features.independentBlend;
        sky =
            graphics(ctx, {.pass = scenePass,
                         .layout = sceneLayout,
                         .vs = load("weather-sky-vs.spv"),
                         .ps = load("weather-sky-ps.spv"),
                         .mesh = false,
                         .twoSided = true,
                         .depthWrite = false,
                         .blended = true,
                         .premultiplied = true,
                         .dual = !split,
                         .samples = quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
                         .compare = VK_COMPARE_OP_EQUAL,
                         .subpass = split ? 1u : 0u});
        (void)depthFormat(ctx, {.usage = sampledDepthUsage, .requireD32 = true});
        shelter = shelterPass(d);
        wrap = sampler(d, VK_SAMPLER_ADDRESS_MODE_REPEAT,
                       ctx.features.samplerAnisotropy
                           ? (std::min)(8.f, ctx.properties.limits.maxSamplerAnisotropy)
                           : 1.f);
        bindings = descriptorLayout(d, {{0, uniform}, {1, storage}, {2, filter, fragment}});
        layout = materialLayout(d, bindings, geometry);
        pool = descriptorPool(d, 2, {{uniform, 1}, {storage, 2}, {filter, 1}, {texture, 1}});
        set = allocate(d, pool, bindings);
        page = Buffer(ctx, sizeof(detail::PageFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        bindBuffer(d, set, 0, uniform, page);
        bindSampler(d, set, 2, wrap);
        MaterialShaders stages(ctx, config.shaderDirectory, quality);
        const auto vs = stages("page-vs"), ps = stages("page-ps");
        casters.build(stages,
                      {.pass = shelter,
                       .layout = layout,
                       .vs = vs,
                       .ps = ps,
                       .compare = VK_COMPARE_OP_GREATER,
                       .depthOnly = true},
                      "page", "page-ps");
        computeBindings = descriptorLayout(d, {{3, texture, compute}, {21, storage, compute}});
        computeLayout = pipelineLayout(d, {computeBindings});
        packSet = allocate(d, pool, computeBindings);
        pack = computePipeline(ctx, computeLayout, load("weather-shelter.spv"));
        squares = computePipeline(ctx, computeLayout, load("weather-squares.spv"));
        mask = computePipeline(ctx, computeLayout, load("weather-mask.spv"));
        if (quality.openSky)
            shade = computePipeline(ctx, computeLayout, load("weather-shade.spv"));
    }

    void prepareShelter(View& view, const detail::Constants& constants, const Buffer& instances) {
        const auto d = context.device;
        if (!target) {
            heights = Image(context, shelterSize, format, sampledDepthUsage, VK_IMAGE_ASPECT_DEPTH_BIT);
            target = framebuffer(d, shelter, shelterSize, std::array{heights.view});
            bindTexture(d, packSet, 3, heights.view);
        }
        if (!view.map.buffer)
            view.map = Buffer(context, detail::shelterBytes, airUse | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              Buffer::Placement::local);
        const detail::PageFrame values{.matrix = detail::shelterMatrix(camera.work.shelter->place),
                                       .motion = {constants.temporal.z, constants.eyeTime.w, 0, 0}};
        page.write(&values, sizeof(values));
        bindBuffer(d, set, 1, storage, instances);
        bindBuffer(d, packSet, 21, storage, view.map);
    }

    void draw(VkCommandBuffer cmd, const Geometry& geometry) const {
        const auto& plan = *camera.work.shelter;
        const auto& map = views[next.slot].map;
        const auto header = detail::shelterHeader(plan.place);
        vkCmdUpdateBuffer(cmd, map.buffer, 0, sizeof(header), header.data());
        if (!shadeChanged)
            vkCmdFillBuffer(cmd, map.buffer, detail::shadeAt, detail::shadeBytes, 0);
        const VkClearValue zero{};
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = shelter;
        info.framebuffer = target;
        info.renderArea.extent = shelterSize;
        info.clearValueCount = 1;
        info.pClearValues = &zero;
        vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{0, float(across), float(across), -float(across), 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &info.renderArea);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        const auto& materials = geometry.current();
        DrawBindings bound;
        render::encodeInstances(
            plan.ranges, plan.draws, geometry.runs,
            [&](unsigned, unsigned material) {
                bound.bindSet1(cmd, layout, materials.at(material));
                casters.bind(cmd, layout, geometry, material, lobes, bound);
            },
            [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
                vkCmdDrawIndexed(cmd, count, copies, first, 0, id);
            });
        vkCmdEndRenderPass(cmd);
        constexpr auto use = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        publish(cmd, transferStage, VK_ACCESS_TRANSFER_WRITE_BIT, computeStage, use);
        using passes::weather::Roof;
        for (const auto& step : passes::weather::shelter) {
            VkPipeline pipeline{};
            switch (step.pass) {
            case Roof::pack:
                pipeline = pack;
                break;
            case Roof::squares:
                pipeline = squares;
                break;
            case Roof::mask:
                pipeline = mask;
                break;
            }
            if (step.pass != Roof::pack)
                publish(cmd, computeStage, VK_ACCESS_SHADER_WRITE_BIT, computeStage, use);
            dispatch(cmd, computeLayout, pipeline, packSet, step.groups.x, step.groups.y, step.groups.z);
        }
    }

    void shadow(VkCommandBuffer cmd) const {
        // The shade depends on the strike and the eye as well as the roof.
        // Renew only this tail of an otherwise unchanged map.
        const auto& map = views[next.slot].map;
        vkCmdUpdateBuffer(cmd, map.buffer, detail::shadeAt, sizeof(flash.header), flash.header.data());
        publish(cmd, transferStage | computeStage, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                computeStage, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        dispatch(cmd, computeLayout, shade, packSet, passes::weather::shadeGroups, 1);
    }
};

WeatherPass::WeatherPass(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry,
                         VkRenderPass scenePass, VkPipelineLayout sceneLayout, const Buffer& frame,
                         const Image& normals, const Pages* pages)
    : state(std::make_unique<State>(ctx, config, quality, geometry, scenePass, sceneLayout, frame, normals,
                                    pages)) {}
WeatherPass::~WeatherPass() = default;

void WeatherPass::replacePages(const Pages& pages) {
    if (state->rain)
        state->rain->replacePages(pages);
}

bool WeatherPass::activeWeather() const noexcept {
    return state->rain.has_value();
}

void WeatherPass::prepare(unsigned slot, const passes::view::Air& air, const Effects& effects, const detail::Constants& frame,
                          const Buffer& instances, const Buffer& lights, VkDescriptorSet sceneSet, const Image& historyWrite,
                          const SkyMedia& sky) {
    auto& p = *state;
    auto& view = p.views.at(slot);
    p.camera = air.camera;
    p.lobes = !effects.disableLobes;
    const auto& work = p.camera.work;
    const auto& table = air.table;
    if (p.air.prepare(p.context, table, sky))
        p.held = {};
    bindBuffer(p.context.device, sceneSet, 12, storage, p.air.buffer);
    if (p.rain)
        p.rain->prepare(p.context, work.drops, lights, p.air.buffer, historyWrite);

    // Keep a map for each view. Repeat the transfer only when a different
    // view occupied the shared volume or a section of the table moved.
    p.next = {table, slot, work.shelter ? work.shelter->generation : 0};
    p.changed = work.shelter && (!view.map.buffer || view.generation != p.next.generation);
    if (p.changed)
        p.prepareShelter(view, frame, instances);
    p.shadeChanged = false;
    if (work.shelter && p.shade && sky.strike.base.w > 0) {
        p.flash = {detail::shadeHead(work.shelter->place, frame.eyeTime, sky.strike.base, sky.strike.foot),
                   p.next.generation};
        p.shadeChanged = p.changed || p.flash != view.shade;
        if (p.shadeChanged && !p.changed)
            bindBuffer(p.context.device, p.packSet, 21, storage, view.map);
    }
    const bool moved = p.held.table != table;
    const bool replace = p.changed || moved || p.held.slot != slot || p.held.generation != p.next.generation;
    p.uploads = passes::weather::uploads(table, moved, replace, p.shadeChanged);
}

void WeatherPass::encode(VkCommandBuffer cmd, const Geometry& geometry) const {
    const auto& p = *state;
    if (p.changed)
        p.draw(cmd, geometry);
    if (p.shadeChanged)
        p.shadow(cmd);
    if (p.changed || p.shadeChanged)
        publish(cmd, computeStage | transferStage, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                transferStage, VK_ACCESS_TRANSFER_READ_BIT);
    p.air.begin(cmd);
    const auto air = p.air.buffer.buffer;
    const auto& copy = p.uploads.heights;
    if (copy.bytes) {
        const VkBufferCopy region{copy.source, copy.target, copy.bytes};
        vkCmdCopyBuffer(cmd, p.views[p.next.slot].map.buffer, air, 1, &region);
    }
    if (p.uploads.ground) {
        const auto offset = p.uploads.ground;
        const auto& words = p.camera.work.header;
        vkCmdUpdateBuffer(cmd, air, offset, sizeof(words), words.data());
        if (p.uploads.tile) {
            const auto& tile = detail::groundTile();
            constexpr auto bytes = detail::groundBytes - sizeof(words);
            static_assert(bytes <= 65536);
            vkCmdUpdateBuffer(cmd, air, offset + sizeof(words), bytes, tile.data());
        }
    }
    if (p.uploads.medium) {
        const auto offset = p.uploads.medium;
        const auto* shares = p.air.sky.shares;
        const auto begin = shares ? 12u : 0u;
        if (shares) {
            const VkBufferCopy region{AirVolume::everywhere, offset, begin};
            vkCmdCopyBuffer(cmd, shares->buffer, air, 1, &region);
        }
        const auto& medium = p.camera.work.medium;
        const auto* data = reinterpret_cast<const std::byte*>(&medium);
        vkCmdUpdateBuffer(cmd, air, offset + begin, sizeof(medium) - begin, data + begin);
    }
    publish(cmd, transferStage, VK_ACCESS_TRANSFER_WRITE_BIT,
            computeStage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
}

void WeatherPass::background(VkCommandBuffer cmd, bool reversed) const {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state->sky);
    vkCmdDraw(cmd, 3, 1, reversed ? 3 : 0, 0);
}
void WeatherPass::drops(VkCommandBuffer cmd, VkFramebuffer framebuffer) const {
    if (state->rain)
        state->rain->encode(cmd, framebuffer, state->air.sky.shares);
}
void WeatherPass::submitted() noexcept {
    auto& p = *state;
    if (p.changed)
        p.views[p.next.slot].generation = p.next.generation;
    if (p.shadeChanged)
        p.views[p.next.slot].shade = p.flash;
    p.held = p.next;
    p.camera.work.shelter = nullptr;
}
void WeatherPass::forget(unsigned slot) noexcept {
    auto& p = *state;
    if (slot < p.views.size())
        p.views[slot] = {};
    if (p.held.slot == slot)
        p.held = {};
}
uint64_t WeatherPass::memory() const noexcept {
    const auto& p = *state;
    uint64_t bytes = p.page.size + (p.rain ? p.rain->memory() : 0);
    if (p.heights.image)
        bytes += 4ull * across * across;
    for (const auto& view : p.views)
        bytes += view.map.size;
    return bytes;
}
const Buffer& WeatherPass::volume() const {
    return state->air.buffer;
}
const detail::AirTable& WeatherPass::table() const {
    return state->air.table;
}
const Buffer* WeatherPass::shares() const {
    return state->air.sky.shares;
}
VkRenderPass WeatherPass::overlay() const {
    return state->rain ? state->rain->overlay.value : VK_NULL_HANDLE;
}
} // namespace engine::gpu::vk
