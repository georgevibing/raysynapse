// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "outside.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// The last step of a camera without an upscaler: blends the scene with the temporal history, into the next history and the
// displayed image. mixed::resolve and output::resolve select it.
namespace raysynapse::gpu::passes::resolve {

// All of these belong to the view. `picture` is the history of the previous frame, or under a foreground that of this
// frame.
enum class Resource : unsigned { frame, scene, motion, picture, atmosphere, prior, next, exposure, count };
enum class Program : unsigned { resolve, foreground };
// Target of the first colour: the display, the linear image of the output pass, or none. The output pass can read the
// history directly, and WebGPU then writes only that.
enum class Into : unsigned { display, linear, history, count };

// Shared by the views of a pipeline.
struct Look {
    const char* light = "";  // File name prefix for the lighting model.
    unsigned samples = 1;    // Sample count of the scene.
    bool openSky = false;    // Uses separate files, which dither 8-bit output and bypass the history on a uniform sky.
    bool atmosphere = false; // Composites the sky behind the resolved scene.
    bool temporal = false;   // Keeps a finer history too.
};

// Condition under which a program reads it.
enum class When : unsigned { always, atmosphere, temporal, exposed };
[[nodiscard]] constexpr bool holds(When when, const Look& look, Into into) {
    return when == When::atmosphere ? look.atmosphere : when == When::temporal ? look.temporal : when != When::exposed || into != Into::display;
}
struct Read {
    Resource of;
    rhi::Slot slot;
    When when = When::always;
};
// See shaders/resolve.slang, temporal.slang and thin.slang.
namespace bindings {
using enum rhi::BindingAccess;
inline constexpr Read frame{Resource::frame, {.number = 0, .access = uniform, .block = true}},
    scene{Resource::scene, {.number = 1, .access = sample}}, motion{Resource::motion, {.number = 2, .access = sample, .place = 1}},
    picture{Resource::picture, {.number = 3, .access = sample, .place = 2}};
inline constexpr rhi::Slot smooth{.number = 4, .access = sampler};
inline constexpr std::array resolve{frame, scene, motion, picture,
    Read{Resource::atmosphere, {.number = 5, .access = sample, .place = 3}, When::atmosphere},
    Read{Resource::prior, {.number = 6, .access = storageRead, .place = 5}, When::temporal},
    Read{Resource::next, {.number = 7, .access = storageWrite, .place = 2}, When::temporal},
    Read{Resource::exposure, {.number = 8, .access = storageRead, .place = 4}, When::exposed}};
inline constexpr std::array foreground{frame, scene, motion, picture};
} // namespace bindings

struct Step {
    Program program;
    const char *entry, *label;
    std::span<const Read> reads;
};
// In the order of Program. Between the two the scene draws the foreground into the images that the first one has read.
inline constexpr std::array steps{
    Step{Program::resolve, "psResolve", "Temporal resolve", bindings::resolve},
    Step{Program::foreground, "psThin", "Depth-tested foreground", bindings::foreground},
};
[[nodiscard]] inline std::string file(Program program, const Look& look, Into into) {
    const bool exposed = into != Into::display, four = look.samples > 1;
    if (program == Program::foreground)
        return std::string(exposed ? "thin-linear-" : "thin-") + (four ? "4" : "1");
    return std::string(look.openSky && (look.temporal || !exposed) ? "open-sky-" : look.light) + (look.temporal ? "temporal-" : "") +
           (exposed ? "linear-" : "") + (four ? "resolve4-ps" : "resolve-ps");
}
[[nodiscard]] inline std::vector<rhi::Slot> slots(const Step& step, const Look& look, Into into) {
    std::vector<rhi::Slot> found;
    for (const auto& read : step.reads)
        if (holds(read.when, look, into)) {
            auto slot = read.slot;
            const bool camera = read.of == Resource::scene || read.of == Resource::motion;
            if (camera && look.samples > 1)
                slot.multisampled = true, slot.texel = rhi::Texel::exact;
            found.push_back(slot);
        }
    if (step.program == Program::resolve)
        found.push_back(bindings::smooth);
    return found;
}

// What the two steps take from the frame, in the order of Resource. Constants need no barrier. Entries that a view does not
// use, such as the finer history or the exposure, are empty.
inline constexpr graph::State constants{graph::Stage::fragment, graph::Access::uniformRead, graph::Layout::general},
    numbers{graph::Stage::fragment, graph::Access::storageRead, graph::Layout::general},
    stored{graph::Stage::fragment, graph::Access::storageWrite, graph::Layout::general};
inline constexpr std::array outside{
    Outside{"Camera constants", constants, constants},
    Outside{"Camera picture", sampled(graph::Stage::fragment), sampled(graph::Stage::fragment)},
    Outside{"Camera motion", sampled(graph::Stage::fragment), sampled(graph::Stage::fragment)},
    Outside{"Last picture", sampled(graph::Stage::fragment), sampled(graph::Stage::fragment)},
    Outside{"Atmosphere", sampled(graph::Stage::fragment), sampled(graph::Stage::fragment)},
    Outside{"Last detail", numbers, numbers},
    Outside{"Next detail", stored, stored, true},
    Outside{"Exposure state", numbers, numbers},
};
// The same for the colour targets: the history for the next frame, and the displayed or linear image. A foreground reads
// the first and draws over the second.
[[nodiscard]] constexpr std::array<Outside, 2> colours(bool foreground) {
    return {Outside{"Next picture", colour, foreground ? sampled(graph::Stage::fragment) : colour, true},
            Outside{"Shown or linear picture", colour, colour, true}};
}

template<rhi::EffectDevice Gpu>
class ResolvePass {
  public:
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    static constexpr unsigned histories = 2; // Used alternately.
    // Inputs from a view for one step. The last three only if Look and Into need them.
    struct Inputs {
        Source frame, scene, motion, picture;
        Source atmosphere{}, prior{}, exposure{};
    };

