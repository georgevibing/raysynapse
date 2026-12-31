// SPDX-License-Identifier: MIT
#include "open-sky.hpp"
#include "../passes/sky.hpp"
#include "cloud-layer.hpp"
#include "../../materials/environment.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto writeImage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto both = fs | VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto readers =
    compute | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr unsigned stride = 256, rest = detail::skyTiles;
static_assert(sizeof(detail::SkyLightStep) <= stride);

struct Kernel {
    SetLayout bindings;
    Layout layout;
    Program program;
    std::vector<VkDescriptorSet> sets;

    void make(const Context& ctx, VkDescriptorPool pool, const std::filesystem::path& directory, const char* name,
              std::initializer_list<Slot> slots, unsigned count = 1) {
        const auto d = ctx.device;
        std::vector<Slot> fields(slots);
        for (auto& field : fields)
            field.stages = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings = descriptorLayout(d, fields);
        layout = pipelineLayout(d, {bindings});
        program =
            computePipeline(ctx, layout, shader(d, directory / ("open-sky-" + std::string(name) + ".spv")));
        for (unsigned i = 0; i < count; ++i)
            sets.push_back(allocate(d, pool, bindings));
    }
    void run(VkCommandBuffer cmd, glm::uvec3 groups, unsigned index = 0) const {
        dispatch(cmd, layout, program, sets[index], groups.x, groups.y, groups.z);
    }
};

// Keep every completed subresource sampled, including the individual
// cube mips. The next frame can refresh one atlas tile or one strip of
// stars without discarding its neighbours.
void moveImage(VkCommandBuffer cmd, const Image& image, VkImageLayout before, VkImageLayout after,
               unsigned first = 0, unsigned levels = 1, unsigned layers = 1) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, levels, 0, layers};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    const auto access = [](VkImageLayout layout) -> VkAccessFlags {
        if (layout == sampled)
            return VK_ACCESS_SHADER_READ_BIT;
        if (layout == VK_IMAGE_LAYOUT_GENERAL)
            return VK_ACCESS_SHADER_WRITE_BIT;
        if (layout == destination)
            return VK_ACCESS_TRANSFER_WRITE_BIT;
        return 0;
    };
    const auto stages = [](VkImageLayout layout) -> VkPipelineStageFlags {
        if (layout == sampled)
            return readers;
        if (layout == VK_IMAGE_LAYOUT_GENERAL)
            return compute;
        if (layout == destination)
            return transfer;
        return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    };
    barrier.srcAccessMask = access(before);
    barrier.dstAccessMask = access(after);
    vkCmdPipelineBarrier(cmd, stages(before), stages(after), 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void clear(VkCommandBuffer cmd, const Image& image, unsigned levels = 1, unsigned layers = 1,
           const Buffer* bottom = nullptr) {
    moveImage(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, destination, 0, levels, layers);
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
    constexpr VkClearColorValue zero{};
    vkCmdClearColorImage(cmd, image.image, destination, &zero, 1, &range);
    if (bottom) {
        moveImage(cmd, image, destination, destination);
        const auto half = image.extent.height / 2;
        const VkBufferImageCopy copy{0,
                                     0,
                                     0,
                                     {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                     {0, int32_t(half), 0},
                                     {image.extent.width, half, 1}};
        vkCmdCopyBufferToImage(cmd, bottom->buffer, image.image, destination, 1, &copy);
    }
    moveImage(cmd, image, destination, sampled, 0, levels, layers);
}

void generate(VkCommandBuffer cmd, const Kernel& kernel, glm::uvec3 groups, const Image& image,
              unsigned index = 0, unsigned level = 0, unsigned layers = 1) {
    moveImage(cmd, image, sampled, VK_IMAGE_LAYOUT_GENERAL, level, 1, layers);
    kernel.run(cmd, groups, index);
    moveImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, sampled, level, 1, layers);
}

void share(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, compute | transfer, readers | transfer, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

View cubeView(VkDevice d, const Image& cube, unsigned mip, bool all) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = cube.image;
    info.viewType = all ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    info.format = hdr;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, all ? detail::skyCubeLevels : 1, 0, 6};
    return View::make(d, "Create Vulkan sky cube view", vkCreateImageView, &info);
}

