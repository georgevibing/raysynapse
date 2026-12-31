// SPDX-License-Identifier: MIT
#include "open-sky.hpp"
#include "cloud-layer.hpp"
#include "../../materials/environment.hpp"

#include <stdexcept>
#include <utility>

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto both = fs | VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto written = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;

// Stars read the tables while their corners are placed, and copies take the light. The effects order compute and pixels only.
void share(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, written, written | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         1, &memory, 0, nullptr, 0, nullptr);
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
    SkyTables tables;
    EffectContext::Source depth; // Of this frame, which ends the clouds.
    bool pending = false;
    VkExtent2D viewport{};
    Pool pool;
    Sampler smooth, around;
    SetLayout maps;
    Layout layout;
    Program background, stars;
    std::array<VkDescriptorSet, 2> looks{};
    std::unique_ptr<CloudLayer> cover;

    State(Context& ctx, EffectContext& shared, const Config& cfg, const Quality& quality, VkRenderPass target,
          VkDescriptorSetLayout sceneBindings)
        : context(ctx), effects(shared), config(cfg), scenePass(target), scene(sceneBindings),
          samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
          reversed(quality.reversedDepth) {
        config.vulkanSurface = nullptr;
        const auto& limits = ctx.properties.limits;
        if (!ctx.features.independentBlend || limits.maxComputeWorkGroupInvocations < 256 ||
            limits.maxComputeWorkGroupSize[0] < 256)
            throw std::invalid_argument("Open sky needs Vulkan independentBlend and 256-lane compute groups");
        const auto* probe = quality.probeEnvironment;
        tables.create(effects, probe ? materials::ibl::tileSize(probe->width, probe->height) : detail::skyTile,
                      probe ? std::span<const std::uint16_t>(probe->rgba16f) : std::span<const std::uint16_t>{},
                      1 + unsigned(maxTargets));
        smooth = sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        around = longitude(ctx.device);
        pool = descriptorPool(ctx.device, 2, {{uniform, 4}, {texture, 12}, {filter, 4}});
        programs();
    }

    void programs();
    void plan(unsigned slot, const render::OpenSky&, const render::Perspective&, detail::SkyWork::Inputs,
              const Image& color, const Image& motion, const Image& surfaces);
    void encode(VkCommandBuffer);
};

void OpenSkyPass::State::programs() {
    const auto d = context.device;
    const auto& dir = config.shaderDirectory;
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
        bindSampler(d, group, 1, smooth);
        bindSampler(d, group, 2, around);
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
                              const Image& surfaces) {
    // A previous attempt can fail after planning but before submit. Rebuild
    // temporal tables on retry, never publish an unrecorded scattering turn.
    if (pending) {
        tables.work.track.forget();
        tables.work.clouds.forget();
        tables.lost();
    } else
        tables.next(effects);
    pending = true;
    tables.plan(slot, sky, camera, inputs, [&] {
        if (!context.features.shaderStorageImageExtendedFormats)
            throw std::invalid_argument("Vulkan clouds need storage image extended formats");
        return true;
    });
    tables.prepare(effects);
    viewport = {inputs.size.x, inputs.size.y};
    depth = effects.source(surfaces);
    if (tables.cloudy()) {
        if (!cover)
            cover = std::make_unique<CloudLayer>(context, config, scenePass, scene, samples, reversed, smooth);
        cover->prepare(tables, effects, color, motion, surfaces);
    }
    const auto d = context.device;
    for (unsigned i = 0; i < looks.size(); ++i) {
        bindBuffer(d, looks[i], 0, constants(tables.frame(effects)), uniform);
        const auto pictures = tables.pictures(effects, !i);
        for (unsigned k = 0; k < pictures.size(); ++k)
            bindTexture(d, looks[i], 3 + k, pictures[k].view);
        bindBuffer(d, looks[i], 9, constants(tables.over(effects)), uniform);
    }
}

void OpenSkyPass::State::encode(VkCommandBuffer cmd) {
    EffectContext::Recorder recorder(cmd);
    tables.record(effects, recorder);
    share(cmd);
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
    share(cmd);
    EffectContext::Recorder recorder(cmd);
    p.tables.farAir(p.effects, recorder, {p.effects.source(air), true}, table);
    share(cmd);
}

void OpenSkyPass::draw(VkCommandBuffer cmd, bool mirrored) const {
    const auto& p = *state;
    const bool own = p.tables.own() && !mirrored;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 1, 1, &p.looks[own], 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.background);
    vkCmdDraw(cmd, 3, 1, p.reversed ? 3 : 0, 0);
    if (const auto stars = p.tables.work.stars) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.stars);
        vkCmdDraw(cmd, 3, stars, p.reversed ? 3 : 0, 0);
    }
    if (p.tables.cloudy() && !own)
        p.cover->whole(cmd);
}

void OpenSkyPass::over(VkCommandBuffer cmd, VkDescriptorSet scene) {
    auto& p = *state;
    EffectContext::Recorder recorder(cmd);
    p.tables.march(p.effects, recorder, p.depth);
    p.cover->over(cmd, scene, p.viewport, unsigned(p.tables.work.clouds.bolts.size()));
}

void OpenSkyPass::submitted() noexcept {
    state->pending = false;
}

void OpenSkyPass::release(unsigned slot) {
    state->tables.release(slot);
}

VkImageView OpenSkyPass::atlas() const {
    return state->tables.atlas().view;
}
const Buffer& OpenSkyPass::shares() const {
    return state->tables.shares();
}
const Buffer* OpenSkyPass::shadow() const {
    return state->tables.shadow();
}
float OpenSkyPass::scale() const {
    return state->tables.scale();
}
glm::vec2 OpenSkyPass::carried() const {
    return state->tables.carried();
}
glm::vec3 OpenSkyPass::lightning() const {
    return state->tables.lightning();
}
detail::FlashHead OpenSkyPass::strike() const {
    return state->tables.strike();
}
bool OpenSkyPass::mayFlash() const {
    return state->tables.mayFlash();
}
OpenSkyPass::CloudInputs OpenSkyPass::cloudInputs() const {
    const auto& p = *state;
    auto in = p.tables.moving<CloudInputs>(p.effects, [](const EffectContext::Source& source) { return source.view; });
    if (in.active)
        in.sky = constants(p.tables.frame(p.effects));
    return in;
}

bool OpenSkyPass::marched() const {
    return state->tables.marched();
}
bool OpenSkyPass::cloudy() const {
    return state->tables.cloudy();
}
bool OpenSkyPass::waits() const {
    return state->tables.waits();
}
bool OpenSkyPass::arrives(unsigned slot) const {
    return state->tables.arrives(slot);
}
unsigned OpenSkyPass::age() const {
    return state->tables.age();
}
uint64_t OpenSkyPass::memory() const {
    const auto& p = *state;
    return p.tables.memory() + (p.cover ? p.cover->memory() : 0);
}
} // namespace engine::gpu::vk
