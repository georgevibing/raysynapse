// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../upscaling/cloud-inputs.hpp"
#include "outside.hpp"
#include "upscale-bridge.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// What lies between the scene and an upscaler, whoever made that: the picture that it takes, the masks that tell it where not
// to trust its history, and the draw that finishes its result. Without a result the same draw is the spatial filter.
// bridge::Masks orders the steps around the blended surfaces of the scene.
namespace engine::gpu::passes::upscale {
using bridge::Constants, bridge::Extent;

// The images that belong to the view. Its adapter makes them, counts them and lets go of them together with the upscaler, and
// lends them to the steps below and to that upscaler. The second one is there for a view that compares pictures.
enum class Picture : unsigned { composed, before, result, mask, count };
struct Image {
    const char* label;
    rhi::Format format;
    bool shown;         // As large as what the view shows, as the images of its camera are. Otherwise as what that draws of them.
    bool stored, drawn; // How it is filled.
};
inline constexpr std::array images{
    Image{"Upscale composed color", rhi::Format::rgba16f, false, true, false},
    Image{"Upscale composite snapshot", rhi::Format::rgba16f, false, true, true},
    Image{"Upscale sharp result", rhi::Format::rgba16f, true, true, true}, // Sharp light, and the depth of the surface in alpha.
    Image{"Upscale reactive/transparency mask", rhi::Format::rg8, true, false, true}, // The scene draws into it too.
};
static_assert(images.size() == unsigned(Picture::count));

// What the steps use. `before` holds one thing after the other: the reflected light of the last frame, its clouds as this
// frame lights them, and the scene without what is blended over it. The clouds follow, as upscaling::CloudInputs names them.
// Only the upscaler itself reads the depth.
enum class Resource : unsigned {
    frame, colour, motion, reflected, before, composed, result, exposure, sky, drift, high, air, fibres, cells, wide, optics, mask, shown, depth, count
};
enum class Program : unsigned { reflections, drift, clouds, snapshot, composite, coverage, remember, compose, display, linear, count };

struct Read {
    Resource of;
    rhi::Slot slot;
};
// See shaders/upscaling.
namespace bindings {
using enum rhi::BindingAccess;
inline constexpr Read frame{Resource::frame, {.number = 0, .access = uniform, .block = true}},
    colour{Resource::colour, {.number = 1, .access = sample, .texel = rhi::Texel::exact}},
    reflected{Resource::reflected, colour.slot},
    motion{Resource::motion, {.number = 2, .access = sample, .place = 1, .texel = rhi::Texel::exact}},
    before{Resource::before, {.number = 3, .access = sample, .place = 2, .texel = rhi::Texel::exact}},
    result{Resource::result, before.slot},
    exposure{Resource::exposure, {.number = 5, .access = storageRead, .place = 4}},
    sky{Resource::sky, frame.slot}, drift{Resource::drift, {.number = 1, .access = uniform, .place = 1, .block = true}};
[[nodiscard]] constexpr Read stores(Resource of, unsigned number) {
    return {of, {.number = number, .access = store, .format = rhi::Format::rgba16f}};
}
[[nodiscard]] constexpr Read cloud(Resource of, unsigned place) { return {of, {.number = 5 + place, .access = sample, .place = place}}; }
inline constexpr std::array reflections{frame, reflected, motion, before}, composite{frame, colour, motion, before},
    snapshot{frame, colour, motion, stores(Resource::before, 3)}, compose{frame, colour, motion, stores(Resource::composed, 3)},
    display{frame, colour, motion, result};
inline constexpr std::array linear{frame, colour, motion, result, exposure};
inline constexpr std::array coverage{frame}, remember{reflected}; // The first one needs nothing, but a table is never empty.
inline constexpr std::array earlier{sky, drift, cloud(Resource::air, 0), cloud(Resource::fibres, 1), cloud(Resource::cells, 2),
                                    cloud(Resource::wide, 3), cloud(Resource::optics, 4), stores(Resource::before, 10)};
inline constexpr std::array clouds{sky, drift, cloud(Resource::high, 0), cloud(Resource::before, 1),
                                   Read{Resource::motion, {.number = 7, .access = sample, .place = 2, .texel = rhi::Texel::exact}}};
inline constexpr rhi::Slot smooth{.number = 2, .access = sampler}, wrap{.number = 4, .access = sampler, .place = 1, .repeats = true};
inline constexpr std::array sizes{rhi::Slot{.number = 4, .access = uniform, .place = 1}}; // bridge::Constants.
inline constexpr std::array filters{smooth, wrap};
} // namespace bindings

struct Step {
    Program program;
    const char *file, *entry, *label;
    std::span<const Read> reads;
    std::span<const rhi::Slot> others{}; // Constants and samplers.
    Resource into = Resource::count;     // What it draws into. One that stores says so in its reads.
    rhi::Format target = rhi::Format::none;
    rhi::Blend blend = rhi::Blend::none;
};
inline constexpr const char *vertexFile = "upscale-bridge-vs", *vertexEntry = "vsBridge";
// In the order of a frame, which is that of Program. The scene blends its surfaces after the snapshot, and the upscaler comes
// after `compose`.
inline constexpr std::array steps{
    Step{Program::reflections, "upscale-reflection-mask", "reflectionMask", "Upscale reflection masks", bindings::reflections, bindings::sizes,
         Resource::mask, rhi::Format::rg8, rhi::Blend::most},
    Step{Program::drift, "upscale-cloud-picture", "previousClouds", "Upscale preceding cloud drift", bindings::earlier, bindings::filters},
    Step{Program::clouds, "upscale-cloud-mask", "cloudMask", "Upscale cloud masks", bindings::clouds, std::span(bindings::filters).first(1),
         Resource::mask, rhi::Format::rg8, rhi::Blend::most},
    Step{Program::snapshot, "upscale-snapshot", "snapshot", "Upscale composite snapshot", bindings::snapshot, bindings::sizes},
    Step{Program::composite, "upscale-composite", "composite", "Upscale composite masks", bindings::composite, bindings::sizes, Resource::mask,
         rhi::Format::rg8, rhi::Blend::most},
    Step{Program::coverage, "upscale-reactive", "reactive", "Upscale compositor coverage", bindings::coverage, {}, Resource::mask,
         rhi::Format::rg8, rhi::Blend::most},
    // The depth in alpha belongs to the snapshot and stays.
    Step{Program::remember, "upscale-reflection-snapshot", "reflectionSnapshot", "Upscale reflection snapshot", bindings::remember, {},
         Resource::before, rhi::Format::rgba16f, rhi::Blend::light},
    Step{Program::compose, "upscale-compose", "main", "Upscale compose", bindings::compose, bindings::sizes},
    Step{Program::display, "upscale-finish-ps", "psDisplay", "Upscale spatial finish", bindings::display, bindings::sizes, Resource::shown,
         rhi::Format::display},
    Step{Program::linear, "upscale-finish-linear-ps", "psLinear", "Upscale spatial finish", bindings::linear, bindings::sizes, Resource::shown,
         rhi::Format::rgba16f},
};
static_assert(steps.size() == unsigned(Program::count));
[[nodiscard]] constexpr const Step& step(Program program) { return steps[unsigned(program)]; }

// Which programs go together. The spatial filter takes the finish alone. Vulkan marks gas while the scene draws, without the
// program for the coverage.
inline constexpr std::array finishes{Program::display, Program::linear};
inline constexpr std::array masks{Program::reflections, Program::snapshot, Program::composite, Program::remember, Program::compose};
inline constexpr std::array gas{Program::coverage};
inline constexpr std::array clouds{Program::drift, Program::clouds}; // Only for an open sky.

// How a step uses what it reads, in the words of the graph. An adapter lends each of them so.
[[nodiscard]] constexpr graph::State state(const Step& step, const Read& read) {
    using enum rhi::BindingAccess;
    const auto stage = step.target == rhi::Format::none ? graph::Stage::compute : graph::Stage::fragment;
    const auto access = read.slot.access;
    return access == sample ? sampled(stage)
                            : graph::State{stage, access == store         ? graph::Access::storageWrite
                                                  : access == storageRead ? graph::Access::storageRead
                                                                          : graph::Access::uniformRead, graph::Layout::general};
}

// What the steps take from the frame on each side of the blended surfaces, and around the upscaler, which has its own list. A
// view without reflections or clouds uses less of it.
struct Use {
    Resource of;
    Outside outside;
};
inline constexpr graph::State seen = sampled(graph::Stage::fragment), measured = sampled(graph::Stage::compute),
                              written{graph::Stage::compute, graph::Access::storageWrite, graph::Layout::general};
inline constexpr std::array beforeBlends{
    Use{Resource::motion, {"Camera motion", seen, measured}},      Use{Resource::colour, {"Camera picture", measured, measured}},
    Use{Resource::reflected, {"Reflected light", seen, seen}},     Use{Resource::high, {"High clouds", seen, seen}},
    Use{Resource::before, {"Kept picture", seen, written, true}}, Use{Resource::mask, {"Upscaling masks", colour, colour, true}}};
inline constexpr std::array afterBlends{
    Use{Resource::motion, {"Camera motion", seen, seen}},         Use{Resource::colour, {"Camera picture", seen, seen}},
    Use{Resource::reflected, {"Reflected light", seen, seen}},    Use{Resource::before, {"Kept picture", seen, colour, true}},
    Use{Resource::mask, {"Upscaling masks", colour, colour, true}}};
inline constexpr std::array aroundUpscaler{
    Use{Resource::motion, {"Camera motion", measured, seen}},     Use{Resource::colour, {"Camera picture", measured, seen}},
    Use{Resource::composed, {"Composed picture", written, written, true}}, Use{Resource::result, {"Sharp picture", seen, seen}},
    Use{Resource::shown, {"Shown or linear picture", colour, colour, true}}};

// What all views of a pipeline have in common.
template<rhi::EffectDevice Gpu>
class Programs {
  public:
    // With `later` a browser compiles them behind the programs of the first picture. `state` says when they are there.
    void add(Gpu& gpu, std::span<const Program> some, bool later = false) {
        for (const auto program : some) {
            const auto& of = step(program);
            std::vector<rhi::Slot> slots;
            for (const auto& read : of.reads)
                slots.push_back(read.slot);
            slots.insert(slots.end(), of.others.begin(), of.others.end());
            const unsigned bytes = of.others.data() == bindings::sizes.data() ? sizeof(Constants) : 0;
            kernels[unsigned(program)] =
                of.target == rhi::Format::none
                    ? gpu.kernel({.file = of.file, .entry = of.entry, .label = of.label, .slots = slots, .constantBytes = bytes, .later = later, .behind = later})
                    : gpu.screen({.vertex = vertexFile, .pixel = of.file, .vertexEntry = vertexEntry, .pixelEntry = of.entry, .label = of.label,
                                  .slots = slots, .target = of.target, .blend = of.blend, .constantBytes = bytes, .later = later, .behind = later});
        }
    }
    [[nodiscard]] bool has(Program program) const { return !kernels[unsigned(program)].slots.empty(); }
    [[nodiscard]] const typename Gpu::Kernel& operator[](Program program) const {
        if (!has(program))
            throw std::logic_error("This program of the upscaling was not created");
        return kernels[unsigned(program)];
    }
    // Of all that were added.
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu) const {
        auto last = rhi::Compiled::ready;
        for (const auto& kernel : kernels)
            if (!kernel.slots.empty())
                last = (std::max)(last, gpu.state(kernel));
        return last;
    }
    [[nodiscard]] std::string fault(const Gpu& gpu) const {
        for (const auto& kernel : kernels)
            if (!kernel.slots.empty() && gpu.state(kernel) == rhi::Compiled::refused)
                return gpu.fault(kernel);
        return {};
    }

