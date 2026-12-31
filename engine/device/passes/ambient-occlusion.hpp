// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "occlusion.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::passes::occlusion {

// Of the first step, which looks from the depth and fills the scratch buffer. The last three are for hardware rays. No
// program needs the clouds and the new field together, so each keeps to four storage buffers.
template<bool four>
inline constexpr std::array<rhi::Slot, 10> lookSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {3, rhi::BindingAccess::storageWrite},
    {4, rhi::BindingAccess::storageRead, 2}, // The field of the last frame.
    {6, rhi::BindingAccess::storageRead, 3}, // The light buffer, with the probes and the light points.
    {7, rhi::BindingAccess::sampler},
    {8, rhi::BindingAccess::storageRead, 4}, // What the clouds leave of the sun.
    {9, rhi::BindingAccess::storageRead, 5}, // The scene, its vertices and its indices.
    {10, rhi::BindingAccess::storageRead, 6},
    {11, rhi::BindingAccess::storageRead, 7},
}};
// Of the steps after it.
template<bool four>
inline constexpr std::array<rhi::Slot, 8> filterSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact, .multisampled = four}, // Motion.
    {3, rhi::BindingAccess::storageReadWrite},
    {4, rhi::BindingAccess::storageRead, 2},
    {5, rhi::BindingAccess::storageWrite, 1}, // The field of this frame.
    {6, rhi::BindingAccess::storageRead, 3},
    {7, rhi::BindingAccess::sampler},
}};

// Ambient occlusion with Quality::ambientOcclusion only. The camera normally reads the field of the frame before. After a
// cut, rays from light points write one from the depth of this frame, in time for the same camera. Each view keeps two
// fields and a scratch buffer of its size. See shaders/ambient-occlusion.slang and docs/ambient-occlusion.md.
template<rhi::EffectDevice Gpu>
class FieldPass {
    using Bound = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Buffer = typename Gpu::Buffer;
    using Kernel = typename Gpu::Kernel;

  public:
    struct Loans {
        Lent depth, motion, light;
        Bound clouds;                 // Any buffer without an open sky.
        std::span<const Bound> scene; // For hardware rays, three buffers. Otherwise the probes find what a ray hits.
    };

    // `air` names the ray programs that know the clouds of an open sky, or is empty. `tiled`: the smoother of this API
    // gathers both layers of the points in one group.
    void create(Gpu& gpu, unsigned count, unsigned sceneSamples, bool probes, const std::string& air, bool sharesTiles) {
        four = sceneSamples == 4, tiled = sharesTiles;
        prefix = air + "ambient-occlusion-";
        horizon = look(gpu, "ambient-occlusion-horizon", 7);
        filter = after(gpu, "ambient-occlusion-filter", "filterPass", four);
        if (probes) {
            traced = look(gpu, prefix + "traced", 7);
            pointRays = look(gpu, prefix + "point-rays", 7);
            smooth = after(gpu, "ambient-occlusion-point-smooth", "smoothPass", false);
            pointFilter = after(gpu, "ambient-occlusion-point-filter", "filterPass", four);
        }
        lookTables.create(gpu, count, 2, looks().first(7), 0);
        filterTables.create(gpu, count, 2, filters(), 0);
        views.resize(count);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // The program for hardware rays from light points, on an API that has one.
    [[nodiscard]] std::string queryFile() const { return prefix + "point-query" + (four ? "4" : ""); }
    void addQuery(Gpu& gpu) {
        query = look(gpu, prefix + "point-query", 10);
        queryTables.create(gpu, unsigned(views.size()), 2, looks(), 0);
    }

    // Whether prepare() makes no buffer for this view.
    [[nodiscard]] bool holds(unsigned index, rhi::Extent size, const Choice& choice) const {
        return choice.source != Source::field || views.at(index).holds(Layout(size.width, size.height, choice.rays));
    }
    // Returns what the constants of the camera say about its occlusion. `pointsBegin` is where the points of the view start
    // in the light buffer. Another size starts a new history. Rays at every pixel can need more scratch, which keeps it.
    glm::vec4 prepare(Gpu& gpu, unsigned index, const Seen& seen, const AmbientOcclusion& settings, const Choice& choice,
                      std::uint64_t pointsBegin) {
        auto& view = views.at(index);
        work = {};
        if (choice.source != Source::field) {
            if (!choice.retires())
                return glm::vec4(0);
            if (view.scratch)
                gpu.idle(); // The view gives its field back once this frame is submitted.
            return detail::pointOcclusion(settings.strength, unsigned(pointsBegin / 4), seen.size.width, seen.size.height);
        }
        const Layout size(seen.size.width, seen.size.height, choice.rays);
        if (!view.holds(size))
            reserve(gpu, index, size);
        work = {size, view.track, settings, seen.cut, seen.reset, seen.camera, seen.accumulate, choice.early};
        return work.constant();
    }
    [[nodiscard]] const Work& pending() const { return work; }
    [[nodiscard]] bool running() const { return work.step.run; }
    // The field is of this frame. Record before the camera.
    [[nodiscard]] bool current() const { return work.step.current; }
    // The field that the camera of this view reads, or null.
    [[nodiscard]] const Buffer* field(unsigned index) const {
        const auto& step = work.step;
        return step.apply || step.current ? &views.at(index).fields[step.cameraField()] : nullptr;
    }

    // After the depth of the view. `lens` comes from pending().
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned index, const Loans& in, const detail::OcclusionFrame& lens) {
        using Change = rhi::Change<Gpu>;
        using enum rhi::State;
        auto& view = views.at(index);
        const auto& step = work.step;
        const bool hardware = work.size.points && queryTables.ready() && !in.scene.empty();
        const auto* const field = &view.fields[step.write];
        const auto constants = gpu.write(*view.lens, std::as_bytes(std::span(&lens, 1)), false);
        const auto raw = gpu.source(view.raw), light = in.light.source;
        // The constants say whether there is a history. Without one no program reads it, nor the motion, which the camera
        // may not have drawn yet.
        const auto old = step.history ? gpu.source(view.fields[step.read]) : light;
        const auto& motion = step.history ? in.motion : in.depth;
        std::array<Bound, 9> seen{};
        seen[0] = constants, seen[1] = in.depth.source, seen[2] = raw, seen[3] = old, seen[4] = light, seen[5] = in.clouds;
        if (hardware)
            std::ranges::copy(in.scene, seen.begin() + 6);
        const std::array filtered{constants, in.depth.source, motion.source, raw, old, gpu.source(*field), light};
        const auto first = hardware ? queryTables.bind(gpu, index, step.write, query, {}, seen)
                                    : lookTables.bind(gpu, index, step.write, horizon, {}, std::span(seen).first(6));
        const auto later = filterTables.bind(gpu, index, step.write, filter, {}, filtered);

        const std::array<const Lent*, 3> list{&in.depth, &in.light, &in.motion};
        const auto loans = std::span(list).first(step.history ? 3 : 2);
        recorder.borrow(loans);
        recorder.begin("Ambient occlusion");
        const auto order = [&](rhi::State from, rhi::State to) {
            const std::array changes{Change{.buffer = &view.raw, .from = from, .to = to}, Change{.buffer = field, .from = from, .to = to}};
            recorder.order(changes);
        };
        order(none, write);
        work.record(horizon, traced, filter, hardware ? query : pointRays, smooth, pointFilter, tiled,
                    [&](const Kernel& program, glm::uvec3 groups, bool looks) {
                        if (!looks)
                            order(write, write);
                        const auto& tables = !looks ? filterTables : hardware ? queryTables : lookTables;
                        recorder.dispatch(program, tables.tables, looks ? first : later, {groups.x, groups.y, groups.z});
                    });
        order(write, read);
        recorder.end();
        recorder.give(loans);
        if (hardware)
            queryTables.release(index); // An edit can free the scene, so no table holds it.
    }

