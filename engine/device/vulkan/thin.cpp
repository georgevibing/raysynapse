// SPDX-License-Identifier: MIT
#include "thin.hpp"
#include "../passes/temporal.hpp"

#include <algorithm>
#include <stdexcept>

namespace engine::gpu::vk {
ThinGeometry::ThinGeometry(Context& context, const render::Scene& source, const Quality& quality)
    : scene(source) {
    if (!draws.prepare(scene, quality))
        return;
    enabled = std::ranges::find(draws.enabled, 1) != draws.enabled.end();
    if (!enabled)
        return;
    if (!context.features.independentBlend)
        throw std::invalid_argument("Scene::thin requires Vulkan independentBlend for colour and motion");

    std::vector<render::ThinFeature> packed;
    const auto stream = detail::ThinDraws::upload(scene, quality, packed);
    widths = Buffer(context, stream.size_bytes(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    widths.write(stream.data(), stream.size_bytes());
    const auto split = draws.splitIndices(scene);
    if (!split.empty()) {
        const auto bytes = std::span(split).size_bytes();
        indices = Buffer(context, bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        indices.write(split.data(), bytes);
    }
}

ThinForeground::ThinForeground(Context& ctx, VkDescriptorSetLayout sceneLayout, VkDescriptorSet sceneSet,
                               std::span<const Slot> sceneSlots)
    : constants(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) {
    const auto d = ctx.device;
    const auto count = uint32_t(sceneSlots.size());
    constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptors = descriptorPool(d, 1,
                                 {{uniform, 1},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count},
                                  {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count},
                                  {VK_DESCRIPTOR_TYPE_SAMPLER, count}});
    scene = allocate(d, descriptors, sceneLayout);
    bindBuffer(d, scene, 0, uniform, constants);
    for (const auto& slot : sceneSlots) {
        if (!slot.binding)
            continue;
        VkCopyDescriptorSet item{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};
        item.srcSet = sceneSet;
        item.dstSet = scene;
        item.srcBinding = item.dstBinding = slot.binding;
        item.descriptorCount = 1;
        copies.push_back(item);
    }
}

void ThinForeground::prepare(VkDevice d, const detail::Constants& base, VkExtent2D display, bool split,
                             VkDescriptorSet sceneSet) {
    const auto frame = passes::temporal::Feedback::foreground(base, display.width, display.height, split);
    constants.write(&frame, sizeof(frame));
    for (auto& copy : copies)
        copy.srcSet = sceneSet;
    vkUpdateDescriptorSets(d, 0, nullptr, uint32_t(copies.size()), copies.data());
}

void ThinPass::prepare(MaterialShaders& load, Graphics scene) {
    const auto& quality = load.quality;
    const auto vs = load(quality.bakedLight              ? "baked-physical-thin-vs"
                         : quality.differentialMotion    ? "physical-thin-motion-vs"
                         : quality.directionalRefinement ? "physical-thin-pages-vs"
                                                         : "physical-thin-vs");
    scene.vs = vs;
    scene.thin = true;
    scene.splitCoverage = scene.samples == VK_SAMPLE_COUNT_1_BIT &&
                          (quality.temporalScale != TemporalScale::off || quality.upscale);
    sides.stock.build(load, scene);
}
} // namespace engine::gpu::vk
