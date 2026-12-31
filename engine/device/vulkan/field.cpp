// SPDX-License-Identifier: MIT
#include "field.hpp"
#include "../passes/field.hpp"
#include "../passes/maps.hpp"
#include "../passes/output.hpp"
#include "effects.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace engine::gpu::vk {
namespace fp = passes::field;
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto dynamic = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto record = sizeof(glm::vec4);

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

// Inspect and submit the same payload. This set persists across views, so
// update binding 6 only after its last use and only after checking the plan.
class FieldRead {
    VkDescriptorBufferInfo info;
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};

  public:
    FieldRead(VkDescriptorSet target, unsigned slot, const Buffer& source)
        : info{source.buffer, 0, source.size} {
        write.dstSet = target;
        write.dstBinding = slot;
        write.descriptorCount = 1;
        write.descriptorType = storage;
        write.pBufferInfo = &info;
    }
    FieldRead(const FieldRead&) = delete;
    FieldRead& operator=(const FieldRead&) = delete;

    [[nodiscard]] fp::Resolve::Read descriptor() const {
        const auto& source = *write.pBufferInfo;
        return {std::bit_cast<uint64_t>(write.dstSet), std::bit_cast<uint64_t>(source.buffer),
                write.dstBinding, {source.offset, source.range}};
    }
    void bind(VkDevice device) const { vkUpdateDescriptorSets(device, 1, &write, 0, nullptr); }
};

// State can be zeroed by transfer, stepped by compute, read by the next
// dispatch or copied and shaded. Consecutive graph kernels may alias.
void orderState(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    constexpr auto writers = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    vkCmdPipelineBarrier(cmd, writers, writers | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &memory, 0,
                         nullptr, 0, nullptr);
}
} // namespace

struct HostResolve::Simulation {
    struct Step {
        detail::FieldDispatch dispatch;
        std::array<std::byte, 256 - sizeof(detail::FieldDispatch)> padding{};
    };
    static_assert(sizeof(Step) == 256);
    struct Snapshot : fp::Snapshot {
        Buffer staging;
    };
    const FieldProgram definition;
    Buffer inputs, parameters;
    std::array<Buffer, 2> states;
    SetLayout bindings;
    Layout layout;
    Pool pool;
    std::array<VkDescriptorSet, 2> sets{};
    Program update;
    std::array<Snapshot, FieldCopy::slots> copies;
    std::array<Step, FieldFrame::maxSteps> steps{};
    fp::Schedule schedule;
    fp::Kernel shaderBindings;
    fp::Resolve::Read inputRead;
    fp::Compute commands;
    fp::Plan plan;
    uint64_t lastUse{};
    Snapshot* planned{};

    Simulation(Context& ctx, const Config& config, FieldProgram program) : definition(program) {
        const auto d = ctx.device;
        const auto& limits = ctx.properties.limits;
        const auto buffers = program.graph ? 1u : 2u;
        if (std::max(program.inputs, program.states) > limits.maxStorageBufferRange / record ||
            sizeof(Step) % limits.minUniformBufferOffsetAlignment ||
            !limits.maxDescriptorSetUniformBuffersDynamic ||
            limits.maxPerStageDescriptorStorageBuffers < buffers + 1 ||
            limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupSize[0] < 64 ||
            (FieldProgram::maxRecords + 63) / 64 > limits.maxComputeWorkGroupCount[0])
            throw std::invalid_argument("Field exceeds Vulkan compute or buffer limits");
        inputs = Buffer(ctx, program.inputs * record, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        parameters = Buffer(ctx, sizeof(steps), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        for (unsigned i = 0; i < buffers; ++i)
            states[i] = Buffer(ctx, program.states * record,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               Buffer::Placement::local);
        const Slot slots[]{
            {0, dynamic, compute}, {1, storage, compute}, {2, storage, compute}, {3, storage, compute}};
        bindings = descriptorLayout(d, std::span(slots).first(2 + buffers));
        layout = pipelineLayout(d, {bindings});
        pool = descriptorPool(d, buffers, {{dynamic, buffers}, {storage, buffers * (buffers + 1)}});
        for (unsigned i = 0; i < buffers; ++i) {
            const auto group = sets[i] = allocate(d, pool, bindings);
            bindBuffer(d, group, 0, dynamic, parameters, 0,
                       program.graph ? sizeof(detail::FieldDispatch) : sizeof(detail::FieldDispatch::words));
            bindBuffer(d, group, 1, storage, inputs);
            bindBuffer(d, group, 2, storage, states[i]);
            if (!program.graph)
                bindBuffer(d, group, 3, storage, states[1 - i]);
        }
        const auto kernel =
            shader(d, config.shaderDirectory / (program.graph ? "field-graph.spv" : "field-step.spv"));
        update = computePipeline(ctx, layout, kernel);
        const auto id = [](auto handle) { return std::bit_cast<uint64_t>(handle); };
        shaderBindings = {id(update.value), id(layout.value), {id(sets[0]), id(sets[1])},
                          current(), id(parameters.buffer), limits.maxComputeWorkGroupCount[0],
                          inputs.size, {states[0].size, states[1].size}};
    }

    [[nodiscard]] fp::Bindings current() const {
        const auto id = [](const Buffer& buffer) { return std::bit_cast<uint64_t>(buffer.buffer); };
        return {id(inputs), {id(states[0]), id(states[1])}};
    }

    void preflight(const FieldFrame& frame) {
        auto* slot = detail::fieldCopySlot(copies, frame.copy.tag);
        const auto index = slot ? std::optional<unsigned>(unsigned(slot - copies.data())) : std::nullopt;
        auto work = schedule.prepare(definition, frame, fp::Policy::resetBeforeResolve, current(), index);
        planned = slot;
        plan = std::move(work);
    }

    void prepare(Context& ctx, const FieldFrame& frame, VkDescriptorSet set, fp::Lease& lease) {
        schedule.check(plan, current());
        // A bypass still uses the shared resolve set. Other views may be in
        // flight even when this camera is idle.
        ctx.wait(lastUse);
        if (planned && planned->staging.size < plan.copy.count * record)
            planned->staging = Buffer(ctx, plan.copy.count * record, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        const auto memory = [](const Buffer& buffer) {
            return fp::Memory{std::bit_cast<uint64_t>(buffer.buffer), buffer.size};
        };
        const FieldRead result(set, 6, states.at(plan.result));
        const auto resolve = fp::Resolve::descriptors(std::bit_cast<uint64_t>(set), definition, inputRead, result.descriptor());
        const fp::Transfer pages{.parameters = memory(parameters),
                                 .snapshot = planned ? memory(planned->staging) : fp::Memory{},
                                 .resolve = resolve,
                                 .copySlot = planned ? std::optional{unsigned(planned - copies.data())} : std::nullopt};
        commands.prepare(schedule, plan, current(), shaderBindings, pages, lease);
        result.bind(ctx.device);
        if (plan.upload)
            inputs.write(frame.inputs.data(), frame.inputs.size_bytes());
        for (size_t i = 0; i < plan.steps.size(); ++i)
            steps[i].dispatch = plan.steps[i].dispatch;
        if (!plan.steps.empty())
            parameters.write(steps.data(), plan.steps.size() * sizeof(Step));
    }

    void encode(VkCommandBuffer cmd) {
        schedule.check(plan, current());
        if (plan.clearStates)
            for (const auto& state : std::span(states).first(plan.buffers))
                vkCmdFillBuffer(cmd, state.buffer, 0, VK_WHOLE_SIZE, 0);
        orderState(cmd);
        if (!plan.steps.empty())
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, update);
        commands.record(schedule, plan, current(), [&](const fp::Step&, const rhi::Dispatch& command) {
            const auto offset = fp::Compute::dynamicOffset(command);
            const auto& set = sets[command.table.handle.id.slot];
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 1, &offset);
            vkCmdDispatch(cmd, command.groups.x, command.groups.y, command.groups.z);
            orderState(cmd);
        });
        if (planned) {
            const VkBufferCopy region{plan.copy.first * record, 0, plan.copy.count * record};
            vkCmdCopyBuffer(cmd, states[plan.result].buffer, planned->staging.buffer, 1, &region);
            VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            visible.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            visible.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                                 &visible, 0, nullptr, 0, nullptr);
        }
    }