    // Once the graphics card has the frame. A frame that it never got leaves the history as it was.
    void submitted(unsigned index, const Choice& choice) {
        if (choice.retires())
            release(index);
        else
            work.submitted(views.at(index).track);
    }
    // Only while no submitted work can read the buffers of the view.
    void release(unsigned index) {
        if (!views.at(index).scratch)
            return;
        unbind(index);
        views[index] = {};
    }
    // Likewise, for the images that a view bound. Its field stays.
    void unbind(unsigned index) { lookTables.release(index), queryTables.release(index), filterTables.release(index); }
    void unbind() { lookTables.unbind(), queryTables.unbind(), filterTables.unbind(); } // The light buffer is another one now.

  private:
    struct View {
        Buffer raw;
        std::array<Buffer, 2> fields;
        std::optional<typename Gpu::Block> lens;
        rhi::Extent size{};
        std::uint64_t scratch = 0;
        detail::OcclusionTrack track{};
        [[nodiscard]] bool holds(const Layout& wanted) const { return size == wanted.view && scratch >= wanted.scratch; }
    };
    [[nodiscard]] std::span<const rhi::Slot> looks() const { return four ? lookSlots<true> : lookSlots<false>; }
    [[nodiscard]] std::span<const rhi::Slot> filters() const { return four ? filterSlots<true> : filterSlots<false>; }
    [[nodiscard]] Kernel look(Gpu& gpu, const std::string& file, std::size_t slots) const {
        return program(gpu, file + (four ? "4" : ""), "horizonPass", looks().first(slots));
    }
    [[nodiscard]] Kernel after(Gpu& gpu, const std::string& file, const char* entry, bool samples) const {
        return program(gpu, file + (samples ? "4" : ""), entry, filters());
    }
    [[nodiscard]] static Kernel program(Gpu& gpu, const std::string& file, const char* entry, std::span<const rhi::Slot> slots) {
        return gpu.kernel({file.c_str(), entry, "Ambient occlusion", slots, 0, rhi::Edge::clamp, rhi::Filter::nearest});
    }

    // Every allocation comes first, so that a refused one leaves the view as it was.
    void reserve(Gpu& gpu, unsigned index, const Layout& size) {
        auto& view = views[index];
        const bool resized = view.size != size.view;
        const auto make = [&](std::uint64_t bytes, const char* label) { return gpu.buffer({bytes, label}); };
        auto raw = make(size.scratch, "Ambient occlusion horizons");
        std::array<Buffer, 2> fields;
        if (resized)
            for (auto& field : fields)
                field = make(size.field, "Ambient occlusion field");
        if (!view.lens)
            view.lens = gpu.block({sizeof(detail::OcclusionFrame), "Ambient occlusion"});
        if (view.scratch) {
            gpu.idle();
            unbind(index);
        }
        view.raw = std::move(raw), view.scratch = size.scratch;
        if (resized)
            view.fields = std::move(fields), view.size = size.view, view.track = {};
    }

    Kernel horizon, traced, filter, pointRays, smooth, pointFilter, query;
    rhi::LiveTables<Gpu> lookTables, queryTables, filterTables;
    std::vector<View> views;
    Work work; // Of the view being recorded.
    std::string prefix;
    bool four = false, tiled = false;
};

} // namespace engine::gpu::passes::occlusion
