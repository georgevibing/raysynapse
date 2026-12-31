// SPDX-License-Identifier: MIT
#include "thin.hpp"
#include "scene-table.hpp"
#include "../passes/temporal.hpp"

#include <stdexcept>

namespace engine::gpu::vk {
ThinGeometry::ThinGeometry(Context& context, const render::Scene& source, const Quality& quality)
    : scene(source) {
    const auto filled = [&](auto data, VkBufferUsageFlags usage) {
        Buffer made(context, data.size_bytes(), usage);
        made.write(data.data(), data.size_bytes());
        return made;
    };
    draws.create(scene, quality, [&](auto stream) {
        if (!context.features.independentBlend)
            throw std::invalid_argument("Scene::thin requires Vulkan independentBlend for colour and motion");
        widths = filled(stream, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }, [&](auto split) { indices = filled(split, VK_BUFFER_USAGE_INDEX_BUFFER_BIT); });
}

ThinForeground::ThinForeground(Context& ctx, VkDescriptorSetLayout sceneLayout, VkDescriptorSet sceneSet,
                               const SceneTable& table)
    : constants(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) {
    const auto d = ctx.device;
    descriptors = descriptorPool(d, {table}, 1);
    scene = allocate(d, descriptors, sceneLayout);
    bindTo<Reads::frame>(d, scene, constants);
    borrow(copies, table.without({Reads::frame}), scene, sceneSet);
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
