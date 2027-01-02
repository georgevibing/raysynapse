// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "graphics.hpp"
#include <algorithm>

namespace raysynapse::gpu::vk {

// Buffers that the draws of a view read. Members that a view does not use can stay empty.
struct DrawSources {
    VkBuffer triangles{}; // Bound by Geometry::bindMesh.
    // From passes::visibility::HiddenObjects. Without an occlusion test the view keeps the bound object indices.
    VkBuffer numbers{}, expected{}, counted{}, tested{};
    VkDeviceSize listed = 0; // Offset of the predicted list of this frame.
    // ClusterPass.
    VkBuffer collected{}, gathered{};
    VkDescriptorSet corners{};
    // From JoinedDraws. Without memory each draw is a separate call.
    VkBuffer joined{};
    rhi::DrawMemory<VkDrawIndexedIndirectCommand>* room = nullptr;
    uint32_t most = 1; // VkPhysicalDeviceLimits::maxDrawIndirectCount.
};

// rhi::DrawRecorder. Consecutive draws can merge into one indirect call. A worker thread can use its own for a separate
// command buffer. The template parameter allows a test double that counts calls.
template<class Device = Context>
class SceneRecorder {
  public:
    enum class DepthWrite : std::uint8_t { fixed, off, on }; // `fixed`: part of the pipeline. Otherwise dynamic state.
    struct Program {
        VkPipeline pipeline{};
        VkPipelineLayout layout{};
        DepthWrite writes = DepthWrite::fixed;
    };
    struct Table {
        VkDescriptorSet scene{}, maps{}, more{}; // Sets 0 to 2.
        VkPipelineLayout moreLayout{};           // For set 2, if it differs from the layout of the program.
    };

    SceneRecorder(const Device& device, VkCommandBuffer commands, const DrawSources& sources)
        : context(device), cmd(commands), from(sources), held(sources.room) {}
    SceneRecorder(const Device&, VkCommandBuffer, const DrawSources&&) = delete; // The sources must outlive the recorder.

    bool program(const Program& next) {
        if (!next.pipeline)
            return false;
        flush();
        layout = next.layout;
        // One pipeline serves both dynamic states. Binding a pipeline with fixed depth write invalidates the dynamic
        // state.
        const bool changed = bound.bindPipeline(cmd, next.pipeline);
        const bool other = std::exchange(writes, next.writes) != next.writes;
        if ((changed || other) && next.writes != DepthWrite::fixed)
            context.setDepthWrite(cmd, next.writes == DepthWrite::on ? VK_TRUE : VK_FALSE);
        return true;
    }
    void table(const Table& next) {
        flush();
        bound.bindSet0(cmd, layout, next.scene);
        bound.bindSet1(cmd, layout, next.maps);
        bound.bindSet2(cmd, next.moreLayout ? next.moreLayout : layout, next.more);
    }
    void draw(const rhi::SceneDraw& draw, rhi::Numbers of) {
        const bool listed = of == rhi::Numbers::expected;
        if (listed)
            flush(); // Each of these binds its own offset in the list.
        triangles(false);
        if (from.numbers)
            numbers(listed ? from.expected : from.numbers, listed ? from.listed + 4ull * draw.base : 0);
        if (!listed && held.add(draw, {draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base}))
            return;
        flush();
        direct(draw, listed ? 0 : draw.base);
    }
    // Bind the object indices at their offset, because firstInstance in an indirect draw requires
    // drawIndirectFirstInstance. Without object indices the device supports that feature.
    void counted(unsigned command, rhi::ByteRange places) {
        flush();
        triangles(false);
        if (places.size)
            numbers(from.counted, places.offset);
        vkCmdDrawIndexedIndirect(cmd, from.tested, command * hidden::Storage::stride, 1, stride);
    }
    void gathered(std::uint64_t at) {
        flush();
        triangles(true);
        if (corners != layout)
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, corners = layout, 3, 1, &from.corners, 0, nullptr);
        vkCmdDrawIndexedIndirect(cmd, from.gathered, at, 1, stride);
    }
    void end() {
        flush();
        triangles(false);
    }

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
        corners = VK_NULL_HANDLE; // Another program can replace set 3.
    }
    void direct(const rhi::SceneDraw& draw, uint32_t base) {
        vkCmdDrawIndexed(cmd, draw.indexCount, draw.copies, draw.firstIndex, 0, base);
    }
    void flush() {
        held.flush([&](const rhi::SceneDraw& draw) { direct(draw, draw.base); },
                   [&](std::size_t at, unsigned many) { joined(at, many); });
    }
    void joined(std::size_t at, unsigned many) {
        while (many) {
            const auto part = (std::min)(many, from.most);
            vkCmdDrawIndexedIndirect(cmd, from.joined, VkDeviceSize(stride) * at, part, stride);
            at += part;
            many -= part;
        }
    }
    const Device& context;
    VkCommandBuffer cmd;
    const DrawSources& from;
    DrawBindings bound;
    VkPipelineLayout layout{}, corners{};
    DepthWrite writes = DepthWrite::fixed;
    bool collects = false;
    rhi::WaitingDraws<VkDrawIndexedIndirectCommand> held;
};
static_assert(rhi::DrawRecorder<SceneRecorder<>>);

} // namespace raysynapse::gpu::vk
