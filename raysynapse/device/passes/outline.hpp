// SPDX-License-Identifier: MIT
#pragma once

#include "../outline.hpp"
#include "../page-frame.hpp"
#include "../rhi/effects.hpp"
#include "output.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <vector>

namespace raysynapse::gpu::passes::output {

// All steps read one block. Binding numbers as in shaders/outline.slang.
inline constexpr rhi::Slot outlineBlock{.number = 0, .access = rhi::BindingAccess::uniform, .block = true};
template<bool four>
inline constexpr std::array<rhi::Slot, 4> outlineFind{{
    outlineBlock,
    {.number = 1, .access = rhi::BindingAccess::sample, .place = 0, .texel = rhi::Texel::exact, .multisampled = four},
    {.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::integer, .multisampled = four},
    // The scene, with depth in alpha.
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 2, .texel = rhi::Texel::exact},
}};
inline constexpr std::array<rhi::Slot, 2> outlineSpread{{
    outlineBlock,
    {.number = 4, .access = rhi::BindingAccess::sample, .place = 3, .texel = rhi::Texel::exact},
}};
inline constexpr std::array<rhi::Slot, 3> outlineShow{{
    outlineBlock,
    {.number = 4, .access = rhi::BindingAccess::sample, .place = 3, .texel = rhi::Texel::exact},
    {.number = 5, .access = rhi::BindingAccess::sample, .place = 4, .texel = rhi::Texel::exact},
}};

// Quality::outlineSamples: outlines of marked objects. The backend draws the marked shapes with its own programs. Three
// draws then find the occluded parts, compute the distance to the shape and blend the colours over the finished image. All
// views share the images. See shaders/outline.slang and docs/outlines.md.
template<rhi::EffectDevice Gpu>
class OutlinePass {
  public:
    void create(Gpu& gpu, unsigned slots, unsigned sampleCount) {
        samples = sampleCount;
        depthBytes = gpu.texelBytes(rhi::Format::depthStencil, samples);
        find = samples == 4 ? screen(gpu, "outline-find4-ps", "psFind", outlineFind<true>, rhi::Format::rg8)
                            : screen(gpu, "outline-find-ps", "psFind", outlineFind<false>, rhi::Format::rg8);
        spread = screen(gpu, "outline-spread-ps", "psSpread", outlineSpread, rhi::Format::rgba8);
        show = screen(gpu, "outline-show-ps", "psShow", outlineShow, rhi::Format::display);
        tables.create(gpu, slots, 3, outlineFind<false>, 0);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    // State of the programs. The one for an HDR window is compiled in the first frame that needs it.
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu) const {
        return std::max({gpu.state(find), gpu.state(spread), gpu.state(show)});
    }
    [[nodiscard]] std::uint64_t bytes() const { return detail::outlineBytes(size, samples, depthBytes); }
    void enableHdr(Gpu& gpu) {
        if (!high)
            high = screen(gpu, "outline-show-ps", "psShow", outlineShow, rhi::Format::rgba16f, false); // Needed by this frame.
    }

    // Call before the frame records anything. Larger images block until the GPU is idle where the API needs it. `largest`
    // is the size of the largest view, so that the images are not resized between views.
    void prepare(Gpu& gpu, unsigned view, const detail::OutlineWork& work, glm::uvec2 output, glm::uvec2 largest,
                 bool hdr) {
        if (hdr)
            enableHdr(gpu);
        auto& blocks = views.at(view);
        if (!blocks)
            blocks = Blocks{gpu.block({sizeof(detail::PageFrame), "Outlined draws"}),
                            gpu.block({sizeof(detail::OutlineFrame), "Outlines"})};
        const auto next = detail::outlineImage(size, work.area, output, largest);
        if (next == size)
            return;
        if (images) {
            gpu.idle();
            for (unsigned i = 0; i < views.size(); ++i)
                tables.release(i); // They reference the old images.
        }
        size = glm::uvec2(0); // If the allocation fails, the next call starts again.
        images.reset();
        const rhi::Extent extent{next.x, next.y};
        using enum rhi::Format;
        images = Images{
            gpu.image({.size = extent, .format = depthStencil, .label = "Outlined draws", .samples = samples}),
            gpu.image({.size = extent, .format = rg8, .label = "Outline shapes", .drawn = true}),
            gpu.image({.size = extent, .format = rgba8, .label = "Outline distances", .drawn = true})};
        size = next;
    }
    void release(unsigned view) {
        tables.release(view);
        views.at(view).reset();
    }
    // The owner of the scene image that a view read releases it, and keeps it alive for submitted work. Every frame in
    // flight has its own tables, so nothing blocks.
    void forget(unsigned view) { tables.release(view); }

