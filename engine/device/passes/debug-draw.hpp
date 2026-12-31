// SPDX-License-Identifier: MIT
#pragma once

#include "../debug-draw.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <utility>
#include <vector>

namespace engine::gpu::passes::output {

// The numbers are those of shaders/debug-draw.slang.
inline constexpr std::array<rhi::Slot, 3> debugSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    // The scene, with its distance in alpha.
    {.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact},
}};

// Debug shapes of a pipeline with Quality::debugDraw. One draw of six corners for each line or triangle, over the finished
// picture and below the HUD. See docs/debug-draw.md.
template<rhi::EffectDevice Gpu>
class DebugPass {
  public:
    void create(Gpu& gpu, unsigned slots) {
        normal = screen(gpu, rhi::Format::display, true); // A browser holds the page if a shape comes before it is ready.
        tables.create(gpu, slots, 1, debugSlots, 0);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    void enableHdr(Gpu& gpu) {
        if (!high)
            high = screen(gpu, rhi::Format::rgba16f, false); // For this frame.
    }
    // Of the shapes, for one frame.
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t sum = 0;
        for (const auto& view : views)
            sum += view.room;
        return sum;
    }

    // After the frame has its turn and before it records anything. All that can fail happens here. `white` is that of a
    // window with linear light.
    void prepare(Gpu& gpu, unsigned view, const detail::DebugWork& work, bool hdr, float white) {
        if (hdr)
            enableHdr(gpu);
        auto& [block, records, room] = views.at(view);
        const auto shapes = std::as_bytes(std::span(work.records));
        if (!block)
            block = gpu.block({sizeof(detail::DebugFrame), "Debug shapes"});
        if (!records || room < shapes.size()) {
            const auto bytes = std::bit_ceil(std::max<std::uint64_t>(shapes.size(), 4096));
            auto larger = gpu.buffer({.bytes = bytes, .label = "Debug shapes", .corners = true, .written = true});
            tables.release(view); // They hold the smaller one.
            if (records)
                gpu.retire(std::move(*records));
            records = std::move(larger), room = bytes;
        }
        gpu.write(*records, 0, shapes);
        auto frame = work.frame;
        frame.size.z = white;
        constants = gpu.write(*block, std::as_bytes(std::span(&frame, 1)), false);
        program = hdr ? &*high : &normal;
        area = {0, 0, unsigned(frame.size.x), unsigned(frame.size.y)};
        count = unsigned(work.records.size());
    }
    // What prepare() got, into a target that keeps its picture. `scene` is the resolved history of this frame.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, const typename Gpu::Source& scene,
                const typename Gpu::Target& shown) {
        const auto index = tables.bind(gpu, view, 0, *program, {}, std::array{constants, gpu.source(*views.at(view).records), scene});
        recorder.begin("Debug shapes");
        recorder.open(shown, rhi::Extent{area.width, area.height});
        recorder.draw(*program, tables.tables, index, rhi::Vertices{6, count}, area);
        recorder.close(shown);
        recorder.end();
    }
    // The owner of the scene that a view read gives it up and keeps it until submitted work is over.
    void forget(unsigned view) { tables.release(view); }

  private:
    [[nodiscard]] static typename Gpu::Kernel screen(Gpu& gpu, rhi::Format target, bool later) {
        return gpu.screen({.vertex = "debug-draw-vs", .pixel = "debug-draw-ps", .vertexEntry = "vsDebug", .pixelEntry = "psDebug",
                           .label = "Debug shapes", .slots = debugSlots, .target = target, .blend = rhi::Blend::over, .later = later,
                           .needed = later, .corners = true});
    }
    struct View { // Made when it first shows a shape.
        std::optional<typename Gpu::Block> block;
        std::optional<typename Gpu::Buffer> records;
        std::uint64_t room = 0;
    };
    typename Gpu::Kernel normal;
    std::optional<typename Gpu::Kernel> high;
    rhi::LiveTables<Gpu> tables;
    std::vector<View> views;
    // Of the frame that prepare() saw last.
    typename Gpu::Source constants;
    const typename Gpu::Kernel* program = nullptr;
    rhi::Area area;
    unsigned count = 0;
};

} // namespace engine::gpu::passes::output
