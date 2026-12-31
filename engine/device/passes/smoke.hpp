// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "smoke-layer.hpp"
#include "volume.hpp"
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace engine::gpu::passes::volume {

namespace slots {
using enum rhi::BindingAccess;
[[nodiscard]] constexpr rhi::Slot out(unsigned number, unsigned place = 0, rhi::Format format = rhi::Format::rgba16f) {
    return {.number = number, .access = store, .place = place, .format = format, .shape = rhi::Shape::volume};
}
inline constexpr std::array voxels{domain, rhi::Slot{1, sample}, rhi::Slot{.number = 2, .access = sampler, .place = 1, .repeats = true},
                                   out(3, 0, rhi::Format::rg16fStored)};
inline constexpr std::array advect{domain, cells(1, 0), cells(2, 1), cells(3, 2), rhi::Slot{4, sampler}, out(5), out(6, 1)};
inline constexpr std::array diverge{domain, cells(1, 0), cells(2, 1), cells(3, 2, rhi::Texel::exact), out(4, 0, rhi::Format::rg32f)};
inline constexpr std::array pressure{domain, cells(1, 0, rhi::Texel::exact), out(2, 0, rhi::Format::rg32f)};
inline constexpr std::array project{domain, cells(1, 0, rhi::Texel::exact), cells(2, 1), out(3)};
inline constexpr std::array fly{domain, cells(1, 0), cells(2, 1), cells(3, 2), rhi::Slot{4, sampler}, rhi::Slot{5, storageReadWrite, 2}};
inline constexpr std::array measure{view, cells(14, 10), rhi::Slot{15, sampler, 3}, rhi::Slot{16, storageReadWrite}};
inline constexpr std::array settle{view, rhi::Slot{14, storageReadWrite}, rhi::Slot{15, storageWrite, 1}};
inline constexpr std::array follow{view, rhi::Slot{14, storageRead, 10}, rhi::Slot{15, storageReadWrite}};
// What one table of the steps has at most.
inline constexpr std::array step{domain, cells(1, 0), cells(2, 1), cells(3, 2), rhi::Slot{4, sampler}, out(5), out(6, 1),
                                 rhi::Slot{14, storageReadWrite}, rhi::Slot{15, storageReadWrite, 1}};
// The last three only with shadow pages.
inline constexpr std::array light{
    domain, // The camera of the scene.
    rhi::Slot{.number = 3, .access = sample, .place = 4, .texel = rhi::Texel::exact},
    rhi::Slot{.number = 5, .access = storageRead, .space = 1},
    view, cells(14, 10), rhi::Slot{15, sampler, 3}, rhi::Slot{16, storageRead, 11}, out(17), out(18, 1),
    rhi::Slot{19, storageRead, 12}, // For the shadow of clouds.
    rhi::Slot{.number = 7, .access = storageRead, .place = 2, .space = 1},
    rhi::Slot{.number = 8, .access = sample, .place = 3, .texel = rhi::Texel::depth, .shape = rhi::Shape::layers, .space = 1},
    rhi::Slot{.number = 9, .access = sampler, .place = 1, .compare = true}};
} // namespace slots

struct Program {
    const char *file, *entry, *label;
    std::span<const rhi::Slot> slots;
};
// In the order of Pass. See shaders/volume-step.slang and shaders/volume-light.slang.
inline constexpr std::array<Program, 9> programs{{
    {"volume-voxels", "voxelMain", "Solids in gas", slots::voxels},
    {"volume-advect", "advectMain", "Flow of gas", slots::advect},
    {"volume-diverge", "divergeMain", "Divergence of gas", slots::diverge},
    {"volume-pressure", "pressureMain", "Pressure of gas", slots::pressure},
    {"volume-project", "projectMain", "Projection of gas", slots::project},
    {"volume-sparks", "sparkMain", "Sparks", slots::fly},
    {"volume-measure", "measureMain", "Light of flames", slots::measure},
    {"volume-settle", "settleMain", "Sums of flames", slots::settle},
    {"volume-follow", "followMain", "Lamps of flames", slots::follow},
}};

// Live fire and smoke with Quality::volumes only: the cells of all volumes, their steps, the light on them and their way over
// the scene. All views see the same gas, and each lights it again. See docs/volumes.md.
template<rhi::EffectDevice Gpu>
class SmokePass {
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Image = typename Gpu::Image;
    using Buffer = typename Gpu::Buffer;
    using Recorder = typename Gpu::Recorder;
    using Change = rhi::Change<Gpu>;
    using State = rhi::State;

  public:
    using Scene = typename SmokeLayer<Gpu>::Scene;
    // Lent by the view. The pages only when it has them.
    struct Loans {
        Source frame; // The constants of the camera.
        Lent lights, normals;
        Lent lamps; // The lights again, for programs that write them.
        Source pageTable;
        Lent pageDepth;
        std::optional<Source> clouds; // What they leave of the sun.
        std::optional<Source> around; // The light from everywhere in 12 bytes, where only the graphics card knows it.
    };

    // `prefix` names the programs that know the clouds of the open sky and weather, or is empty.
    void create(Gpu& gpu, unsigned views, unsigned count, const std::string& prefix, bool pages, unsigned samples) {
        for (std::size_t i = 0; i < programs.size(); ++i)
            kernels[i] = gpu.kernel({programs[i].file, programs[i].entry, programs[i].label, programs[i].slots});
        const auto lit = std::span(slots::light).first(slots::light.size() - (pages ? 0 : 3));
        light = gpu.kernel({(prefix + (pages ? "volume-light-pages" : "volume-light")).c_str(), "lightMain", "Light on smoke", lit});
        stepTables = gpu.tables({count * EACH, slots::step});
        followTables.create(gpu, views * count, 1, slots::follow, 0);
        lightTables.create(gpu, views * count, 2, lit, 0);
        volumes.resize(count);
        viewSlots = views, paged = pages, solidBytes = gpu.texelBytes(rhi::Format::rg16fStored, 1);
        scratch.resize(count * STRIDE + NOTHING);
        changes.reserve(5 * count);
        constants = gpu.buffer({.bytes = scratch.size(), .label = "Volume constants", .corners = true, .constants = true});
        const std::array zeros{rhi::Piece<Gpu>{.bytes = scratch}};
        gpu.load(constants, zeros, "Volume constants");
        constexpr std::array white{std::byte(255)};
        const std::array<std::span<const std::byte>, 1> texels{white};
        plain = gpu.picture({.size = {1, 1}, .format = rhi::Format::r8, .label = "Vents of a solid", .stored = false}, texels);
        layer.create(gpu, views, count, prefix, samples);
    }
    [[nodiscard]] bool ready() const { return !volumes.empty(); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t sum = layer.bytes();
        for (const auto& s : volumes)
            if (s.held) // The distance to the solids and how strongly their skin burns take fewer bytes on some APIs.
                sum += detail::volumeBytes(s.cells) - std::uint64_t(s.cells.x) * s.cells.y * s.cells.z * (8 - solidBytes);
        return sum;
    }

    // Makes what the jobs need in a view of this size, before the frame records anything of them. False without memory for it:
    // then nothing is kept, and the plan has to shrink. Waits for the graphics card when it replaces something. A browser
    // answers some time after it was asked. Until then the frame goes on without that volume, for a use of what is refused
    // would be an error.
    [[nodiscard]] bool reserve(Gpu& gpu, detail::VolumeFrame& frame, detail::VolumePlan& plan, std::size_t lamps, glm::uvec2 size) {
        schedule.prepare(frame, volumes.size(), lamps);
        const auto refused = [](const auto& asked) { return asked && asked->state() == rhi::Fit::no; };
        auto fit = std::ranges::any_of(volumes, [&](const Volume& s) { return refused(s.held) || refused(s.next); }) ? rhi::Fit::no : rhi::Fit::yes;
        std::uint32_t late = 0;
        for (std::size_t j = 0; fit != rhi::Fit::no && j < frame.jobs.size(); ++j) {
            const auto& job = frame.jobs[j];
            fit = room(gpu, job);
            if (fit == rhi::Fit::yes) {
                fit = paint(gpu, job, plan);
                if (const auto& gas = volumes[job.slot].gas; fit == rhi::Fit::later && !gas.fresh && gas.painted == gas.painting)
                    continue; // The solids go on with the picture that they have.
            }
            if (fit == rhi::Fit::later)
                late |= 1u << job.slot;
        }
        if (fit != rhi::Fit::no) {
            fit = layer.reserve(gpu, frame, plan, size);
            for (const auto& job : frame.jobs)
                late |= unsigned(fit == rhi::Fit::later && job.visible) << job.slot;
        }
        if (fit == rhi::Fit::no) {
            clear(gpu);
            return false;
        }
        if (late) {
            plan.wait(frame, late);
            schedule.prepare(frame, volumes.size(), lamps);
        }
        layer.open(frame, size, [&](unsigned slot) { return volumes[slot].gas.now; });
        return true;
    }
    // Gives all cells and images back.
    void clear(Gpu& gpu) {
        gpu.idle();
        layer.clear();
        for (unsigned slot = 0; slot < volumes.size(); ++slot)
            drop(slot);
    }
    // Whether step() has more to do than to write the constants of this view.
    [[nodiscard]] bool advances() const { return !schedule.simulation().empty(); }

    // The steps of the gas and the lamps that follow it. After the lights are uploaded and before anything reads them.
    void step(Gpu& gpu, Recorder& recorder, unsigned view, const detail::VolumeFrame& frame, detail::VolumePlan& plan, const Loans& loans,
              Pending& pending) {
        for (const auto& job : frame.jobs) {
            auto& s = volumes[job.slot];
            if (s.gas.fresh) {
                for (const auto i : {FLOW, GAS, PRESSURE}) // The others are written before anything reads them.
                    recorder.zero(s.image(i));
                recorder.zero(s.buffer(SUMS)), recorder.zero(s.buffer(SPARKS));
            }
            if (s.gas.painted != s.gas.painting && s.pattern) {
                const auto size = plan.patternSize(job.slot);
                const std::array strokes{rhi::Stroke{.where = {0, 0, size.x, size.y}, .texels = std::as_bytes(std::span(plan.pattern(job.slot))), .texel = 1}};
                recorder.zero(s.pattern->images[0]);
                recorder.load(gpu, s.pattern->images[0], strokes);
            }
        }
        pending.encoded(plan, frame, [&](unsigned slot) -> Gas& { return volumes[slot].gas; });
        const auto work = schedule.simulation();
        if (work.empty() && !frame.any()) // Out of sight, or in a view without smoke, while time stands still.
            return;
        upload(gpu, recorder, frame, loans);
        if (work.empty())
            return;
        recorder.begin("Fire and smoke");
        changes.clear();
        for (std::size_t i = 0; i < work.size(); ++i) {
            const auto& batch = work[i];
            // Sparks and the light of the flames have nothing in common, so both wait at once.
            if (!i || work[i - 1].pass != Pass::fly) {
                opens(batch, frame);
                if (batch.pass == Pass::fly)
                    opens(work[i + 1], frame);
                order(recorder);
            }
            if (batch.pass == Pass::follow) {
                follow(gpu, recorder, view, frame, batch, loans.lamps);
                continue;
            }
            batch.each(frame, [&](unsigned, const auto& job) {
                const auto n = batch.groups(job);
                recorder.dispatch(kernels[unsigned(batch.pass)], stepTables, job.slot * EACH + table(batch, job), {n.x, n.y, n.z});
            });
            written(batch, frame, [&](auto what, State) {
                if (batch.pass != Pass::measure) // The next step writes on in the sums.
                    change(what, State::write, State::read);
            });
        }
        order(recorder);
        recorder.end();
    }

    // Light on the smoke that is in sight. After the shadows and before the scene.
    void shine(Gpu& gpu, Recorder& recorder, unsigned view, const detail::VolumeFrame& frame, const Loans& loans) {
        if (!frame.any())
            return;
        const std::array<const Lent*, 3> list{&loans.lights, &loans.normals, &loans.pageDepth};
        const auto lends = std::span(list).first(paged ? 3 : 2);
        const auto lit = [&](State from, State to) {
            schedule.lighting().each(frame, [&](unsigned, const auto& job) {
                for (const auto i : {LIGHT, LIGHT + 1})
                    change(&volumes[job.slot].image(i), from, to);
            });
            order(recorder);
        };
        recorder.begin("Light on smoke");
        recorder.borrow(lends);
        lit(State::none, State::write);
        schedule.lighting().each(frame, [&](unsigned, const auto& job) {
            const auto& s = volumes[job.slot];
            const auto now = latest(job, s.gas.now);
            const std::array sources{loans.frame, loans.normals.source, loans.lights.source, viewOf(gpu, job.slot), gpu.source(s.image(GAS + now)),
                                     gpu.source(s.buffer(FLAMES)), gpu.source(s.image(LIGHT)), gpu.source(s.image(LIGHT + 1)),
                                     loans.clouds.value_or(nothing(gpu)), loans.pageTable, loans.pageDepth.source};
            const auto index = lightTables.bind(gpu, own(view, job.slot), now, light, {}, std::span(sources).first(paged ? sources.size() : sources.size() - 2));
            const auto n = schedule.lighting().groups(job);
            recorder.dispatch(light, lightTables.tables, index, {n.x, n.y, n.z});
        });
        lit(State::write, State::read);
        recorder.give(lends);
        recorder.end();
    }

    // The jobs [begin, end) over the scene, between its surfaces. After shine().
    void draw(Gpu& gpu, Recorder& recorder, unsigned view, std::size_t begin, std::size_t end, const Scene& scene) {
        layer.draw(gpu, recorder, view, begin, end, scene, *this);
    }
    // Opaque readers of the background can write depth between two draws.
    void depthChanged() noexcept { layer.depthChanged(); }

    void release(unsigned view) {
        for (unsigned slot = 0; slot < volumes.size(); ++slot)
            followTables.release(own(view, slot)), lightTables.release(own(view, slot));
        layer.release(view);
    }
    // The light buffer is another one now, or the scene.
    void unbind() { followTables.unbind(), lightTables.unbind(), layer.unbind(); }

    // For the layer.
    [[nodiscard]] Source nothing(Gpu& gpu) const { return gpu.part(gpu.source(constants), volumes.size() * STRIDE, NOTHING); }
    [[nodiscard]] Source viewOf(Gpu& gpu, unsigned slot) const { return gpu.part(gpu.source(constants), slot * STRIDE, sizeof(detail::VolumeView)); }
    [[nodiscard]] const Image& gas(unsigned slot, unsigned i) const { return volumes.at(slot).image(GAS + i); }
    [[nodiscard]] const Image& flow(unsigned slot) const { return volumes.at(slot).image(FLOW); }
    [[nodiscard]] const Image& lit(unsigned slot, unsigned i) const { return volumes.at(slot).image(LIGHT + i); }
    [[nodiscard]] const Buffer& sparks(unsigned slot) const { return volumes.at(slot).buffer(SPARKS); }

  private:
    // Images and buffers of a volume. Two of the first four, and each step reads one and writes the other.
    static constexpr unsigned FLOW = 0, GAS = 2, PRESSURE = 4, LIGHT = 6, SOLIDS = 8, SUMS = 0, FLAMES = 1, SPARKS = 2;
    // Tables of a volume, for each turn and for both images of the gas.
    static constexpr unsigned VOXELS = 0, ADVECT = 1, DIVERGE = ADVECT + 2 * turns, SWEEP = DIVERGE + 2 * turns, PROJECT = SWEEP + 2, FLY = PROJECT + 1,
                              MEASURE = FLY + 2 * turns, SETTLE = MEASURE + 2, EACH = SETTLE + 1;
    // A table binds constants at a step of 256 bytes. Each volume has its view and then its turns. Zeros follow the last one.
    static constexpr std::uint64_t VIEW = (sizeof(detail::VolumeView) + 255) / 256 * 256, STEP = (sizeof(detail::VolumeStep) + 255) / 256 * 256,
                                   STRIDE = VIEW + turns * STEP, NOTHING = 64;
    struct Volume {
        std::optional<typename Gpu::Set> held, pattern, next; // The second one only for solids with a picture, the third for its size.
        glm::uvec3 cells{0};
        glm::uvec2 across{0}, coming{0}; // Of the picture and the next one.
        bool bound = false;              // The tables of its steps.
        Gas gas;
        [[nodiscard]] const Image& image(unsigned i) const { return held->images[i]; }
        [[nodiscard]] const Buffer& buffer(unsigned i) const { return held->buffers[i]; }
    };
    [[nodiscard]] unsigned own(unsigned view, unsigned slot) const { return view * unsigned(volumes.size()) + slot; }

    // Nothing may read the volume any more.
    void drop(unsigned slot) {
        for (unsigned view = 0; view < viewSlots; ++view)
            followTables.release(own(view, slot)), lightTables.release(own(view, slot)), layer.drop(own(view, slot));
        volumes[slot] = {};
    }
    [[nodiscard]] rhi::Fit room(Gpu& gpu, const detail::VolumeJob& job) {
        auto& s = volumes[job.slot];
        if (s.cells != job.cells) {
            if (s.held)
                gpu.idle();
            drop(job.slot);
            ask(gpu, s, job.cells);
        }
        const auto fit = s.held->state();
        if (fit == rhi::Fit::yes && !std::exchange(s.bound, true))
            tables(gpu, job.slot);
        return fit;
    }
    static void ask(Gpu& gpu, Volume& s, glm::uvec3 n) {
        const auto cells = [](glm::uvec3 n, rhi::Format format, const char* label, bool zeroed = false) {
            return rhi::ImageDesc{.size = {n.x, n.y}, .format = format, .label = label, .shape = rhi::Shape::volume, .depth = n.z, .zeroed = zeroed};
        };
        constexpr auto four = rhi::Format::rgba16f, exact = rhi::Format::rg32f;
        const auto half = (n + 1u) / 2u;
        const std::array images{cells(n, four, "Gas flow", true),      cells(n, four, "Gas flow"),
                                cells(n, four, "Gas", true),           cells(n, four, "Gas"),
                                cells(n, exact, "Gas pressure", true), cells(n, exact, "Gas pressure"),
                                cells(half, four, "Light on smoke"),   cells(half, four, "Light on smoke"),
                                cells(n, rhi::Format::rg16fStored, "Solids in gas")};
        const std::array buffers{rhi::BufferDesc{.bytes = 5 * 8 * 4, .label = "Flame sums", .zeroed = true},
                                 rhi::BufferDesc{.bytes = 10 * 16, .label = "Flame light"},
                                 rhi::BufferDesc{.bytes = detail::volumeSparkBytes, .label = "Sparks", .zeroed = true, .corners = true}};
        s.held.emplace(gpu.request(images, buffers));
        s.cells = n;
    }
    void tables(Gpu& gpu, unsigned slot) {
        const auto& s = volumes[slot];
        const auto image = [&](unsigned i) { return gpu.source(s.image(i)); };
        const auto buffer = [&](unsigned i) { return gpu.source(s.buffer(i)); };
        const auto at = [&](unsigned turn) { return stepOf(gpu, slot, turn); };
        const auto fill = [&](unsigned index, Pass pass, std::initializer_list<Source> sources) {
            gpu.fill(stepTables, slot * EACH + index, kernels[unsigned(pass)], sources);
        };
        for (unsigned g = 0; g < 2; ++g) {
            for (unsigned turn = 0; turn < turns; ++turn) {
                fill(ADVECT + 2 * turn + g, Pass::advect, {at(turn), image(FLOW), image(GAS + g), image(SOLIDS), image(FLOW + 1), image(GAS + 1 - g)});
                fill(DIVERGE + 2 * turn + g, Pass::diverge, {at(turn), image(FLOW + 1), image(GAS + 1 - g), image(PRESSURE), image(PRESSURE + 1)});
                fill(FLY + 2 * turn + g, Pass::fly, {at(turn), image(FLOW), image(GAS + g), image(SOLIDS), buffer(SPARKS)});
            }
            fill(SWEEP + g, Pass::pressure, {at(0), image(PRESSURE + 1 - g), image(PRESSURE + g)}); // These two only need the size of the box.
            fill(MEASURE + g, Pass::measure, {viewOf(gpu, slot), image(GAS + g), buffer(SUMS)});
        }
        fill(PROJECT, Pass::project, {at(0), image(PRESSURE), image(FLOW + 1), image(FLOW)});
        fill(SETTLE, Pass::settle, {viewOf(gpu, slot), buffer(SUMS), buffer(FLAMES)});
    }
    [[nodiscard]] Source stepOf(Gpu& gpu, unsigned slot, unsigned turn) const {
        return gpu.part(gpu.source(constants), slot * STRIDE + VIEW + turn * STEP, sizeof(detail::VolumeStep));
    }
    [[nodiscard]] unsigned table(const Batch& batch, const detail::VolumeJob& job) const {
        const auto now = volumes[job.slot].gas.now;
        switch (batch.pass) {
        case Pass::advect: return ADVECT + 2 * batch.turn + batch.gas(now);
        case Pass::diverge: return DIVERGE + 2 * batch.turn + batch.gas(now);
        case Pass::pressure: return SWEEP + batch.target;
        case Pass::project: return PROJECT;
        case Pass::fly: return FLY + 2 * batch.constants(job) + latest(job, now);
        case Pass::measure: return MEASURE + latest(job, now);
        case Pass::settle: return SETTLE;
        default: return VOXELS;
        }
    }

    // The picture of where solids let gas out. Without one no program looks at it, so all of them share a texel.
    [[nodiscard]] rhi::Fit paint(Gpu& gpu, const detail::VolumeJob& job, const detail::VolumePlan& plan) {
        auto& s = volumes[job.slot];
        const auto version = plan.patternVersion(job.slot);
        if (!job.voxels || job.steps.empty() || s.gas.painting == version)
            return rhi::Fit::yes;
        const bool pictured = !plan.pattern(job.slot).empty();
        const auto size = pictured ? plan.patternSize(job.slot) : glm::uvec2(0);
        if (!pictured || size == s.across) {
            s.next.reset(); // For a picture that has changed again.
        } else {
            if (!s.next || size != s.coming) {
                const std::array picture{rhi::ImageDesc{.size = {size.x, size.y}, .format = rhi::Format::r8, .label = "Vents of a solid", .zeroed = true,
                                                        .copied = true, .stored = false}};
                s.next.emplace(gpu.request(picture, {}));
                s.coming = size;
            }
            if (const auto fit = s.next->state(); fit != rhi::Fit::yes)
                return fit;
        }
        if (s.gas.painting != Gas::never)
            gpu.idle();
        if (size != s.across)
            s.pattern = std::exchange(s.next, std::nullopt), s.across = size;
        const std::array sources{stepOf(gpu, job.slot, 0), gpu.source(pictured ? s.pattern->images[0] : plain), gpu.source(s.image(SOLIDS))};
        gpu.fill(stepTables, job.slot * EACH + VOXELS, kernels[unsigned(Pass::voxels)], sources);
        s.gas.painting = version;
        return rhi::Fit::yes;
    }

    // Of all jobs at once. The light from everywhere goes over a part of the view where the smoke is in sight, which nothing else reads.
    void upload(Gpu& gpu, Recorder& recorder, const detail::VolumeFrame& frame, const Loans& loans) {
        constexpr std::uint64_t ambient = offsetof(detail::VolumeView, ambient), three = 12;
        std::array<rhi::Piece<Gpu>, 3 * maxVolumes> pieces;
        std::size_t count = 0;
        for (const auto& job : frame.jobs) {
            const std::uint64_t at = job.slot * STRIDE;
            const auto bytes = std::span(scratch).subspan(std::size_t(at), std::size_t(VIEW + job.steps.size() * STEP));
            std::memcpy(bytes.data(), &job.view, sizeof(job.view));
            for (std::size_t i = 0; i < job.steps.size(); ++i)
                std::memcpy(bytes.data() + VIEW + i * STEP, &job.steps[i], sizeof(job.steps[i]));
            const auto part = [&](std::uint64_t first, std::uint64_t end) {
                pieces[count++] = {.at = at + first, .bytes = bytes.subspan(std::size_t(first), std::size_t(end - first))};
            };
            if (loans.around && job.visible) {
                part(0, ambient);
                pieces[count++] = {.at = at + ambient, .from = &*loans.around, .size = three};
                part(ambient + three, bytes.size());
            } else {
                part(0, bytes.size());
            }
        }
        recorder.load(gpu, constants, std::span<const rhi::Piece<Gpu>>(pieces).first(count));
    }

    // Several flames may light the same lamp, so each waits for the one before.
    void follow(Gpu& gpu, Recorder& recorder, unsigned view, const detail::VolumeFrame& frame, const Batch& batch, const Lent& lamps) {
        const auto& kernel = kernels[unsigned(Pass::follow)];
        const std::array<const Lent*, 1> lends{&lamps};
        bool again = false;
        recorder.borrow(lends);
        batch.each(frame, [&](unsigned, const auto& job) {
            if (std::exchange(again, true))
                recorder.again(lamps);
            const std::array sources{viewOf(gpu, job.slot), gpu.source(volumes[job.slot].buffer(FLAMES)), lamps.source};
            recorder.dispatch(kernel, followTables.tables, followTables.bind(gpu, own(view, job.slot), 0, kernel, {}, sources), {1, 1, 1});
        });
        recorder.give(lends);
    }

    // Visits what a batch writes, beside the lamps, and the state that it is in before. None of it is needed from most.
    void written(const Batch& batch, const detail::VolumeFrame& frame, auto&& visit) const {
        batch.each(frame, [&](unsigned, const auto& job) {
            const auto& s = volumes[job.slot];
            switch (batch.pass) {
            case Pass::voxels: return visit(&s.image(SOLIDS), State::none);
            case Pass::advect: return visit(&s.image(FLOW + 1), State::none), visit(&s.image(GAS + 1 - batch.gas(s.gas.now)), State::none);
            case Pass::diverge:
            case Pass::pressure: return visit(&s.image(PRESSURE + batch.target), State::none);
            case Pass::project: return visit(&s.image(FLOW), State::none);
            case Pass::fly: return visit(&s.buffer(SPARKS), State::read); // They fly on.
            case Pass::measure: return visit(&s.buffer(SUMS), State::read);
            case Pass::settle: return visit(&s.buffer(SUMS), State::write), visit(&s.buffer(FLAMES), State::none);
            case Pass::follow: return;
            }
        });
    }
    void opens(const Batch& batch, const detail::VolumeFrame& frame) {
        written(batch, frame, [&](auto what, State from) {
            if (from == State::read) // The first use of the buffer in this frame.
                change(what, State::read, State::read);
            change(what, from, State::write);
        });
    }
    void change(const Image* image, State from, State to) { changes.push_back({.image = image, .from = from, .to = to}); }
    void change(const Buffer* buffer, State from, State to) { changes.push_back({.buffer = buffer, .from = from, .to = to}); }
    void order(Recorder& recorder) {
        if (!changes.empty())
            recorder.order(changes);
        changes.clear();
    }

    std::array<typename Gpu::Kernel, programs.size()> kernels;
    typename Gpu::Kernel light;
    typename Gpu::Tables stepTables; // Of all views, so nothing changes in them while a frame is on its way.
    rhi::LiveTables<Gpu> followTables, lightTables;
    Buffer constants;
    Image plain;
    std::vector<Volume> volumes;
    std::vector<std::byte> scratch;
    std::vector<Change> changes;
    Schedule schedule;
    SmokeLayer<Gpu> layer;
    unsigned viewSlots = 0, solidBytes = 0;
    bool paged = false;
};

} // namespace engine::gpu::passes::volume
