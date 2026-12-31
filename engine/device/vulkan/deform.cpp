// SPDX-License-Identifier: MIT
#include "deform.hpp"
#include "../passes/deform.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
} // namespace

Deform::Deform(Context& ctx, const Config& config, const detail::SkinUpload& skin) : destination(skin.offset()) {
    const auto source = skin.bindPose();
    vertices = source.size();
    if (!vertices)
        throw std::invalid_argument("The Vulkan deformation tail must cover the bind pose");
    const auto& limits = ctx.properties.limits;
    const auto bytes = source.size_bytes();
    if (bytes > limits.maxStorageBufferRange || (vertices + 127) / 128 > limits.maxComputeWorkGroupCount[0])
        throw std::length_error("Deformation tail exceeds Vulkan compute or storage limits");
    rest = Buffer(ctx, bytes, usage);
    rest.write(source.data(), bytes);
    result = Buffer(ctx, bytes, usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Buffer::Placement::local);
    profile = Buffer(ctx, sizeof(render::BendProfile), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const auto device = ctx.device;
    bindings = descriptorLayout(device, {{0, uniform, compute}, {1, storage, compute}, {2, storage, compute}});
    layout = pipelineLayout(device, {bindings});
    program = computePipeline(ctx, layout, shader(device, config.shaderDirectory / "bend.spv"));
    pool = descriptorPool(device, 1, {{storage, 2}, {uniform, 1}});
    set = allocate(device, pool, bindings);
    bindBuffer(device, set, 0, uniform, profile);
    bindBuffer(device, set, 1, storage, rest);
    bindBuffer(device, set, 2, storage, result);
}

void Deform::prepare(const detail::SkinUpload& skin, const render::BendProfile& bend, const Buffer& stream) {
    groups = 0;
    (void)skin.bindPose();
    const passes::deform::Bend work(bend, vertices, vertices, destination + bend.outputBase * passes::deform::vertex, stream.size);
    copy = {work.copy.source, work.copy.destination, work.copy.bytes};
    profile.write(&bend, sizeof(bend));
    groups = work.groups;
}

void Deform::encode(VkCommandBuffer cmd, const Buffer& target) const {
    if (!groups)
        return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(cmd, groups, 1, 1);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &ready,
                         0, nullptr, 0, nullptr);
    vkCmdCopyBuffer(cmd, result.buffer, target.buffer, 1, &copy);
    ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                         &ready, 0, nullptr, 0, nullptr);
}
} // namespace engine::gpu::vk
