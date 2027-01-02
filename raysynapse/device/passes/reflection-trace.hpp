// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "reflection.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::gpu::passes::reflection {

// Bindings for clearing the last two resources of a trace.
inline constexpr std::array<rhi::Slot, 2> resetSlots{{{11, rhi::BindingAccess::storageWrite, 1}, {12, rhi::BindingAccess::storageWrite, 2}}};
// Downsamples an image and its depth. The tiles say whether a ray needs that depth.
inline constexpr std::array<rhi::Slot, 5> halveSlots{{
    {.number = 0, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact},
    {1, rhi::BindingAccess::store, 0, rhi::Format::rgba16f},
    {.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact},
    {3, rhi::BindingAccess::store, 1, rhi::Format::rgba16f},
    {4, rhi::BindingAccess::storageReadWrite, 2},
}};
// Blends a mirrored view with its history.
template<bool four>
inline constexpr std::array<rhi::Slot, 5> blendSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact, .multisampled = four},
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 2, .texel = rhi::Texel::exact},
    {4, rhi::BindingAccess::store, 0, rhi::Format::rgba16f},
}};
// `raw` reads the samples of a mirrored view without a history. The indirect arguments of the next dispatch are written
// last, because WebGPU cannot bind them in that dispatch.
template<bool four, bool raw>
inline constexpr std::array<rhi::Slot, 13> traceSlots{{
    {.number = 0, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {.number = 1, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact, .multisampled = four},
    {2, rhi::BindingAccess::sample, 2}, // The previous image.
    {3, rhi::BindingAccess::sample, 3}, // Its mip levels and, in 7, their depth.
    {.number = 4, .access = rhi::BindingAccess::uniform, .block = true},
    {5, rhi::BindingAccess::sampler},
    {6, rhi::BindingAccess::store, 0, rhi::Format::rgba16f},
    {7, rhi::BindingAccess::sample, 4},
    {.number = 8, .access = rhi::BindingAccess::sample, .place = 5, .texel = rhi::Texel::exact, .multisampled = raw}, // The mirrored view.
    {9, rhi::BindingAccess::sample, 6},
    {10, rhi::BindingAccess::sample, 7},
    {11, rhi::BindingAccess::storageReadWrite, 1}, // The list of tiles.
    {12, rhi::BindingAccess::storageReadWrite, 2}, // The number of tiles.
}};

// Images that a view creates for them, also for a backend that computes their size first. Level 0 of both chains rounds up.
[[nodiscard]] constexpr rhi::ImageDesc picture(rhi::Extent size, const char* label, bool zeroed = false) {
    return {.size = size, .format = rhi::Format::rgba16f, .label = label, .zeroed = zeroed};
}
[[nodiscard]] constexpr std::array<rhi::ImageDesc, 2> halves(rhi::Extent size) {
    auto color = picture({(size.width + 1) / 2, (size.height + 1) / 2}, "Reflection pyramid", true);
    color.levels = detail::reflectionMipCount(size.width, size.height);
    auto bounds = color;
    bounds.label = "Reflection depth bounds";
    return {color, bounds};
}
[[nodiscard]] constexpr std::array<rhi::ImageDesc, 3> images(rhi::Extent size) {
    const auto [color, bounds] = halves(size);
    return {picture(size, "Reflection result"), color, bounds};
}
[[nodiscard]] constexpr std::array<rhi::BufferDesc, 2> buffers(rhi::Extent size) {
    return {{{.bytes = detail::reflectionTiles(size.width, size.height), .label = "Reflection tiles"},
             {.bytes = 3 * sizeof(std::uint32_t), .label = "Trace dispatch", .indirect = true}}};
}
// The same for its mirror: the mip levels and the history, if it has them.
[[nodiscard]] inline std::vector<rhi::ImageDesc> mirrorImages(rhi::Extent size, unsigned samples, bool blends) {
    if (samples > 1 && !blends)
        return {};
    const auto [color, bounds] = halves(size);
    std::vector<rhi::ImageDesc> list{color, bounds};
    if (blends)
        list.resize(4, picture(size, "Mirror history", true));
    return list;
}

// Quality::screenReflections: screen-space reflections and mirrors. The rays of this frame start at its front surfaces and
// are tested against the image of the previous frame. One program finds the tiles with such rays, and the next one is
// dispatched for those tiles only. See shaders/reflect-trace.slang, shaders/reflect-pyramid.slang and docs/reflections.md.
template<rhi::EffectDevice Gpu>
class TracePass {
    using Image = typename Gpu::Image;
    using Buffer = typename Gpu::Buffer;
    using Bound = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Kernel = typename Gpu::Kernel;
    using Change = rhi::Change<Gpu>;

  public:
    // An image at half resolution and below, with the nearest and farthest depth of each texel area.
    struct Halves {
        Image color, bounds;
        unsigned levels = 0;
        rhi::Extent size;             // Size of level 0.
        typename Gpu::Tables tables;  // One for each level that reads the previous level.
    };
    // State of one view. A backend creates the next one before it releases the old one, and only while no submitted work
    // can read the old one. A new one has no history.
    struct View {
        History past;
        Image result; // Reflected light and its weight.
        Buffer tiles, counts;
        Halves before;
        // Of a mirrored view. Mip levels exist if it has a single sample or a history.
        rhi::Extent mirror;
        std::array<Image, 2> history;
        Halves mirrored;

        explicit operator bool() const { return before.levels; }
        // Forgets the borrowed images. Submitted work must not be reading them.
        void unbind() { starts.release(0), blends.release(0), traces.release(0); }
        // Also drops the history, if the next image does not have one.
        void release() {
            unbind();
            past.source = {};
        }

      private:
        friend class TracePass;
        typename Gpu::Block constants;
        typename Gpu::Tables clear;
        rhi::LiveTables<Gpu> starts, blends, traces;
        bool zeroed = false;
    };
    // Borrowed from the backend: the front surfaces of this frame and the image of the last one.
    struct Loans {
        Lent surface, position, before;
        struct Mirror {
            Lent light, motion;
            Bound camera;              // Constants of the mirrored camera, for its history.
            std::optional<Bound> crop; // An image of the size of the whole view, if the front surfaces are stored below the mirrored view.
        };
        std::optional<Mirror> mirror{};
    };
    struct Kind {
        unsigned samples = 1;
        bool blends = false; // A mirrored view has a history.
        bool wet = false;    // The ground can be wet.
    };

    void create(Gpu& gpu, const Kind& wanted) {
        kind = wanted;
        const bool four = kind.samples == 4;
        const std::string ending = !four ? "" : kind.blends ? "-4-history" : "-4";
        const auto program = [&](const std::string& file, const char* entry, const char* label, std::span<const rhi::Slot> slots) {
            return gpu.kernel({.file = file.c_str(), .entry = entry, .label = label, .slots = slots});
        };
        first = program("reflect-first", "reflectFirst", "Reflection pyramid", halveSlots);
        halve = program("reflect-reduce", "reflectReduce", "Reflection pyramid", halveSlots);
        reset = program("reflect-reset", "reflectResetCS", "Reset reflection tiles", resetSlots);
        classify = program("reflect-classify" + ending, "reflectClassifyCS", "Classify reflection tiles", all());
        trace = program((kind.wet ? "weather-reflect-trace" : "reflect-trace") + ending, "reflectTraceCS", "Trace reflections", all().first(12));
        if (kind.blends)
            blend = program(four ? "reflect-history-4" : "reflect-history", "reflectHistoryCS", "Resolve mirrored view", mixes());
        made = true;
    }
    [[nodiscard]] bool ready() const { return made; }

    [[nodiscard]] View view(Gpu& gpu, rhi::Extent size) const {
        View next;
        const auto [result, color, bounds] = images(size);
        const auto [tiles, counts] = buffers(size);
        next.result = gpu.image(result);
        next.tiles = gpu.buffer(tiles), next.counts = gpu.buffer(counts);
        next.before = chain(gpu, color, bounds, next.tiles);
        next.constants = gpu.block({sizeof(detail::ReflectionConstants), "Reflection constants"});
        next.clear = gpu.tables({1, resetSlots});
        gpu.fill(next.clear, 0, reset, std::array{gpu.source(next.tiles), gpu.source(next.counts)});
        next.starts.create(gpu, 1, 4, halveSlots, 0);
        next.traces.create(gpu, 1, 4, all(), 0);
        return next;
    }
    // For a mirrored camera of this size, which the backend draws into its own images.
    void addMirror(Gpu& gpu, View& view, rhi::Extent size) const {
        const auto list = mirrorImages(size, kind.samples, kind.blends);
        if (!list.empty())
            view.mirrored = chain(gpu, list[0], list[1], view.tiles);
        if (kind.blends) {
            view.history = {gpu.image(list[2]), gpu.image(list[3])};
            view.blends.create(gpu, 1, 2, mixes(), 0);
        }
        view.mirror = size;
    }

    // Call after the front surfaces of the view are drawn, and after its mirrored camera if it has one. `turn`: index of
    // the history that this frame writes, for the image and for the mirrored view.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, View& view, const Loans& in, const detail::ReflectionConstants& constants,
                unsigned turn) const {
        using enum rhi::State;
        const auto& mirror = in.mirror;
        const bool blends = mirror && kind.blends;
        const auto values = gpu.write(view.constants, std::as_bytes(std::span(&constants, 1)), false);
        const auto tiles = gpu.source(view.tiles);
        // Without a mirror the last three images are not read, but need a valid binding.
        const auto seen = blends ? gpu.source(view.history[turn]) : mirror ? mirror->light.source : kind.blends ? in.before.source : in.surface.source;
        const auto& wide = mirror && view.mirrored.levels ? view.mirrored : view.before;
        const std::array bound{in.surface.source, in.position.source, in.before.source, gpu.source(view.before.color), values,
                               gpu.source(view.result), gpu.source(view.before.bounds), seen, gpu.source(wide.color),
                               gpu.source(wide.bounds), tiles, gpu.source(view.counts)};
        const auto sorted = view.traces.bind(gpu, 0, turn, classify, {}, bound);
        const auto traced = view.traces.bind(gpu, 0, 2 + turn, trace, {}, std::span(bound).first(11));

        if (!view.zeroed) { // These are written before they are read, but a table binds them.
            recorder.zero(view.before.color), recorder.zero(view.before.bounds);
            if (kind.blends && view.mirror.width)
                recorder.zero(view.history[0]), recorder.zero(view.history[1]);
        }
        std::array<const Lent*, 5> list{&in.surface, &in.position, &in.before};
        std::size_t count = 3;
        if (mirror && mirror->light.source != in.surface.source) // One image can hold both.
            list[count++] = &mirror->light, list[count++] = &mirror->motion;
        const auto loans = std::span(list).first(blends ? count : std::min<std::size_t>(count, 4));
        recorder.borrow(loans);
        recorder.begin("Trace reflections");
        const Change waits{.buffer = &view.tiles, .from = write, .to = write};
        recorder.order(std::array{Change{.image = &view.result, .from = none, .to = write}, Change{.buffer = &view.tiles, .from = none, .to = write},
                                  Change{.buffer = &view.counts, .from = none, .to = write}});
        recorder.dispatch(reset, view.clear, 0, {1, 1, 1});
        recorder.order(std::array{waits, Change{.buffer = &view.counts, .from = write, .to = write}});
        if (blends) {
            const auto* const target = &view.history[turn];
            const auto table = view.blends.bind(gpu, 0, turn, blend, {}, std::array{mirror->camera, mirror->light.source, mirror->motion.source,
                                                                                    gpu.source(view.history[1 - turn]), gpu.source(*target)});
            recorder.order(std::array{Change{.image = target, .from = none, .to = write}});
            recorder.dispatch(blend, view.blends.tables, table, groups(view.mirror));
            recorder.order(std::array{Change{.image = target, .from = write, .to = read}});
        }
        const auto filter = [&](const Halves& to, unsigned step, const Bound& from, const Bound& depth) {
            const auto start = view.starts.bind(gpu, 0, step + turn, first, {}, std::array{from, gpu.source(to.color, 0), depth, gpu.source(to.bounds, 0), tiles});
            const auto both = [&](unsigned level, rhi::State was, rhi::State next) {
                return std::array{Change{.image = &to.color, .from = was, .to = next, .level = level},
                                  Change{.image = &to.bounds, .from = was, .to = next, .level = level}};
            };
            for (unsigned level = 0; level < to.levels; ++level) {
                const auto opened = both(level, none, write);
                if (level) {
                    const auto closed = both(level - 1, write, read);
                    recorder.order(std::array{closed[0], closed[1], waits, opened[0], opened[1]});
                } else
                    recorder.order(opened);
                recorder.dispatch(level ? halve : first, level ? to.tables : view.starts.tables, level ? level - 1 : start,
                                  groups({std::max(1u, to.size.width >> level), std::max(1u, to.size.height >> level)}));
            }
            const auto closed = both(to.levels - 1, write, read);
            recorder.order(std::array{closed[0], closed[1], waits});
        };
        if (mirror && view.mirrored.levels)
            filter(view.mirrored, 2, seen, blends ? seen : mirror->crop.value_or(seen)); // A history has the size of the mirror only.
        recorder.dispatch(classify, view.traces.tables, sorted, groups({constants.viewport.x, constants.viewport.y}));
        recorder.order(std::array{waits, Change{.image = &view.result, .from = write, .to = write},
                                  Change{.buffer = &view.counts, .from = write, .to = arguments}});
        if (constants.limits.x > 0) // A previous image exists. Otherwise no tile has a ray that needs it.
            filter(view.before, 0, in.before.source, in.before.source);
        recorder.dispatch(trace, view.traces.tables, traced, gpu.source(view.counts), 0);
        recorder.order(std::array{Change{.image = &view.result, .from = write, .to = read}, Change{.buffer = &view.tiles, .from = write, .to = read},
                                  Change{.buffer = &view.counts, .from = arguments, .to = read}});
        recorder.end();
        recorder.give(loans);
    }
    // Call after the frame was submitted, also without a trace. An abandoned frame leaves the history unchanged.
    static void submitted(View& view, const Trace& attempt) {
        attempt.submitted(view.past);
        view.zeroed |= attempt.active;
    }

  private:
    [[nodiscard]] std::span<const rhi::Slot, 13> all() const {
        return kind.samples != 4 ? traceSlots<false, false> : kind.blends ? traceSlots<true, false> : traceSlots<true, true>;
    }
    [[nodiscard]] std::span<const rhi::Slot> mixes() const {
        if (kind.samples == 4)
            return blendSlots<true>;
        return blendSlots<false>;
    }
    [[nodiscard]] static rhi::Groups groups(rhi::Extent size) { return {(size.width + 7) / 8, (size.height + 7) / 8}; }
    [[nodiscard]] Halves chain(Gpu& gpu, const rhi::ImageDesc& color, const rhi::ImageDesc& bounds, const Buffer& tiles) const {
        Halves next{.color = gpu.image(color), .bounds = gpu.image(bounds), .levels = color.levels, .size = color.size};
        if (color.levels > 1)
            next.tables = gpu.tables({color.levels - 1, halveSlots});
        for (unsigned level = 1; level < color.levels; ++level)
            gpu.fill(next.tables, level - 1, halve, std::array{gpu.source(next.color, level - 1), gpu.source(next.color, level),
                                                               gpu.source(next.bounds, level - 1), gpu.source(next.bounds, level), gpu.source(tiles)});
        return next;
    }

    Kernel first, halve, reset, classify, trace, blend;
    Kind kind;
    bool made = false;
};

} // namespace raysynapse::gpu::passes::reflection
