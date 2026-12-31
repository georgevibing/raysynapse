// SPDX-License-Identifier: MIT
#include "page-marks.hpp"
#include "scene-table.hpp"

namespace engine::gpu::vk {
PageMarks::PageMarks(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry, VkSampler wrap,
                     VkRenderPass target, VkSampleCountFlagBits samples, bool numbers) {
    const auto d = ctx.device;
    bindings = descriptorLayout(d, passes::scene::depthTable);
    layout = materialLayout(d, bindings, geometry);
    pool = descriptorPool(d, {passes::scene::depthTable}, unsigned(sets.size()));
    for (auto& set : sets) {
        set = allocate(d, pool, bindings);
        bindTo<Reads::wrap>(d, set, wrap);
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
    bindTo<Reads::frame>(device, set, page);
    bindTo<Reads::instances>(device, set, instances);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
}
} // namespace engine::gpu::vk