  private:
    std::array<typename Gpu::Kernel, steps.size()> kernels;
};

// The steps of one view, with their tables and the clouds that its last frame drew. Each one asks its adapter for what it
// uses: `lend(resource, state)` returns a Lent for a Resource and how the step uses it, in the words of the graph. What a step
// draws into is a target that rests as such, except the kept picture, which `lend` has to hand over as well.
template<rhi::EffectDevice Gpu>
class View {
  public:
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Target = typename Gpu::Target;
    using Recorder = typename Gpu::Recorder;
    using CloudInputs = upscaling::CloudInputs<Source, Source>;

    View(Gpu& owner, const Programs<Gpu>& shared) : gpu(owner), programs(shared) {}
    // Its tables, and for a view that compares pictures those for the clouds of an open sky.
    void create(bool compares) {
        using namespace bindings;
        if (!tables.ready()) {
            constexpr std::array most{frame.slot, colour.slot, motion.slot, before.slot, stores(Resource::before, 6).slot, exposure.slot, sizes[0]};
            tables.create(gpu, 1, unsigned(steps.size()), most, sizeof(Constants));
        }
        if (compares && !skies.ready()) {
            std::vector<rhi::Slot> most(filters.begin(), filters.end());
            for (const auto& read : earlier)
                most.push_back(read.slot);
            skies.create(gpu, 1, unsigned(upscale::clouds.size()), most, 0);
        }
        if (compares && !placed) {
            constants = gpu.block({.bytes = sizeof(upscaling::CloudConstants), .label = "Upscale cloud constants"});
            placed = true;
        }
    }
    [[nodiscard]] bool ready() const { return tables.ready(); }
    // Lets go of what the adapter lent, which keeps it until no frame reads it. The clouds start again. The tables stay.
    void release() {
        tables.release(0), skies.release(0);
        if (std::exchange(placed, false))
            gpu.retire(std::move(constants));
        inputs = {}, cut();
    }

