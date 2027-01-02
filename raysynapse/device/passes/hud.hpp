// SPDX-License-Identifier: MIT
#pragma once

#include "../hud.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace raysynapse::gpu::passes::output {

// Constants of all quads with one source. Same layout as in shaders/hud.slang.
struct HudFrame {
    glm::vec2 inverseSize;
    std::uint32_t first = 0; // First quad of a draw. Set by the backend if the instance index starts at zero.
    float white = 0;         // White level of an scRGB window. Zero if the quads keep their encoding.
    std::uint32_t mode = 0;  // HudQuad::encoded for an sRGB texture, which is sampled as linear light.
    std::array<std::uint32_t, 3> spare{};
};
static_assert(sizeof(HudFrame) == 32);
inline constexpr std::array<rhi::Slot, 4> hudSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    {.number = 2, .access = rhi::BindingAccess::sampler},
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 1},
}};

// Draws the quads of a gpu::Hud over a finished image, for the pipeline and for the forward device. Consecutive quads with
// the same source share one draw. See shaders/hud.slang and docs/display.md.
template<rhi::EffectDevice Gpu>
class HudPass {
  public:
    // A view here is a target with its own frames in flight.
    void create(Gpu& gpu, unsigned count) {
        normal = screen(gpu, rhi::Format::display);
        blank = gpu.image({.size = {1, 1}, .format = rhi::Format::r8, .label = "Empty image", .zeroed = true, .copied = true, .stored = false});
        views.resize(count);
        grow(gpu);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    void enableHdr(Gpu& gpu) {
        if (!high)
            high = screen(gpu, rhi::Format::rgba16f);
    }

    // Call once the frame has its slot and before it records anything. Everything that can fail happens here. `formats`:
    // uploaded formats of the scene textures. `source` returns the binding for the source of a quad: a scene texture, or a
    // render target with HudQuad::feed. `white`: white level of a window with linear light.
    void prepare(Gpu& gpu, unsigned view, const Hud& hud, rhi::Extent size, bool hdr, float white, const auto& formats,
                 const auto& source) {
        steps.clear(), rows = {}, next.reset();
        extent = size, linear = hdr;
        if (hud.empty())
            return;
        if (hdr)
            enableHdr(gpu);
        const auto quads = std::as_bytes(hud.quads());
        auto& [records, room] = views.at(view);
        if (!records || room < quads.size()) {
            const auto bytes = std::bit_ceil(std::max<std::uint64_t>(quads.size(), 4096));
            auto larger = gpu.buffer({.bytes = bytes, .label = "HUD", .corners = true, .written = true});
            for (auto& part : tables)
                part.release(view); // They reference the smaller buffer.
            if (records)
                gpu.retire(std::move(*records));
            records = std::move(larger), room = bytes;
        }
        gpu.write(*records, 0, quads);
        if (const auto& sheet = hud.glyphSheet()) {
            if (!glyphs || side != sheet->size) {
                auto other = gpu.image({.size = {sheet->size, sheet->size}, .format = rhi::Format::r8, .label = "Glyph sheet",
                                        .zeroed = true, .copied = true, .stored = false});
                if (glyphs)
                    gpu.retire(std::move(*glyphs));
                glyphs = std::move(other), side = sheet->size;
                uploads = {}, fresh = true; // The new atlas is empty.
            }
            next = uploads;
            rows = next->take(sheet);
        }
        ++frame;
        HudFrame block{.inverseSize = {1.f / float(size.width), 1.f / float(size.height)}, .white = white};
        Hud::forEachBatch(hud.quads(), [&](std::size_t first, std::size_t count, std::uint32_t key) {
            const bool texture = key < HudQuad::glyphs;
            // Sources that exist in every scene come first. Each source keeps its table, so a steady HUD writes no
            // bindings.
            const std::size_t at = key == HudQuad::none ? 0 : key == HudQuad::glyphs ? 1 : texture ? 2 + maxTargets + key : 2 + (key & ~HudQuad::feed);
            if (at >= places.size())
                places.resize(at + 1);
            auto& place = places[at];
            if (place.frame != frame) {
                if (place.table == none)
                    place.table = table(gpu);
                block.mode = texture && detail::hudMode(formats[key]) == detail::hudSrgb ? HudQuad::encoded : 0;
                const auto picture = key == HudQuad::none ? gpu.source(blank) : key == HudQuad::glyphs ? gpu.source(*glyphs) : source(key);
                place.index = tables[place.table / perPart].bind(gpu, view, place.table % perPart, hdr ? *high : normal,
                                                                 std::as_bytes(std::span(&block, 1)), std::array{gpu.source(*records), picture});
                place.frame = frame;
            }
            steps.push_back({place.table / perPart, place.index, {6, unsigned(count), unsigned(first)}});
        });
    }
    // Into a target that keeps its content, or that is cleared to its background colour.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const typename Gpu::Target& target) {
        if (ready() && !cleared)
            recorder.zero(blank);
        if (next && fresh)
            recorder.zero(*glyphs);
        if (rows.count) {
            const rhi::Stroke stroke{.where = {0, rows.first, side, rows.count},
                                     .texels = std::as_bytes(std::span(rows.pixels, std::size_t(side) * rows.count)), .texel = 1};
            recorder.load(gpu, *glyphs, std::span(&stroke, 1));
        }
        recorder.begin("HUD");
        recorder.open(target, extent);
        for (const auto& step : steps)
            recorder.draw(linear ? *high : normal, tables[step.part].tables, step.index, step.quads, {0, 0, extent.width, extent.height});
        recorder.close(target);
        recorder.end();
    }
    // Call after submission. The uploads of an abandoned frame are repeated.
    void submitted() {
        cleared = ready();
        if (next)
            uploads = std::move(*next), fresh = false;
        next.reset();
    }
    // Scene textures or render targets were replaced. Submitted work can still read the old ones while their owner keeps
    // them alive.
    void forget() {
        for (auto& part : tables)
            part.unbind();
    }