    void submitted(uint64_t serial) noexcept {
        const auto copy = schedule.submitted(plan);
        lastUse = serial;
        if (planned)
            planned->accepted(copy, serial);
        planned = nullptr;
    }
};

HostResolve::HostResolve(Context& ctx, EffectContext& effects, const Config& config, const Quality& quality) : context(ctx) {
    const auto d = ctx.device;
    const auto& limits = ctx.properties.limits;
    const auto* custom = quality.resolve;
    if (quality.field.enabled())
        field = std::make_unique<Simulation>(ctx, config, quality.field);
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
    if (field) {
        const FieldRead input(set, 5, field->inputs);
        input.bind(d);
        field->inputRead = input.descriptor();
    }
    for (unsigned i = 0; i < textures.size(); ++i)
        bindTexture(d, set, firstMap + i, textures[i].view);
    for (unsigned i = 1; i < samplers.size(); ++i)
        bindSampler(d, set, firstSampler + i - 1, samplers[i]);

    const auto target = colorPass(d, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output, true,
                                  VK_SAMPLE_COUNT_1_BIT, !ctx.features.independentBlend, false, false, false,
                                  {.reused = true});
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

HostResolve::~HostResolve() = default;

void HostResolve::preflight(const FieldFrame& frame) {
    if (field)
        field->preflight(frame);
}

bool HostResolve::prepare(const detail::Constants& frame, glm::vec3 ambient, const ResolveFrame& custom,
                          const FieldFrame& request, VkImageView color, VkImageView motion,
                          VkImageView history, fp::Lease& lease) {
    if (passes::output::resolve(bool(field), custom.enabled) == passes::output::Resolve::stock)
        return false;
    const auto d = context.device;
    if (field)
        field->prepare(context, request, set, lease);
    const auto copy = passes::output::resolveFrame(frame, ambient, custom, request,
                                                   field ? field->definition : FieldProgram{});
    constants.write(&copy, sizeof(copy));
    bindTexture(d, set, 1, color);
    bindTexture(d, set, 2, motion);
    bindTexture(d, set, 3, history);
    return true;
}

void HostResolve::encode(VkCommandBuffer cmd) {
    if (field)
        field->encode(cmd);
}

void HostResolve::draw(VkCommandBuffer cmd) const {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void HostResolve::submitted() noexcept {
    if (field)
        field->submitted(context.submittedSerial());
}

bool HostResolve::poll(uint64_t tag, std::span<glm::vec4> destination) {
    if (!field)
        throw std::invalid_argument("Unknown field copy tag");
    auto& item = detail::fieldCopyForPoll(field->copies, tag, destination.size());
    if (!context.finished(item.serial))
        return false;
    item.staging.read(destination.data(), destination.size_bytes());
    item.consume();
    return true;
}
} // namespace engine::gpu::vk
