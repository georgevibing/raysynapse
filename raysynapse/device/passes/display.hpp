// SPDX-License-Identifier: MIT
#pragma once

#include "bloom.hpp"
#include "output.hpp"
#include "outside.hpp"
#include "temporal.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::gpu::passes::output {

// The image belongs to a view and the glow to its bloom. All views share the other two.
enum class Resource : unsigned { picture, histogram, states, glow, count };
enum class Program : unsigned { meter, adapt, display };

// See shaders/output.slang.
namespace bindings {
using enum rhi::BindingAccess;
inline constexpr rhi::Slot frame{.number = 0, .access = uniform, .block = true};
inline constexpr rhi::Slot scene{.number = 1, .access = sample, .texel = rhi::Texel::exact};
inline constexpr std::array meter{frame, scene, rhi::Slot{.number = 2, .access = storageReadWrite}};
inline constexpr std::array adapt{frame, rhi::Slot{.number = 2, .access = storageReadWrite},
                                  rhi::Slot{.number = 3, .access = storageReadWrite, .place = 1}};
inline constexpr std::array display{frame, scene, rhi::Slot{.number = 4, .access = storageRead, .place = 1},
                                    rhi::Slot{.number = 5, .access = sample, .place = 2},
                                    rhi::Slot{.number = 6, .access = sampler}};
// The largest table of these programs.
inline constexpr std::array most{frame, scene, display[3], adapt[1], adapt[2], display[4]};
template<Resource... resources>
inline constexpr std::array<Resource, sizeof...(resources)> list{resources...};
} // namespace bindings

// What a program binds after its constants, in slot order. The access of a slot gives the state of the resource.
struct Step {
    Program program;
    const char *file, *entry;
    std::span<const rhi::Slot> slots;
    std::span<const Resource> bound;
};
namespace bindings {
using enum Resource;
inline constexpr std::array displaySteps{
    Step{Program::meter, "output-meter", "meterScene", meter, list<picture, histogram>},
    Step{Program::adapt, "output-adapt", "adaptExposure", adapt, list<histogram, states>},
    Step{Program::display, "output-ps", "psOutput", display, list<picture, states, glow>},
};
} // namespace bindings
using bindings::displaySteps;
// Bloom reads the image and writes the glow between the last two steps. See Bloom.

// Inputs from the frame. The resolve before this pass reads the state of an automatic view, which `open` prepares.
[[nodiscard]] constexpr std::array<Outside, 2> outside(bool automatic, bool pyramid) {
    const auto first = automatic || pyramid ? graph::Stage::compute : graph::Stage::fragment;
    return {Outside{"Linear picture", sampled(first), sampled(graph::Stage::fragment)},
            Outside{"Shown picture", colour, colour, true}};
}

// Quality::outputPass: meters the resolved image of a view, adapts its exposure on the GPU, adds the bloom pyramid and maps
// the result to a window or a render target. See docs/exposure.md and docs/hdr-display.md.
template<rhi::EffectDevice Gpu>
class DisplayPass {
  public:
    using Source = typename Gpu::Source;
    static constexpr unsigned stateBytes = 256, readingBytes = 32; // State of one view, and the part that is read back.
    static constexpr unsigned readings = 8;                        // Readbacks of one view in flight.

