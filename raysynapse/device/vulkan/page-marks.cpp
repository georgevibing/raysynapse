// SPDX-License-Identifier: MIT
#include "page-marks.hpp"
#include "scene-table.hpp"

namespace raysynapse::gpu::vk {
PageMarks::PageMarks(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry, VkSampler wrap,
                     VkRenderPass target, rhi::Look look)
    : programs(ctx, config.shaderDirectory, quality) {
    const auto d = ctx.device;
    bindings = descriptorLayout(d, passes::scene::depthTable);
    layout = materialLayout(d, bindings, geometry);
    pool = descriptorPool(d, {passes::scene::depthTable}, unsigned(sets.size()));
    for (auto& set : sets) {
        set = allocate(d, pool, bindings);
        bindTo<Reads::wrap>(d, set, wrap);
    }
    // Includes cutouts and vertex displacement of host shaders.
    programs.add(sceneProgramList(ctx, config.shaderDirectory, {.quality = quality, .marks = look == rhi::Look::marks}),
                 [&](const auto& entry) { return entry.look == look ? ScenePrograms::Place{target, layout, layout} : ScenePrograms::Place{}; });
}

void PageMarks::bind(VkDevice device, VkCommandBuffer cmd, unsigned flight, const EffectContext::Source& page,
                     const Buffer& instances) const {
    const auto set = sets.at(flight);
    bindTo<Reads::frame>(device, set, page);
    bindTo<Reads::instances>(device, set, instances);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
}
} // namespace raysynapse::gpu::vk