    // Before the blended surfaces: adds to the mask where reflected light has changed since the last frame, or the clouds.
    void reflections(Recorder& recorder, const auto& lend, const Target& mask, const Constants& area) {
        draw(recorder, Program::reflections, lend, mask, area.render, &area);
    }
    // After the sky of this frame, which keeps its images until it plans the next one. A view that compares nothing has no
    // place for the clouds of the last frame, so it can only take a sky without high ones.
    [[nodiscard]] bool take(const CloudInputs& of, bool compares) {
        inputs = {}, recorded = false;
        if (!of.active)
            return true;
        if (!compares || !placed || !of.high || of.sky == Source{} || std::ranges::contains(of.images, Source{}))
            return false;
        inputs = of;
        return true;
    }
    // Says whether it recorded anything. `cut` compares with nothing.
    bool drift(Recorder& recorder, const auto& lend, const Target& mask, const Constants& area, bool cut) {
        recorded = true;
        pending = inputs.active ? *inputs.high : detail::HighFrame{};
        if (!inputs.active)
            return false;
        // This frame's light on the clouds of the last one, so only what moved differs.
        const auto values = upscaling::cloudConstants(pending, last, inputs.used, valid && !cut);
        if (!values.mode.x)
            return false;
        drawn = gpu.write(constants, std::as_bytes(std::span(&values, 1)), false);
        const auto skyward = [&](Resource one, graph::State use) {
            if (one != Resource::sky && (one < Resource::high || one > Resource::optics))
                return lend(one, use);
            Lent resting{};
            resting.source = one == Resource::sky ? inputs.sky : inputs.images[unsigned(one) - unsigned(Resource::high)];
            return resting;
        };
        store(recorder, Program::drift, skyward, {unsigned(inputs.used.x), unsigned(inputs.used.y)}, nullptr);
        draw(recorder, Program::clouds, skyward, mask, area.render, nullptr);
        return true;
    }
    void snapshot(Recorder& recorder, const auto& lend, const Constants& area) { store(recorder, Program::snapshot, lend, area.render, &area); }

