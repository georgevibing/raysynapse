// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "graphics.hpp"

namespace engine::gpu::vk {

// The buffers that the draws of a view read. Only what a view uses has to be there.
struct DrawSources {
    VkBuffer triangles{}; // Geometry::bindMesh left these bound.
    // passes::visibility::HiddenObjects. Without a test of its own a view keeps the numbers that are bound.
    VkBuffer numbers{}, expected{}, counted{}, tested{};
    VkDeviceSize listed = 0; // Where the expected ones of this frame start.
    // ClusterPass.
    VkBuffer collected{}, gathered{};
    VkDescriptorSet corners{};
};

// rhi::DrawRecorder. A worker thread can have one for its own command buffer. A test counts the calls with a device of its own.
template<class Device = Context>
class SceneRecorder {
  public:
    enum class DepthWrite : std::uint8_t { fixed, off, on }; // Some programs leave it to the command buffer.
    struct Program {
        VkPipeline pipeline{};
        VkPipelineLayout layout{};
        DepthWrite writes = DepthWrite::fixed;
    };
    struct Table {
        VkDescriptorSet scene{}, maps{}, more{}; // Sets 0 to 2.
        VkPipelineLayout moreLayout{};           // Of set 2, where it is not that of the program.
    };

    SceneRecorder(const Device& device, VkCommandBuffer commands, const DrawSources& sources)
        : context(device), cmd(commands), from(sources) {}
    SceneRecorder(const Device&, VkCommandBuffer, const DrawSources&&) = delete; // They have to stay.

    bool program(const Program& next) {
        if (!next.pipeline)
            return false;
        layout = next.layout;
        // One pipeline serves both answers, and a program that fixes its own takes the last one away.
        const bool changed = bound.bindPipeline(cmd, next.pipeline);
        const bool other = std::exchange(writes, next.writes) != next.writes;
        if ((changed || other) && next.writes != DepthWrite::fixed)
            context.setDepthWrite(cmd, next.writes == DepthWrite::on ? VK_TRUE : VK_FALSE);
        return true;
    }
    void table(const Table& next) {
        bound.bindSet0(cmd, layout, next.scene);
        bound.bindSet1(cmd, layout, next.maps);
        bound.bindSet2(cmd, next.moreLayout ? next.moreLayout : layout, next.more);
    }
    void draw(const rhi::SceneDraw& draw, rhi::Numbers of) {
        const bool listed = of == rhi::Numbers::expected;
        triangles(false);
        if (from.numbers)
            numbers(listed ? from.expected : from.numbers, listed ? from.listed + 4ull * draw.base : 0);
        vkCmdDrawIndexed(cmd, draw.indexCount, draw.copies, draw.firstIndex, 0, listed ? 0 : draw.base);
    }
    // The numbers start at the bound byte, because not every device lets an indirect draw name its first copy.
    void counted(unsigned command, rhi::ByteRange places) {
        triangles(false);
        numbers(from.counted, places.offset);
        vkCmdDrawIndexedIndirect(cmd, from.tested, command * hidden::Storage::stride, 1, stride);
    }
    void gathered(std::uint64_t at) {
        triangles(true);
        if (corners != layout)
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, corners = layout, 3, 1, &from.corners, 0, nullptr);
        vkCmdDrawIndexedIndirect(cmd, from.gathered, at, 1, stride);
    }
    void end() { triangles(false); }

  private:
    static constexpr auto stride = uint32_t(sizeof(VkDrawIndexedIndirectCommand));
    static_assert(stride == hidden::Storage::stride);
    void numbers(VkBuffer buffer, VkDeviceSize offset) {
        if (bound.needVertex1(buffer, offset, sizeof(uint32_t)))
            context.bindVertex(cmd, 1, buffer, offset, sizeof(uint32_t));
    }
    void triangles(bool collected) {
        if (std::exchange(collects, collected) == collected)
            return;
        vkCmdBindIndexBuffer(cmd, collected ? from.collected : from.triangles, 0, VK_INDEX_TYPE_UINT32);
        corners = VK_NULL_HANDLE; // Other programs can take the place of set 3.
    }
    const Device& context;
    VkCommandBuffer cmd;
    const DrawSources& from;
    DrawBindings bound;
    VkPipelineLayout layout{}, corners{};
    DepthWrite writes = DepthWrite::fixed;
    bool collects = false;
};
static_assert(rhi::DrawRecorder<SceneRecorder<>>);

struct Geometry;
struct MaterialPass;
// What a pass binds for a material. `layout` is that of the pass and `maps` holds set 1 of each material. A pass that finds
// the depth of a full depth pass says so with `prepassed`.
[[nodiscard]] rhi::Surface<SceneRecorder<>> surface(const MaterialPass&, VkPipelineLayout layout, const Geometry&,
                                                    std::span<const VkDescriptorSet> maps, unsigned material, bool lobes,
                                                    bool prepassed = false);

} // namespace engine::gpu::vk