    // `pixel` is the file of the display program. The other two can exceed the limits of a device.
    void create(Gpu& gpu, unsigned count, const char* pixel, bool pyramid, bool meters = true) {
        for (const auto& step : displaySteps)
            if (step.program == Program::display)
                screen = {.vertex = "output-vs", .pixel = pixel, .vertexEntry = "vsOutput", .pixelEntry = step.entry,
                          .label = "Output", .slots = step.slots, .target = rhi::Format::display,
                          .edge = rhi::Edge::mirror, .later = true, .needed = true};
            else if (meters)
                kernels[unsigned(step.program)] = gpu.kernel({step.file, step.entry, "Exposure", step.slots});
        shows[false] = gpu.screen(screen);
        if (pyramid)
            bloom.create(gpu, count);
        histogram = gpu.buffer({.bytes = detail::outputBins * 8, .label = "Exposure histogram", .zeroed = true});
        states = gpu.buffer({.bytes = std::uint64_t(count) * stateBytes, .label = "Exposure states", .zeroed = true});
        tables.create(gpu, count, unsigned(displaySteps.size()), bindings::most, 0);
        track = detail::OutputTrack(count);
        views.resize(count), frames.resize(count);
        measures = meters;
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    [[nodiscard]] bool canMeter() const { return measures; }
    // Call before an HDR window shows anything.
    void enableHdr(Gpu& gpu) {
        if (extended)
            return;
        screen.target = rhi::Format::rgba16f;
        shows[true] = gpu.screen(screen);
        extended = true;
    }

    // Call for every frame of a view, before the scene. Returns the gain that scene light is stored with. An automatic view
    // uses the reading of an earlier frame, and the backend waits for that frame where the API allows. An abandoned frame
    // changes nothing.
    float begin(Gpu& gpu, unsigned slot, float host, bool cut, bool automatic) {
        collect(gpu, slot);
        restarts = cut, opened = false;
        return exposure.begin(track, slot, host, cut, automatic);
    }
    // The newest available reading.
    [[nodiscard]] std::optional<ExposureReading> latest(Gpu& gpu, unsigned slot) {
        if (!ready())
            return std::nullopt;
        collect(gpu, slot);
        return track.latest(slot);
    }

    // Call before the frame records anything. An image of another size blocks until the GPU is idle where the API needs it.
    // `history` is a complete resolved image with depth in alpha. With two alternating images and two frames in flight, as
    // in WebGPU, no table has to be written again.
    void prepare(Gpu& gpu, unsigned slot, const Mapping& finish, detail::Constants& camera,
                 rhi::Extent size, float headroom, float white, const std::optional<Source>& history = {}) {
        if (finish.pyramid && !bloom.ready())
            throw std::logic_error("The bloom pyramid was not created");
        auto& view = views.at(slot);
        auto& shown = frames[slot];
        if (!history && !(view.picture && view.size == size)) {
            if (view.picture)
                gpu.idle();
            tables.release(slot);
            if (bloom.ready())
                bloom.release(gpu, slot);
            view.source = view.glow = {}, view.picture.reset(); // The old image is released first. If the allocation fails, the next call starts again.
            view.picture = gpu.image({.size = size, .format = rhi::Format::rgba16f, .label = "Linear display", .drawn = true});
            view.size = size;
        }
        if (!view.made) // Set after success only, so that a refused image is requested again.
            view.frame = gpu.block({.bytes = sizeof(detail::OutputFrame), .label = "Output and exposure"}), view.made = true;
        view.source = history ? *history : gpu.source(*view.picture);
        view.glow = finish.pyramid ? gpu.source(bloom.prepare(gpu, slot, size)) : view.source;
        shown = finish.frame(camera, exposure.pre, exposure.scale, restarts, slot, size, headroom, white, exposure.frames(),
                             history.has_value());
        if (finish.automatic) {
            // One for each frame in flight, all created at once, so that a short GPU delay does not allocate in a steady
            // view. Only longer delays need more.
            const auto free = [&](const auto& reading) { return gpu.free(reading); };
            while (view.readings.size() < Gpu::flights || (std::ranges::none_of(view.readings, free) && view.readings.size() < readings))
                view.readings.push_back(gpu.buffer({.bytes = readingBytes, .label = "Exposure reading", .returned = true}));
        } else
            shown.frame.x = 0; // Only the meter needs the frame number. Otherwise the constants of a steady view stay unchanged.
    }
    // The constants that `record` uses.
    [[nodiscard]] const detail::OutputFrame& settings(unsigned slot) const { return frames.at(slot); }
    // The target of the resolve, which has to leave the image in `read`.
    [[nodiscard]] const typename Gpu::Image& picture(unsigned slot) const { return *views.at(slot).picture; }
    // The view state that the resolve reads: eight floats.
    [[nodiscard]] Source state(const Gpu& gpu, unsigned slot) const {
        return gpu.part(gpu.source(states), std::uint64_t(slot) * stateBytes, readingBytes);
    }

    // Call after `prepare` and before the resolve.
    void open(typename Gpu::Recorder& recorder, unsigned slot) {
        opened = true;
        if (!cleared)
            recorder.zero(histogram), recorder.zero(states);
        if (meters(slot))
            order(recorder, rhi::State::read, rhi::State::read);
    }
    // Call after everything that is drawn below the bloom. `target` is the window or a render target.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, const typename Gpu::Target& target) {
        auto& view = views.at(slot);
        const auto& shown = frames[slot];
        if (!opened)
            throw std::logic_error("The display was not opened for this view");
        const auto constants = gpu.write(view.frame, std::as_bytes(std::span(&shown, 1)), false);
        const auto bind = [&](const Step& step, const typename Gpu::Kernel& kernel) {
            const std::array all{view.source, gpu.source(histogram), gpu.source(states), view.glow};
            static_assert(std::tuple_size_v<decltype(all)> == unsigned(Resource::count));
            std::array<Source, 1 + unsigned(Resource::count)> sources{};
            sources[0] = constants;
            std::ranges::transform(step.bound, sources.begin() + 1, [&](Resource one) { return all[unsigned(one)]; });
            return tables.bind(gpu, slot, unsigned(step.program), kernel, {}, std::span(sources).first(1 + step.bound.size()));
        };
        const auto& size = shown.view; // From its second value on.
        if (meters(slot)) {
            using enum rhi::State;
            const auto run = [&](Program program, rhi::Groups groups) {
                const auto& kernel = kernels[unsigned(program)];
                recorder.dispatch(kernel, tables.tables, bind(displaySteps[unsigned(program)], kernel), groups);
            };
            recorder.begin("Exposure");
            order(recorder, read, write);
            const auto groups = meter({size.y, size.z});
            run(Program::meter, {groups.width, groups.height});
            recorder.order(std::array{rhi::Change<Gpu>{.buffer = &histogram, .from = write, .to = write}});
            run(Program::adapt, {1, 1, 1}); // Clears the histogram for the next view.
            order(recorder, write, read);
            // No reading while all buffers are in flight.
            const auto free = std::ranges::find_if(view.readings, [&](const auto& reading) { return gpu.free(reading); });
            if (free != view.readings.end())
                recorder.copy(state(gpu, slot), *free, readingBytes);
            recorder.end();
        }
        if (size.w)
            bloom.record(gpu, recorder, slot, view.source);
        const auto& kernel = shows[shown.display.x > 0];
        const auto index = bind(displaySteps[unsigned(Program::display)], kernel);
        recorder.begin("Output");
        recorder.draw(kernel, tables.tables, index, target, {0, 0, size.y, size.z});
        recorder.end();
    }
    // Call after the frame was submitted, also if the view needed no display effect.
    void submitted() {
        exposure.submitted(track);
        cleared |= std::exchange(opened, false);
    }