    // After them: marks what they changed, and all that gas can reach. Then the reflected light of this frame takes the place
    // of the kept picture.
    void composite(Recorder& recorder, const auto& lend, const Target& mask, const Constants& area) {
        draw(recorder, Program::composite, lend, mask, area.render, &area);
    }
    void coverage(Recorder& recorder, const auto& lend, const Target& mask, const Constants& area, const detail::VolumeFrame& smoke) {
        parts.clear();
        bridge::reactive(smoke, {area.render.width, area.render.height}, bridge::Coverage::draw,
                         [&](const auto& part) { parts.push_back({part[0], part[1], part[2], part[3]}); });
        if (parts.empty())
            return;
        run(recorder, Program::coverage, lend, nullptr, [&](const auto& kernel, const auto& table, unsigned index) {
            recorder.open(mask, rhi::Extent{area.render.width, area.render.height});
            for (const auto& part : parts)
                recorder.draw(kernel, table, index, rhi::Vertices{}, part);
            recorder.close(mask);
        });
    }
    void remember(Recorder& recorder, const auto& lend, const Target& before, const Constants& area) {
        draw(recorder, Program::remember, lend, before, area.render, nullptr);
    }

    // What the upscaler takes, and what the view shows. `linear` leaves the display to the output pass.
    void compose(Recorder& recorder, const auto& lend, const Constants& area) { store(recorder, Program::compose, lend, area.render, &area); }
    void finish(Recorder& recorder, const auto& lend, const Target& target, const Constants& area, bool linear) {
        draw(recorder, linear ? Program::linear : Program::display, lend, target, area.output, &area);
    }

