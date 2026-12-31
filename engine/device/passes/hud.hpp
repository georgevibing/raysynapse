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

namespace engine::gpu::passes::output {

// What all quads with one source share. The layout is that of shaders/hud.slang.
struct HudFrame {
    glm::vec2 inverseSize;
    std::uint32_t first = 0; // The first quad of a draw. The interface sets it where the API does not count from there.
    float white = 0;         // Of an scRGB window. It is zero where the quads keep their encoding.
    std::uint32_t mode = 0;  // HudQuad::encoded for an sRGB texture, which reads as linear light.
    std::array<std::uint32_t, 3> spare{};
};
static_assert(sizeof(HudFrame) == 32);
inline constexpr std::array<rhi::Slot, 4> hudSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    {.number = 2, .access = rhi::BindingAccess::sampler},
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 1},
}};

// The quads of a gpu::Hud over a finished picture, for the pipeline and for the forward device. One draw takes all quads
// that follow each other and read the same picture. See shaders/hud.slang and docs/display.md.
template<rhi::EffectDevice Gpu>
class HudPass {
  public:
    // A view here is a place that shows a HUD with frames in flight of its own.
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

    // After the frame has its turn and before it records anything. All that can fail happens here. `formats` are those of the
    // scene's textures, as uploaded. `source` gives what a program reads for the source of a quad: a texture of the scene, or
    // a render target with HudQuad::feed. `white` is that of a window with linear light.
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
                part.release(view); // They hold the smaller one.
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
                uploads = {}, fresh = true; // Nothing has arrived there.
            }
            next = uploads;
            rows = next->take(sheet);
        }
        ++frame;
        HudFrame block{.inverseSize = {1.f / float(size.width), 1.f / float(size.height)}, .white = white};
        Hud::forEachBatch(hud.quads(), [&](std::size_t first, std::size_t count, std::uint32_t key) {
            const bool texture = key < HudQuad::glyphs;
            // Pictures that every scene can have come first. A place stays with its source, so a steady HUD fills nothing.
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
    // Into a target that keeps its picture, or that brings the colour of its background.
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
    // The rows of a frame that never got there come again.
    void submitted() {
        cleared = ready();
        if (next)
            uploads = std::move(*next), fresh = false;
        next.reset();
    }
    // Textures of the scene or render targets gave way to others. Submitted work can go on reading the old ones as long as
    // their owner keeps them.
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
    // For another source. Those that nobody has shown for a while give theirs back first, so the most that a HUD shows at
    // once counts and not all that it ever showed.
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
        std::optional<typename Gpu::Buffer> records; // Its quads.
        std::uint64_t room = 0;
    };
    struct Place { // Of one source.
        unsigned table = none, index = 0;
        std::uint64_t frame = 0; // That bound it last.
    };
    struct Step {
        unsigned part, index;
        rhi::Vertices quads;
    };
    typename Gpu::Kernel normal;
    std::optional<typename Gpu::Kernel> high;
    typename Gpu::Image blank; // Quads without a picture ignore it.
    bool cleared = false;      // That one, in a frame that was submitted.
    std::optional<typename Gpu::Image> glyphs;
    unsigned side = 0;
    bool fresh = false; // No submitted frame has written it.
    detail::GlyphUploads uploads;
    std::optional<detail::GlyphUploads> next; // With the rows of this frame.
    detail::GlyphUploads::Rows rows;
    std::vector<View> views;
    std::vector<rhi::LiveTables<Gpu>> tables;
    std::vector<Place> places;
    std::vector<Step> steps;
    std::vector<unsigned> spare; // Tables without a source.
    std::uint64_t frame = 0;
    rhi::Extent extent;
    bool linear = false;
};

} // namespace engine::gpu::passes::output