    // Forgets the histories that a view showed, between two frames. Submitted work can still read them while their owner
    // keeps them alive.
    void unbind(unsigned slot) {
        views.at(slot).source = views[slot].glow = {};
        tables.release(slot);
        if (bloom.ready())
            bloom.unbind(slot);
    }
    // Removes a view. No submitted work may read its images.
    void forget(Gpu& gpu, unsigned slot) {
        views.at(slot) = {}, frames[slot] = {};
        tables.release(slot);
        if (bloom.ready())
            bloom.release(gpu, slot);
        track.forget(slot);
    }
    // Takes over the CPU state of a window from another pass. Its next frame is a cut.
    void follow(Gpu& gpu, DisplayPass& before) {
        before.collect(gpu, 0);
        track.views.front() = before.track.views.front();
    }

  private:
    struct View {
        std::optional<typename Gpu::Image> picture;
        rhi::Extent size{}; // Of `picture`.
        Source source{}, glow{};
        typename Gpu::Block frame;
        bool made = false; // The constant block exists.
        std::vector<typename Gpu::Buffer> readings;
    };
    [[nodiscard]] bool meters(unsigned slot) const { return frames.at(slot).exposure.y > 0; }
    void order(typename Gpu::Recorder& recorder, rhi::State from, rhi::State to) const {
        recorder.order(std::array{rhi::Change<Gpu>{.buffer = &histogram, .from = from, .to = to},
                                  rhi::Change<Gpu>{.buffer = &states, .from = from, .to = to}});
    }
    void collect(Gpu& gpu, unsigned slot) {
        std::array<float, readingBytes / sizeof(float)> values;
        for (auto& reading : views.at(slot).readings)
            if (gpu.take(reading, std::as_writable_bytes(std::span(values)), true))
                track.read(slot, detail::parseReading(values.data()));
    }

    std::array<typename Gpu::Kernel, 2> kernels; // The meter and the adaptation.
    std::array<typename Gpu::Kernel, 2> shows;   // For the display, and for HDR.
    rhi::ScreenDesc screen{};
    bool measures = false, extended = false;
    BloomPyramid<Gpu> bloom;
    typename Gpu::Buffer histogram, states;
    bool cleared = false; // A list with the initial clear was submitted.
    rhi::LiveTables<Gpu> tables;
    std::vector<View> views;
    std::vector<detail::OutputFrame> frames; // Constants of each view.
    detail::OutputTrack track{0};
    // Of the frame that is being recorded.
    temporal::ExposureFrame exposure;
    bool restarts = false, opened = false;
};

} // namespace raysynapse::gpu::passes::output