    // The clouds of this frame are those that the next one compares with, once the graphics card has it.
    void submitted() {
        if (std::exchange(recorded, false))
            last = pending, valid = true;
    }
    void discarded() { recorded = false; }
    void cut() { valid = recorded = false; }

  private:
    void draw(Recorder& recorder, Program program, const auto& lend, const Target& target, Extent reach, const Constants* area) {
        run(recorder, program, lend, area, [&](const auto& kernel, const auto& table, unsigned index) {
            recorder.draw(kernel, table, index, target, {0, 0, reach.width, reach.height});
        });
    }
    void store(Recorder& recorder, Program program, const auto& lend, Extent reach, const Constants* area) {
        run(recorder, program, lend, area, [&](const auto& kernel, const auto& table, unsigned index) {
            const auto grid = bridge::groups(reach);
            recorder.dispatch(kernel, table, index, {grid.width, grid.height});
        });
    }
    void run(Recorder& recorder, Program program, const auto& lend, const Constants* area, auto&& work) {
        constexpr std::size_t most = bindings::earlier.size();
        const auto& of = step(program);
        const auto& kernel = programs[program];
        std::array<Lent, most> loans{};
        std::array<const Lent*, most> lent;
        std::array<Source, most> sources;
        std::size_t count = 0, bound = 0;
        const auto borrow = [&](Resource one, graph::State use) {
            loans[count] = lend(one, use);
            lent[count] = &loans[count];
            return loans[count++].source;
        };
        for (const auto& read : of.reads)
            sources[bound++] = read.of == Resource::drift                       ? drawn
                               : read.of == Resource::result && !area->fromFsr ? sources[1] // The spatial filter reads the picture.
                                                                               : borrow(read.of, state(of, read));
        static_assert(bindings::display[1].of == Resource::colour && bindings::linear[1].of == Resource::colour);
        if (of.into == Resource::before)
            borrow(of.into, colour);
        const bool open = std::ranges::contains(upscale::clouds, program);
        auto& from = open ? skies : tables;
        const auto index = from.bind(gpu, 0, open ? unsigned(program == Program::clouds) : unsigned(program), kernel,
                                     area ? std::as_bytes(std::span(area, 1)) : std::span<const std::byte>{}, std::span(sources).first(bound));
        recorder.begin(of.label);
        recorder.borrow(std::span(lent).first(count));
        work(kernel, from.tables, index);
        recorder.give(std::span(lent).first(count));
        recorder.end();
    }
    Gpu& gpu;
    const Programs<Gpu>& programs;
    rhi::LiveTables<Gpu> tables, skies;
    typename Gpu::Block constants{};
    Source drawn{};               // Where the constants of this frame are.
    std::vector<rhi::Area> parts; // Of the gas in this frame. Its memory stays.
    CloudInputs inputs{};
    detail::HighFrame last{}, pending{};
    bool placed = false; // The constants have their memory.
    bool valid = false, recorded = false;
};

} // namespace engine::gpu::passes::upscale