  private:
    static constexpr unsigned perPart = 32, none = ~0u;
    [[nodiscard]] static typename Gpu::Kernel screen(Gpu& gpu, rhi::Format target) {
        return gpu.screen({.vertex = "hud-vs", .pixel = "hud-ps", .vertexEntry = "vsHud", .pixelEntry = "psHud", .label = "HUD",
                           .slots = hudSlots, .target = target, .blend = rhi::Blend::stack, .constantBytes = sizeof(HudFrame),
                           .corners = true, .from = unsigned(offsetof(HudFrame, first) / 4)});
    }
    void grow(Gpu& gpu) {
        rhi::LiveTables<Gpu> part;
        part.create(gpu, unsigned(views.size()), perPart, hudSlots, sizeof(HudFrame));
        tables.push_back(std::move(part));
        for (unsigned i = 0; i < perPart; ++i)
            spare.push_back(unsigned(tables.size()) * perPart - 1 - i);
    }
    // A table for another source. Reuses tables of sources that were not shown for 64 frames, so the count follows the
    // number of sources in use.
    [[nodiscard]] unsigned table(Gpu& gpu) {
        if (spare.empty())
            for (auto& place : places)
                if (place.table != none && place.frame + 64 < frame)
                    spare.push_back(std::exchange(place.table, none));
        if (spare.empty())
            grow(gpu);
        const auto last = spare.back();
        spare.pop_back();
        return last;
    }
    struct View {
        std::optional<typename Gpu::Buffer> records; // The quads.
        std::uint64_t room = 0;
    };
    struct Place { // State of one source.
        unsigned table = none, index = 0;
        std::uint64_t frame = 0; // Last frame that used it.
    };
    struct Step {
        unsigned part, index;
        rhi::Vertices quads;
    };
    typename Gpu::Kernel normal;
    std::optional<typename Gpu::Kernel> high;
    typename Gpu::Image blank; // Ignored by quads without an image.
    bool cleared = false;      // `blank` was cleared in a submitted frame.
    std::optional<typename Gpu::Image> glyphs;
    unsigned side = 0;
    bool fresh = false; // No submitted frame has written the atlas.
    detail::GlyphUploads uploads;
    std::optional<detail::GlyphUploads> next; // With the uploads of this frame.
    detail::GlyphUploads::Rows rows;
    std::vector<View> views;
    std::vector<rhi::LiveTables<Gpu>> tables;
    std::vector<Place> places;
    std::vector<Step> steps;
    std::vector<unsigned> spare; // Unused tables.
    std::uint64_t frame = 0;
    rhi::Extent extent;
    bool linear = false;
};

} // namespace raysynapse::gpu::passes::output
