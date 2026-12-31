// SPDX-License-Identifier: MIT
#include "page-marks.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
} // namespace

PageMarks::PageMarks(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry, VkSampler wrap,
                     VkRenderPass target, VkSampleCountFlagBits samples, bool numbers) {
    const auto d = ctx.device;
    const auto count = std::uint32_t(sets.size());
    bindings = descriptorLayout(d, {{0, uniform}, {1, storage}, {2, filter, VK_SHADER_STAGE_FRAGMENT_BIT}});
    layout = materialLayout(d, bindings, geometry);
    pool = descriptorPool(d, count, {{uniform, count}, {storage, count}, {filter, count}});
    for (auto& set : sets) {
        set = allocate(d, pool, bindings);
        bindSampler(d, set, 2, wrap);
    }
    // With the holes and moved vertices of host shaders.
    MaterialShaders stages(ctx, config.shaderDirectory, quality);
    const auto vs = stages("page-vs"), ps = stages("page-ps");
    programs.build(stages,
                   {.pass = target,
                    .layout = layout,
                    .vs = vs,
                    .ps = ps,
                    .samples = samples,
                    .compare = numbers ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_GREATER,
                    .depthOnly = true,
                    .markStencil = numbers},
                   "page", "page-ps");
}

void PageMarks::bind(VkDevice device, VkCommandBuffer cmd, unsigned flight, const EffectContext::Source& page,
                     const Buffer& instances) const {
    const auto set = sets.at(flight);
    bindBuffer(device, set, 0, {page.buffer, page.offset, page.bytes}, uniform);
    bindBuffer(device, set, 1, storage, instances);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
}
} // namespace engine::gpu::vk