    // `linear`: the pipeline has an output pass. `alone`: that pass may read the history directly. `thin`: the pipeline
    // draws a foreground.
    void create(Gpu& gpu, unsigned count, const Look& settings, bool linear, bool thin, bool alone = false) {
        look = settings;
        look.light = ""; // The caller owns that string, and it is needed only for the file names below.
        for (const auto into : {Into::display, Into::linear, Into::history}) {
            if (into == Into::linear ? !linear : into == Into::history && !alone)
                continue;
            const auto make = [&](const Step& step) {
                const auto name = file(step.program, settings, into);
                const auto held = slots(step, look, into);
                const bool over = step.program == Program::foreground; // It is blended and discards what it does not cover.
                kernels[index(step.program, into)] = gpu.screen(
                    {.vertex = "resolve-vs", .pixel = name.c_str(), .vertexEntry = "vsResolve", .pixelEntry = step.entry,
                     .label = step.label, .slots = held,
                     .target = into == Into::display  ? rhi::Format::display
                               : into == Into::linear ? rhi::Format::rgba16f
                                                      : rhi::Format::none,
                     .later = true, .needed = true, .second = over ? rhi::Format::none : rhi::Format::rgba16f, .keeps = over});
            };
            make(steps[unsigned(Program::resolve)]);
            if (thin && into != Into::history)
                make(steps[unsigned(Program::foreground)]);
        }
        tables.create(gpu, count, unsigned(steps.size()) * histories * (linear ? 2 : 1),
                      slots(steps[unsigned(Program::resolve)], look, linear ? Into::linear : Into::display), 0);
        views = count;
    }
    [[nodiscard]] bool ready() const { return views != 0; }
    // Forgets what the view lent. Either no submitted work reads it, or its owner keeps it alive. Every frame in flight has
    // its own tables.
    void release(unsigned slot) { tables.release(slot); }

    // `turn`: index of the history that this frame writes through `target`, with the image. `next` receives its finer
    // history.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, unsigned turn, Into into, const Inputs& in,
                const Lent* next, const typename Gpu::Target& target, rhi::Extent size) {
        if (bool(next) != look.temporal)
            throw std::invalid_argument("A resolve needs a place for its detail exactly when it keeps some");
        const std::array loans{next};
        recorder.begin(steps[unsigned(Program::resolve)].label);
        if (next)
            recorder.borrow(loans);
        draw(gpu, recorder, Program::resolve, slot, turn, into, in, next, target, size);
        if (next)
            recorder.give(loans);
        recorder.end();
    }
    // Draws over the resolved image, after the scene drew the foreground into the camera images with a separate depth.
    void foreground(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, unsigned turn, Into into, const Inputs& in,
                    const typename Gpu::Target& target, rhi::Extent size) {
        recorder.begin(steps[unsigned(Program::foreground)].label);
        draw(gpu, recorder, Program::foreground, slot, turn, into, in, nullptr, target, size);
        recorder.end();
    }

  private:
    [[nodiscard]] static constexpr unsigned index(Program program, Into into) {
        return unsigned(program) * unsigned(Into::count) + unsigned(into);
    }
    void draw(Gpu& gpu, typename Gpu::Recorder& recorder, Program program, unsigned slot, unsigned turn, Into into, const Inputs& in,
              const Lent* next, const typename Gpu::Target& target, rhi::Extent size) {
        const auto& kernel = kernels[index(program, into)];
        if (slot >= views || turn >= histories || !size.width || !size.height || kernel.slots.empty())
            throw std::invalid_argument("This resolve was not created");
        const std::array<const Source*, unsigned(Resource::count)> all{
            &in.frame, &in.scene, &in.motion, &in.picture, &in.atmosphere, &in.prior, next ? &next->source : nullptr, &in.exposure};
        std::array<Source, unsigned(Resource::count)> sources;
        unsigned count = 0;
        for (const auto& read : steps[unsigned(program)].reads)
            if (holds(read.when, look, into))
                sources[count++] = *all[unsigned(read.of)];
        // A view can stop using the output pass from one frame to the next. Its programs then have other bindings.
        const auto step = (into == Into::display ? 0u : unsigned(steps.size())) + unsigned(program);
        const auto table = tables.bind(gpu, slot, step * histories + turn, kernel, {}, std::span(sources).first(count));
        recorder.draw(kernel, tables.tables, table, target, {0, 0, size.width, size.height});
    }
    Look look;
    unsigned views = 0;
    std::array<typename Gpu::Kernel, steps.size() * unsigned(Into::count)> kernels;
    rhi::LiveTables<Gpu> tables;
};

} // namespace raysynapse::gpu::passes::resolve
