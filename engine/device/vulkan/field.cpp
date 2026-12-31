// SPDX-License-Identifier: MIT
#include "field.hpp"
#include "../passes/maps.hpp"
#include "../passes/output.hpp"
#include "effects.hpp"

#include <algorithm>
#include <stdexcept>

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;

Image resolveTexture(const Context& context, EffectContext& effects, const ResolveTexture& src) {
    if (!src.layers.empty()) {
        std::vector<const render::Texture*> maps;
        for (const auto& layer : src.layers)
            maps.push_back(&layer);
        const passes::maps::Layered all(maps, unsigned(maps.size()), support(context), "Vulkan custom resolve");
        return effects.picture(all.desc, all.texels);
    }
    const bool half = !src.rgba16f.empty();
    const auto texels = half ? std::as_bytes(src.rgba16f) : std::as_bytes(src.rgba8);
    return effects.picture({.size = {src.width, src.height}, .format = half ? rhi::Format::rgba16f : rhi::Format::rgba8, .label = "Picture of a resolve"}, {&texels, 1});
}

Sampler resolveSampler(Context& ctx, ResolveSampler mode) {
    if (mode == ResolveSampler::nearestClamp) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.minFilter = info.magFilter = VK_FILTER_NEAREST;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.maxLod = VK_LOD_CLAMP_NONE;
        return Sampler::make(ctx.device, "Create Vulkan nearest resolve sampler", vkCreateSampler, &info);
    }
    const bool aniso = mode == ResolveSampler::anisotropicRepeat && ctx.features.samplerAnisotropy;
    return sampler(ctx.device,
                   mode == ResolveSampler::linearClamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                                                       : VK_SAMPLER_ADDRESS_MODE_REPEAT,
                   aniso ? std::min(8.f, ctx.properties.limits.maxSamplerAnisotropy) : 1.f);
}

// The program of a host has up to three buffers and any number of its records.
void requireField(const VkPhysicalDeviceLimits& limits, FieldProgram program) {
    if (std::max(program.inputs, program.states) > limits.maxStorageBufferRange / sizeof(glm::vec4) ||
        limits.maxPerStageDescriptorStorageBuffers < (program.graph ? 2u : 3u) ||
        limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupSize[0] < 64 ||
        (FieldProgram::maxRecords + 63) / 64 > limits.maxComputeWorkGroupCount[0])
        throw std::invalid_argument("Field exceeds Vulkan compute or buffer limits");
}
} // namespace

HostResolve::HostResolve(Context& ctx, EffectContext& owner, const Config& config, const Quality& quality) : context(ctx), effects(owner) {
    const auto d = ctx.device;
    const auto& limits = ctx.properties.limits;
    const auto* custom = quality.resolve;
    if (quality.field.enabled()) {
        requireField(limits, quality.field);
        field = std::make_unique<Simulation>(effects, quality.field);
    }
    if (bool(field) == bool(custom))
        throw std::invalid_argument("Configure either a Vulkan field or a custom resolve");

    constexpr unsigned firstMap = 5, firstSampler = 20;
    std::vector<Slot> slots{{0, uniform, fragment},
                            {1, texture, fragment},
                            {2, texture, fragment},
                            {3, texture, fragment},
                            {4, filter, fragment}};
    samplers.push_back(resolveSampler(ctx, ResolveSampler::linearClamp));
    if (custom) {
        const auto images = uint32_t(3 + custom->textures.size());
        const auto filters = uint32_t(1 + custom->samplers.size());
        if (images > limits.maxPerStageDescriptorSampledImages ||
            images > limits.maxDescriptorSetSampledImages || filters > limits.maxPerStageDescriptorSamplers ||
            filters > limits.maxDescriptorSetSamplers)
            throw std::invalid_argument("Custom resolve exceeds Vulkan image or sampler limits");
        for (unsigned i = 0; i < custom->textures.size(); ++i) {
            slots.push_back({firstMap + i, texture, fragment});
            textures.push_back(resolveTexture(ctx, effects, custom->textures[i]));
        }
        for (unsigned i = 0; i < custom->samplers.size(); ++i) {
            slots.push_back({firstSampler + i, filter, fragment});
            samplers.push_back(resolveSampler(ctx, custom->samplers[i]));
        }
        pool = descriptorPool(d, 1, {{uniform, 1}, {texture, images}, {filter, filters}});
    } else {
        slots.push_back({5, storage, fragment});
        slots.push_back({6, storage, fragment});
        pool = descriptorPool(d, 1, {{uniform, 1}, {texture, 3}, {filter, 1}, {storage, 2}});
    }
    bindings = descriptorLayout(d, slots);
    layout = pipelineLayout(d, {bindings});
    set = allocate(d, pool, bindings);
    constants = Buffer(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    bindBuffer(d, set, 0, uniform, constants);
    bindSampler(d, set, 4, samplers.front());
    for (unsigned i = 0; i < textures.size(); ++i)
        bindTexture(d, set, firstMap + i, textures[i].view);
    for (unsigned i = 1; i < samplers.size(); ++i)
        bindSampler(d, set, firstSampler + i - 1, samplers[i]);

    const auto target = colorPass(d, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output, true,
                                  VK_SAMPLE_COUNT_1_BIT, false, false, false, false, {.reused = true});
    const auto vs = shader(d, config.shaderDirectory / "resolve-vs.spv");
    const auto name = std::string(field ? "field-resolve" : "custom-resolve") +
                      (quality.sceneSamples == 4 ? "4-ps.spv" : "-ps.spv");
    const auto ps = shader(d, config.shaderDirectory / name);
    program = graphics(ctx, {.pass = target,
                           .layout = layout,
                           .vs = vs,
                           .ps = ps,
                           .mesh = false,
                           .twoSided = true,
                           .depth = false,
                           .dual = true});
}

void HostResolve::preflight(const FieldFrame& frame) {
    if (field)
        field->prepare(effects, frame);
}

bool HostResolve::prepare(const detail::Constants& frame, glm::vec3 ambient, const ResolveFrame& custom,
                          const FieldFrame& request, VkImageView color, VkImageView motion, VkImageView history) {
    if (passes::output::resolve(bool(field), custom.enabled) == passes::output::Resolve::stock)
        return false;
    const auto d = context.device;
    context.wait(lastUse); // All frames share the set and its constants. Other views may be in flight when this one rests.
    const auto copy = passes::output::resolveFrame(frame, ambient, custom, request, field ? field->program : FieldProgram{});
    constants.write(&copy, sizeof(copy));
    bindTexture(d, set, 1, color);
    bindTexture(d, set, 2, motion);
    bindTexture(d, set, 3, history);
    if (field) {
        const auto shown = field->shown(effects, field->result());
        for (unsigned i = 0; i < shown.size(); ++i)
            bindBuffer(d, set, 5 + i, {shown[i].buffer, shown[i].offset, shown[i].bytes});
    }
    return true;
}

void HostResolve::encode(VkCommandBuffer cmd) {
    if (!field)
        return;
    EffectContext::Recorder recorder(cmd);
    field->record(effects, recorder);
}

void HostResolve::draw(VkCommandBuffer cmd) const {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void HostResolve::submitted() noexcept {
    lastUse = context.submittedSerial();
    if (field)
        field->submitted();
}

bool HostResolve::poll(uint64_t tag, std::span<glm::vec4> destination) {
    if (!field)
        throw std::invalid_argument("Unknown field copy tag");
    return field->poll(effects, tag, destination);
}
} // namespace engine::gpu::vk