Sampler longitude(VkDevice d) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.minFilter = info.magFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.maxLod = VK_LOD_CLAMP_NONE;
    return Sampler::make(d, "Create Vulkan sky sampler", vkCreateSampler, &info);
}
} // namespace

struct OpenSkyPass::State {
    Context& context;
    EffectContext& effects;
    Config config;
    VkRenderPass scenePass;
    VkDescriptorSetLayout scene;
    VkSampleCountFlagBits samples;
    bool reversed{};
    detail::SkyWork work;
    passes::sky::Schedule schedule;
    bool blank = true, galaxyNew = false, pending = false;
    unsigned newest{}, next{};
    VkExtent2D viewport{};
    uint64_t bytes{};
    Pool pool;
    Sampler smooth, around;
    Buffer frames, parts, steps, lobes, distant, overs, local;
    Image through, view, haze, cube, shown, none, galaxy;
    std::array<Image, 2> again;
    std::array<Image, 3> atlases;
    View whole;
    std::array<View, detail::skyCubeLevels> levels;
    Kernel beam, scatter, paint, milky, far, sphere, smaller, tile, table, slopes, blend, shine;
    SetLayout maps;
    Layout layout;
    Program background, stars;
    std::array<VkDescriptorSet, 2> looks{};
    std::unique_ptr<CloudGraph> graph;
    std::unique_ptr<CloudLayer> cover;

    Image image(glm::uvec2 size, VkFormat format = hdr, unsigned mips = 1, unsigned faces = 1) {
        Image result(context, {size.x, size.y}, format,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT, mips, faces, VK_SAMPLE_COUNT_1_BIT,
                     faces == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0);
        for (unsigned i = 0; i < mips; ++i)
            bytes +=
                (format == hdr ? 8ull : 4ull) * faces * std::max(1u, size.x >> i) * std::max(1u, size.y >> i);
        return result;
    }

