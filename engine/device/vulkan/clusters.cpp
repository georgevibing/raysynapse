// SPDX-License-Identifier: MIT
#include "clusters.hpp"
#include "scene-programs.hpp"
#include <algorithm>

namespace engine::gpu::vk {
namespace {
std::uint64_t most(const Context& ctx) { return ctx.properties.limits.maxStorageBufferRange; }
} // namespace

const char* ClusterPass::obstacle(const Context& ctx, const Quality& quality, const render::Scene& scene,
                                  const std::filesystem::path& directory) {
    if (const auto* reason = detail::geometryObstacle(quality, scene, directory))
        return reason;
    const auto& limits = ctx.properties.limits;
    if (limits.maxBoundDescriptorSets < 4 || limits.maxUniformBufferRange < sizeof(clusters::Constants) ||
        limits.maxPerStageDescriptorStorageBuffers < 8 || limits.maxDescriptorSetStorageBuffers < 8 ||
        limits.maxComputeWorkGroupCount[0] < 32768 || limits.maxComputeWorkGroupInvocations < 128 ||
        limits.maxComputeWorkGroupSize[0] < 128 || most(ctx) < 12ull * clusters::Room::LEAST)
        return "This Vulkan device does not meet the cluster buffer or dispatch limits";
    return nullptr;
}
ClusterPass::ClusterPass(const Context& ctx, EffectContext& shared, const Quality& quality)
    : context(ctx), effects(shared),
      store(std::min(uint64_t(quality.virtualGeometry) << 20, most(ctx)), clusters::ENTRIES) {
    open({.bytes = most(ctx), .paced = true}, 1 + unsigned(maxTargets));
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    layout = clusterCorners(ctx.device);
    descriptors = descriptorPool(ctx.device, unsigned(corners.size()), {{storage, unsigned(3 * corners.size())}});
    for (auto& each : corners)
        each.set = allocate(ctx.device, descriptors, layout);
}
bool ClusterPass::create() {
    return ready() || (!programs.next() && programs.reserve<OutOfMemory>([&] { add(effects, false); }));
}
void ClusterPass::edited(passes::visibility::DepthPyramid<EffectContext>& farthest) {
    programs.retry();
    retry(farthest);
}
void ClusterPass::lend(DrawSources& sources) {
    sources.collected = indices.buffer().buffer;
    sources.gathered = args.buffer().buffer;
    auto& mine = corners[effects.flight()];
    const std::array reads{effects.source(drawn.buffer()), effects.source(pool.pages.buffer()), effects.source(pool.tree.buffer())};
    if (std::exchange(mine.reads, reads) != reads)
        for (unsigned i = 0; i < reads.size(); ++i)
            bindBuffer(context.device, mine.set, i, {reads[i].buffer, reads[i].offset, reads[i].bytes});
    sources.corners = mine.set;
}

} // namespace engine::gpu::vk