    // `motion`: see detail::PageFrame. `scene`: the resolved history of this frame. `white`: diffuse white of an HDR
    // window, or zero. `bind` gets the open marks and the constants for the page programs, and `emit` then draws one list
    // of shapes.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, const detail::OutlineWork& work,
                glm::vec2 motion, const typename Gpu::Source& scene, const typename Gpu::Target& shown, float white,
                const auto& bind, const auto& emit) {
        auto& blocks = *views.at(view);
        detail::PageFrame page{};
        page.matrix = work.matrix;
        page.motion = {motion, 0, 0};
        auto frame = work.frame;
        frame.other.z = white;
        const auto drawn = gpu.write(blocks.page, std::as_bytes(std::span(&page, 1)), false);
        const auto block = gpu.write(blocks.frame, std::as_bytes(std::span(&frame, 1)), false);

        const rhi::Area used{0, 0, work.area.z, work.area.w};
        const auto& [marked, found, nearest] = *images;
        recorder.begin("Outlines");
        auto marks = recorder.mark(marked, {used.width, used.height});
        bind(marks, drawn);
        output::marks(work, [&](unsigned number, auto shapes) {
            marks.number(number);
            emit(marks, shapes);
        });
        recorder.marked(marked);
        const auto draw = [&](unsigned step, const typename Gpu::Kernel& program, const typename Gpu::Target& target,
                              const rhi::Area& area, const auto&... sources) {
            const auto index = tables.bind(gpu, view, step, program, {}, std::array{block, sources...});
            recorder.draw(program, tables.tables, index, target, area);
        };
        draw(0, find, gpu.target(found), used, gpu.source(marked, rhi::Plane::depth),
             gpu.source(marked, rhi::Plane::stencil), scene);
        draw(1, spread, gpu.target(nearest), used, gpu.source(found));
        const rhi::Area place{work.area.x, work.area.y, work.area.z, work.area.w};
        draw(2, white > 0 ? *high : show, shown, place, gpu.source(found), gpu.source(nearest));
        recorder.end();
    }

  private:
    [[nodiscard]] static typename Gpu::Kernel screen(Gpu& gpu, const char* file, const char* entry,
                                                     std::span<const rhi::Slot> slots, rhi::Format target,
                                                     bool later = true) {
        const bool shows = target == rhi::Format::display || target == rhi::Format::rgba16f;
        return gpu.screen({.vertex = "outline-vs", .pixel = file, .vertexEntry = "vsOutline", .pixelEntry = entry,
                           .label = "Outlines", .slots = slots, .target = target,
                           .blend = shows ? rhi::Blend::over : rhi::Blend::none, .later = later});
    }
    struct Images {
        typename Gpu::Image marked, found, nearest;
    };
    struct Blocks {
        typename Gpu::Block page, frame;
    };
    unsigned samples = 1, depthBytes = 4;
    typename Gpu::Kernel find, spread, show;
    std::optional<typename Gpu::Kernel> high;
    glm::uvec2 size{0};
    std::optional<Images> images;
    rhi::LiveTables<Gpu> tables;
    std::vector<std::optional<Blocks>> views; // Created when a view first shows an outline.
};

} // namespace raysynapse::gpu::passes::output