    State(Context& ctx, EffectContext& shared, const Config& cfg, const Quality& quality, VkRenderPass target,
          VkDescriptorSetLayout sceneBindings)
        : context(ctx), effects(shared), config(cfg), scenePass(target), scene(sceneBindings),
          samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
          reversed(quality.reversedDepth) {
        config.vulkanSurface = nullptr;
        const auto& limits = ctx.properties.limits;
        if (!ctx.features.independentBlend || limits.maxComputeWorkGroupInvocations < 256 ||
            limits.maxComputeWorkGroupSize[0] < 256 || stride % limits.minUniformBufferOffsetAlignment)
            throw std::invalid_argument("Open sky needs Vulkan independentBlend and 256-lane compute groups");
        work.track = detail::SkyTrack(1 + unsigned(maxTargets));
        work.clouds = detail::CloudWork(1 + unsigned(maxTargets));
        if (const auto* probe = quality.probeEnvironment) {
            work.fixed = true;
            work.tile = materials::ibl::tileSize(probe->width, probe->height);
            const auto pixels = std::as_bytes(std::span(probe->rgba16f));
            if (pixels.size() != 4ull * work.tile * 3 * work.tile * 8)
                throw std::invalid_argument("Invalid Vulkan sky probe dimensions");
            local = Buffer(ctx, pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            local.write(pixels.data(), pixels.size());
        }
        through = image(detail::skyThroughSize);
        for (auto& old : again)
            old = image(detail::skyAgainSize);
        view = image(detail::skyViewSize);
        haze = image(detail::skyViewSize);
        none = image(glm::uvec2(1));
        cube = image(glm::uvec2(detail::skyCube), hdr, detail::skyCubeLevels, 6);
        whole = cubeView(ctx.device, cube, 0, true);
        for (unsigned i = 0; i < levels.size(); ++i)
            levels[i] = cubeView(ctx.device, cube, i, false);
        for (auto& atlas : atlases)
            atlas = image({4 * work.tile, 3 * work.tile});
        shown = image({4 * work.tile, (work.fixed ? 6 : 3) * work.tile});
        frames = Buffer(ctx, sizeof(detail::SkyFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        parts = Buffer(ctx, sizeof(detail::AirFarFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        steps = Buffer(ctx, stride * detail::SkyWork::STEPS, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        overs = Buffer(ctx, sizeof(detail::CloudOver), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        constexpr auto gpu = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        lobes = Buffer(ctx, 12 * 16, gpu, Buffer::Placement::local);
        distant = Buffer(ctx, 6 * 16, gpu | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Buffer::Placement::local);
        bytes += frames.size + parts.size + steps.size + overs.size + lobes.size + distant.size;
        smooth = sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        around = longitude(ctx.device);
        pool = descriptorPool(ctx.device, 64,
                              {{uniform, 64}, {texture, 96}, {writeImage, 64}, {filter, 64}, {storage, 8}});
        programs();
    }

    void programs();
    void plan(unsigned slot, const render::OpenSky&, const render::Perspective&, detail::SkyWork::Inputs,
              const Image& color, const Image& motion, const Image& depth);
    void encode(VkCommandBuffer);
};

void OpenSkyPass::State::programs() {
    const auto d = context.device;
    const auto& dir = config.shaderDirectory;
    beam.make(context, pool, dir, "through", {{0, uniform}, {8, writeImage}});
    scatter.make(context, pool, dir, "again",
                 {{0, uniform}, {1, filter}, {3, texture}, {4, texture}, {8, writeImage}}, 2);
    paint.make(context, pool, dir, "view",
               {{0, uniform}, {1, filter}, {3, texture}, {4, texture}, {8, writeImage}, {9, writeImage}});
    milky.make(context, pool, dir, "galaxy", {{0, uniform}, {8, writeImage}});
    far.make(context, pool, dir, "far",
             {{0, uniform}, {1, filter}, {3, texture}, {4, texture}, {7, uniform}, {8, storage}});
    sphere.make(context, pool, dir, "whole",
                {{0, uniform},
                 {1, filter},
                 {2, filter},
                 {3, texture},
                 {4, texture},
                 {5, texture},
                 {6, uniform},
                 {7, texture},
                 {8, writeImage},
                 {9, texture},
                 {10, texture}});
    smaller.make(context, pool, dir, "smaller", {{3, texture}, {8, writeImage}}, detail::skyCubeLevels - 1);
    tile.make(context, pool, dir, "tile", {{1, uniform}, {2, filter}, {3, texture}, {8, writeImage}}, rest);
    table.make(context, pool, dir, "table", {{1, uniform}, {8, writeImage}}, unsigned(atlases.size()));
    slopes.make(context, pool, dir, "lobes", {{1, uniform}, {3, texture}, {8, storage}});
    blend.make(context, pool, dir, "blend", {{1, uniform}, {3, texture}, {4, texture}, {8, writeImage}});
    shine.make(context, pool, dir, "shine", {{1, uniform}, {3, storage}, {8, storage}});
    const auto step = [&](VkDescriptorSet group, unsigned index = rest, unsigned at = 1) {
        bindBuffer(d, group, at, uniform, steps, index * stride, sizeof(detail::SkyLightStep));
    };
    for (auto* program : {&beam, &scatter, &paint, &milky, &far, &sphere})
        for (auto group : program->sets)
            bindBuffer(d, group, 0, uniform, frames);
    bindStorageImage(d, beam.sets[0], 8, through.view);
    for (auto* program : {&scatter, &paint, &far})
        for (auto group : program->sets) {
            bindSampler(d, group, 1, smooth);
            bindTexture(d, group, 3, through.view);
        }
    for (unsigned i = 0; i < 2; ++i) {
        bindTexture(d, scatter.sets[i], 4, again[1 - i].view);
        bindStorageImage(d, scatter.sets[i], 8, again[i].view);
    }
    bindStorageImage(d, paint.sets[0], 8, view.view);
    bindStorageImage(d, paint.sets[0], 9, haze.view);
    bindBuffer(d, far.sets[0], 7, uniform, parts);
    const auto all = sphere.sets[0];
    bindSampler(d, all, 1, smooth);
    bindSampler(d, all, 2, around);
    bindTexture(d, all, 3, view.view);
    bindTexture(d, all, 4, haze.view);
    bindTexture(d, all, 5, through.view);
    step(all, rest, 6);
    bindStorageImage(d, all, 8, levels[0]);
    for (unsigned i = 1; i < levels.size(); ++i) {
        bindTexture(d, smaller.sets[i - 1], 3, levels[i - 1]);
        bindStorageImage(d, smaller.sets[i - 1], 8, levels[i]);
    }
    for (unsigned i = 0; i < rest; ++i) {
        step(tile.sets[i], i);
        bindSampler(d, tile.sets[i], 2, smooth);
        bindTexture(d, tile.sets[i], 3, whole);
    }
    for (unsigned i = 0; i < atlases.size(); ++i) {
        step(table.sets[i]);
        bindStorageImage(d, table.sets[i], 8, atlases[i].view);
    }
    step(slopes.sets[0]);
    bindTexture(d, slopes.sets[0], 3, levels[4]);
    bindBuffer(d, slopes.sets[0], 8, storage, lobes);
    step(blend.sets[0]);
    bindStorageImage(d, blend.sets[0], 8, shown.view);
    step(shine.sets[0]);
    bindBuffer(d, shine.sets[0], 3, storage, lobes);
    bindBuffer(d, shine.sets[0], 8, storage, distant);

    maps = descriptorLayout(d, {{0, uniform, both},
                                {1, filter, both},
                                {2, filter, fs},
                                {3, texture, both},
                                {4, texture, fs},
                                {5, texture, fs},
                                {6, texture, both},
                                {7, texture, fs},
                                {8, texture, fs},
                                {9, uniform, fs}});
    layout = pipelineLayout(d, {scene, maps});
    for (auto& group : looks) {
        group = allocate(d, pool, maps);
        bindBuffer(d, group, 0, uniform, frames);
        bindSampler(d, group, 1, smooth);
        bindSampler(d, group, 2, around);
        bindTexture(d, group, 3, through.view);
        bindTexture(d, group, 4, view.view);
        bindTexture(d, group, 5, haze.view);
        bindBuffer(d, group, 9, uniform, overs);
    }
    const auto make = [&](std::string prefix, bool additive) {
        const auto vs = shader(d, dir / (prefix + "vs.spv"));
        const auto ps = shader(d, dir / (prefix + "ps.spv"));
        return graphics(context, {.pass = scenePass,
                            .layout = layout,
                            .vs = vs,
                            .ps = ps,
                            .mesh = false,
                            .twoSided = true,
                            .depthWrite = false,
                            .dual = true,
                            .samples = samples,
                            .compare = VK_COMPARE_OP_EQUAL,
                            .additive = additive});
    };
    background = make("open-sky-", false);
    stars = make("open-sky-stars-", true);
}

void OpenSkyPass::State::plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera,
                              detail::SkyWork::Inputs inputs, const Image& color, const Image& motion,
                              const Image& depth) {
    // A previous attempt can fail after planning but before submit. Rebuild
    // temporal tables on retry, never publish an unrecorded scattering turn.
    if (pending) {
        work.track.forget();
        work.clouds.forget();
        if (graph)
            graph->lost();
    } else if (graph)
        graph->next(effects);
    pending = true;
    if (!blank)
        local = {};
    schedule.plan(work, slot, sky, camera, inputs, newest, blank, [&] {
        if (!graph) {
            if (!context.features.shaderStorageImageExtendedFormats)
                throw std::invalid_argument("Vulkan clouds need storage image extended formats");
            graph = std::make_unique<CloudGraph>(detail::clouds::programs, detail::CLOUD_GIVEN);
        }
        return true;
    });
    viewport = {inputs.size.x, inputs.size.y};
    const auto& now = work.now;
    const auto& clouds = work.clouds;
    const auto d = context.device;
    next = schedule.newest();
    frames.write(&now.frame, sizeof(now.frame));
    std::array<std::byte, stride * detail::SkyWork::STEPS> blocks{};
    for (unsigned i = 0; i < work.light.size(); ++i)
        std::memcpy(blocks.data() + i * stride, &work.light[i], sizeof(work.light[i]));
    steps.write(blocks.data(), blocks.size());
    const detail::CloudOver empty{};
    overs.write(clouds.on ? &clouds.over : &empty, sizeof(empty));
    if (now.strips && (galaxy.extent.width != now.galaxy.x || galaxy.extent.height != now.galaxy.y)) {
        const auto old = 4ull * galaxy.extent.width * galaxy.extent.height;
        galaxy = image(now.galaxy, output);
        bytes -= old;
        galaxyNew = true;
        bindStorageImage(d, milky.sets[0], 8, galaxy.view);
    }
    const auto skyMap = galaxy.view ? galaxy.view : none.view;
    bindTexture(d, paint.sets[0], 4, again[next].view);
    bindTexture(d, far.sets[0], 4, again[next].view);
    if (graph) {
        const std::array<const Image*, detail::CLOUD_GIVEN> given{&through, &again[next], &view, &haze, &depth};
        for (unsigned i = 0; i < given.size(); ++i)
            graph->give(i, effects.source(*given[i]));
        graph->begin(effects, slot, clouds.items, clouds.list);
    }
    if (clouds.on) {
        if (!cover)
            cover = std::make_unique<CloudLayer>(context, config, scenePass, scene, samples, reversed, frames,
                                                 overs, smooth);
        cover->prepare(clouds, *graph, effects, color, motion, depth);
    }
    for (unsigned i = 0; i < looks.size(); ++i) {
        const bool own = i && clouds.on && clouds.own;
        bindTexture(d, looks[i], 6, skyMap);
        bindTexture(d, looks[i], 7, own ? graph->source(effects, clouds.high).view : none.view);
        bindTexture(d, looks[i], 8, own ? graph->source(effects, clouds.shafts).view : none.view);
    }
    bindTexture(d, sphere.sets[0], 7, clouds.on ? graph->source(effects, clouds.whole[1]).view : none.view);
    bindTexture(d, sphere.sets[0], 9, clouds.on ? graph->source(effects, clouds.whole[0]).view : none.view);
    bindTexture(d, sphere.sets[0], 10, skyMap);
    for (const auto& op : schedule.lighting()) {
        if (op.pass == passes::sky::Light::tile)
            bindStorageImage(d, tile.sets[op.snapshot], 8, atlases[op.output].view);
        if (op.pass == passes::sky::Light::blend) {
            bindTexture(d, blend.sets[0], 3, atlases[now.shine.older].view);
            bindTexture(d, blend.sets[0], 4, atlases[now.shine.newer].view);
        }
    }
}

void OpenSkyPass::State::encode(VkCommandBuffer cmd) {
    using passes::sky::Air;
    using passes::sky::Light;
    if (blank) {
        for (const Image* map : {&through, &again[0], &again[1], &view, &haze, &none})
            clear(cmd, *map);
        for (auto& atlas : atlases)
            clear(cmd, atlas);
        clear(cmd, cube, detail::skyCubeLevels, 6);
        clear(cmd, shown, 1, 1, local.buffer ? &local : nullptr);
        vkCmdFillBuffer(cmd, lobes.buffer, 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd, distant.buffer, 0, VK_WHOLE_SIZE, 0);
        share(cmd);
    }
    if (galaxyNew)
        clear(cmd, galaxy);
    for (const auto& op : schedule.atmosphere()) {
        switch (op.pass) {
        case Air::through:
            generate(cmd, beam, op.groups, through);
            break;
        case Air::scatter:
            generate(cmd, scatter, op.groups, again[op.target], op.target);
            break;
        case Air::galaxy:
            generate(cmd, milky, op.groups, galaxy);
            break;
        case Air::view:
            moveImage(cmd, view, sampled, VK_IMAGE_LAYOUT_GENERAL);
            moveImage(cmd, haze, sampled, VK_IMAGE_LAYOUT_GENERAL);
            paint.run(cmd, op.groups);
            moveImage(cmd, view, VK_IMAGE_LAYOUT_GENERAL, sampled);
            moveImage(cmd, haze, VK_IMAGE_LAYOUT_GENERAL, sampled);
            break;
        }
    }
    if (graph) {
        EffectContext::Recorder recorder(cmd);
        graph->run(effects, recorder, work.clouds.list.before, "Clouds and their light");
    }
    for (const auto& op : schedule.lighting()) {
        switch (op.pass) {
        case Light::table:
            generate(cmd, table, op.groups, atlases[op.output], op.output);
            break;
        case Light::whole:
            generate(cmd, sphere, op.groups, cube, 0, 0, 6);
            break;
        case Light::smaller:
            generate(cmd, smaller, op.groups, cube, op.input, op.output, 6);
            break;
        case Light::tile:
            generate(cmd, tile, op.groups, atlases[op.output], op.snapshot);
            break;
        case Light::lobes:
            slopes.run(cmd, op.groups);
            share(cmd);
            break;
        case Light::blend:
            generate(cmd, blend, op.groups, shown);
            break;
        case Light::shine:
            shine.run(cmd, op.groups);
            share(cmd);
            break;
        }
    }
}

OpenSkyPass::OpenSkyPass(Context& ctx, EffectContext& effects, const Config& cfg, const Quality& quality, VkRenderPass target,
                         VkDescriptorSetLayout scene)
    : state(std::make_unique<State>(ctx, effects, cfg, quality, target, scene)) {}
OpenSkyPass::~OpenSkyPass() = default;

void OpenSkyPass::retain(OpenSkyPass& previous) noexcept {
    // Keep the tables, graph and scheduling together. In particular, a cut
    // invalidates per-view rays but does not restart the weather simulation.
    state.swap(previous.state);
    auto& sky = *state;
    auto& replacement = *previous.state;
    // The overlay framebuffer and its depth binding belong to the old
    // camera. Recreate them on demand. plan() supplies all external graph
    // inputs again, including the new camera's depth, before any dispatch.
    sky.cover.reset();
    std::swap(sky.samples, replacement.samples);
    std::swap(sky.scenePass, replacement.scenePass);
    std::swap(sky.scene, replacement.scene);
    // The sky map layout is identical for both sample counts. Keep its
    // descriptor sets with their images and use the new scene layout.
    std::swap(sky.layout, replacement.layout);
    std::swap(sky.background, replacement.background);
    std::swap(sky.stars, replacement.stars);
}

void OpenSkyPass::plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera,
                       detail::SkyWork::Inputs inputs, const Image& color, const Image& motion,
                       const Image& depth) {
    state->plan(slot, sky, camera, inputs, color, motion, depth);
}

void OpenSkyPass::encode(VkCommandBuffer cmd) {
    state->encode(cmd);
}

void OpenSkyPass::farAir(VkCommandBuffer cmd, const Buffer& air, const detail::AirTable& table) {
    auto& p = *state;
    const auto frame = detail::airFarFrame(table);
    p.parts.write(&frame, sizeof(frame));
    bindBuffer(p.context.device, p.far.sets[0], 8, storage, air);
    share(cmd);
    p.far.run(cmd, {detail::airAcross / 8, detail::airAcross / 8, 1});
    share(cmd);
}

void OpenSkyPass::draw(VkCommandBuffer cmd, bool mirrored) const {
    const auto& p = *state;
    const auto& clouds = p.work.clouds;
    const bool own = clouds.on && clouds.own && !mirrored;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 1, 1, &p.looks[own], 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.background);
    vkCmdDraw(cmd, 3, 1, p.reversed ? 3 : 0, 0);
    if (p.work.stars) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.stars);
        vkCmdDraw(cmd, 3, p.work.stars, p.reversed ? 3 : 0, 0);
    }
    if (clouds.on && !own)
        p.cover->whole(cmd);
}

void OpenSkyPass::over(VkCommandBuffer cmd, VkDescriptorSet scene) {
    auto& p = *state;
    EffectContext::Recorder recorder(cmd);
    p.graph->run(p.effects, recorder, p.work.clouds.list.after, "Clouds");
    p.cover->over(cmd, scene, p.viewport, unsigned(p.work.clouds.bolts.size()));
}

void OpenSkyPass::submitted() noexcept {
    auto& p = *state;
    p.newest = p.next;
    p.pending = p.blank = p.galaxyNew = false;
}

void OpenSkyPass::release(unsigned slot) {
    state->work.release(slot);
    if (state->graph)
        state->graph->release(slot);
}

VkImageView OpenSkyPass::atlas() const {
    return state->shown.view;
}
const Buffer& OpenSkyPass::shares() const {
    return state->distant;
}
const Buffer* OpenSkyPass::shadow() const {
    return cloudy() ? &state->graph->buffer(detail::CLOUD_SHADOW) : nullptr;
}
float OpenSkyPass::scale() const {
    return state->work.stored;
}
glm::vec2 OpenSkyPass::carried() const {
    return state->work.clouds.carried();
}
glm::vec3 OpenSkyPass::lightning() const {
    return state->work.lightning();
}
detail::FlashHead OpenSkyPass::strike() const {
    return detail::flashHead(state->work.clouds.lightning);
}
bool OpenSkyPass::mayFlash() const {
    return state->work.clouds.mayFlash;
}
OpenSkyPass::CloudInputs OpenSkyPass::cloudInputs() const {
    const auto& p = *state;
    const auto& c = p.work.clouds;
    CloudInputs in;
    if (!c.on || !c.own || c.high == detail::CLOUD_NOTHING)
        return in;
    in.active = true;
    in.sky = &p.frames;
    in.high = &c.highConstants;
    in.used = glm::vec2(c.over.used);
    const std::array<uint32_t, CloudInputs::count> sources{
        c.high, detail::HIGH_AIR, detail::HIGH_FIBRES, detail::HIGH_CELLS, detail::HIGH_WIDE, detail::HIGH_OPTICS};
    for (unsigned i = 0; i != sources.size(); ++i)
        in.images[i] = p.graph->source(p.effects, sources[i]).view;
    return in;
}

bool OpenSkyPass::marched() const {
    return state->work.clouds.marched;
}
bool OpenSkyPass::cloudy() const {
    return state->work.clouds.on;
}
bool OpenSkyPass::waits() const {
    return state->work.waits();
}
bool OpenSkyPass::arrives(unsigned slot) const {
    return state->work.clouds.arrives(slot);
}
unsigned OpenSkyPass::age() const {
    return state->work.track.age();
}
uint64_t OpenSkyPass::memory() const {
    const auto& p = *state;
    return p.bytes + (p.graph ? p.graph->memory() : 0) + (p.cover ? p.cover->memory() : 0);
}
} // namespace engine::gpu::vk
