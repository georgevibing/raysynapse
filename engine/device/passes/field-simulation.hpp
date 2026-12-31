// SPDX-License-Identifier: MIT
#pragma once

#include "field.hpp"
#include "../rhi/effects.hpp"

#include <algorithm>
#include <cstring>

namespace engine::gpu::passes::field {
// The programs that a host supplies: one new value for each record, or a kernel of a graph that works in place.
inline constexpr rhi::Slot STEP[]{{.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
                                  {.number = 1, .access = rhi::BindingAccess::storageRead},
                                  {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1},
                                  {.number = 3, .access = rhi::BindingAccess::storageWrite}};
inline constexpr rhi::Slot GRAPH[]{{.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
                                   {.number = 1, .access = rhi::BindingAccess::storageRead},
                                   {.number = 2, .access = rhi::BindingAccess::storageReadWrite}};

// A program of the host and the records that it keeps on the graphics card from frame to frame. They have coordinates of
// their own, so neither a cut nor new render targets change them. One view steps and shows them.
//
// prepare() refuses a wrong frame before anything is written. record() puts all of it into the list that also shows it, and
// submitted() makes its result the start of the next frame, as soon as the queue has that list. A picture that fails later
// takes nothing back. A list that never gets there changed nothing, so the host can ask for the same step and tag again.
template<rhi::EffectDevice Gpu>
class Simulation {
  public:
    using Source = typename Gpu::Source;

    Simulation(Gpu& gpu, FieldProgram of)
        : program(of), schedule(of), inputs(gpu.buffer({.bytes = of.inputs * RECORD, .label = "Field inputs", .zeroed = true})),
          zeros(gpu.buffer({.bytes = std::min(PAGE, of.states * RECORD), .label = "Field zeros", .zeroed = true})),
          constants(gpu.block({sizeof(rows), "Field steps"})) {
        const std::span<const rhi::Slot> slots = of.graph ? std::span<const rhi::Slot>(GRAPH) : STEP;
        kernel = gpu.kernel({.file = of.graph ? "field-graph" : "field-step", .entry = "csField", .label = "Field", .slots = slots});
        for (auto& state : held())
            state = gpu.buffer({.bytes = of.states * RECORD, .label = "Field state", .zeroed = true});
        tables.create(gpu, buffers(), FieldFrame::maxSteps, slots, 0); // The states swap with the parity of the first step.
    }

    // Borrows the inputs until the frame is recorded.
    void prepare(Gpu& gpu, const FieldFrame& frame) {
        recorded = false;
        auto* const snapshot = detail::fieldCopySlot(snapshots, frame.copy.tag);
        plan = schedule.prepare(frame, snapshot ? std::optional(unsigned(snapshot - snapshots.data())) : std::nullopt);
        values = frame.inputs;
        if (const auto bytes = frame.copy.count * RECORD + sizeof(Row::receipt); snapshot && snapshot->bytes < bytes) {
            auto longer = gpu.buffer({.bytes = bytes, .label = "Field snapshot", .returned = true});
            drop(gpu, *snapshot);
            snapshot->buffer = std::move(longer), snapshot->bytes = bytes;
        }
    }

    // Before the resolve. Then what shown() names rests in `read`.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder) {
        using enum rhi::State;
        schedule.check(plan);
        if (!schedule.started()) {
            recorder.zero(inputs), recorder.zero(zeros);
            for (const auto& state : held())
                recorder.zero(state);
        }
        if (plan.upload) {
            const rhi::Piece<Gpu> all{.bytes = std::as_bytes(values)};
            recorder.load(gpu, inputs, std::span(&all, 1));
        }
        if (plan.clearStates)
            clear(gpu, recorder);

        const auto steps = plan.steps;
        for (std::size_t i = 0; i < steps.size(); ++i)
            rows[i].work = steps[i].dispatch;
        if (plan.copySlot)
            rows[0].receipt += 0x9e3779b9; // No small number, which a record of a graph could hold in the same place.
        Source numbers;
        if (!steps.empty() || plan.copySlot)
            numbers = gpu.write(constants, std::as_bytes(std::span(rows).first(std::max<std::size_t>(1, steps.size()))), false);

        const auto change = [&](unsigned state, rhi::State from, rhi::State to) {
            return rhi::Change<Gpu>{.buffer = &states[state], .from = from, .to = to};
        };
        recorder.begin("Field");
        // The first use in this list, unless zeros went there. A graph then works in place.
        const bool arena = program.graph && !steps.empty();
        if (plan.clearStates && arena)
            recorder.order(std::array{change(0, read, write)});
        else if (arena)
            recorder.order(std::array{change(0, read, read), change(0, read, write)});
        else if (!plan.clearStates)
            recorder.order(std::array{change(plan.start, read, read)});
        for (unsigned i = 0; i < steps.size(); ++i) {
            const auto& step = steps[i];
            if (!arena)
                recorder.order(std::array{change(step.target, i || plan.clearStates ? read : none, write)});
            else if (i)
                recorder.order(std::array{change(0, write, write)});
            const std::array sources{gpu.part(numbers, i * sizeof(Row), sizeof(Row::work)), gpu.source(inputs), gpu.source(states[step.source]),
                                     gpu.source(states[step.target])};
            const auto table = tables.bind(gpu, plan.start, i, kernel, {}, std::span(sources).first(2 + buffers()));
            recorder.dispatch(kernel, tables.tables, table, rhi::Groups{step.groups});
            if (!arena)
                recorder.order(std::array{change(step.target, write, read)});
        }
        if (arena)
            recorder.order(std::array{change(0, write, read)});
        if (plan.copySlot) {
            auto& snapshot = snapshots[*plan.copySlot];
            const auto bytes = plan.copy.count * RECORD;
            recorder.copy(gpu.source(states[plan.result]), snapshot.buffer, std::array{rhi::CopyRegion{plan.copy.first * RECORD, 0, bytes}});
            recorder.copy(numbers, snapshot.buffer, std::array{rhi::CopyRegion{offsetof(Row, receipt), bytes, sizeof(Row::receipt)}});
            snapshot.receipt = rows[0].receipt;
        }
        recorder.end();
        recorded = true;
    }

    // What the resolve reads: the inputs and one of the states. That of this frame is result().
    [[nodiscard]] std::array<Source, 2> shown(const Gpu& gpu, unsigned state) const { return {gpu.source(inputs), gpu.source(states[state])}; }
    [[nodiscard]] unsigned result() const { return plan.result; }
    [[nodiscard]] unsigned buffers() const { return program.graph ? 1 : 2; }
    // Whether this frame leaves something behind that later frames or the host rely on.
    [[nodiscard]] bool lasting() const { return plan.clearStates || !plan.steps.empty() || plan.copySlot; }

    // Once the queue has the list. A frame that was not recorded changes nothing.
    void submitted() noexcept {
        if (!std::exchange(recorded, false))
            return;
        const auto copy = schedule.submitted(plan);
        if (plan.copySlot)
            snapshots[*plan.copySlot].here = !snapshots[*plan.copySlot].publish(copy);
    }

    // False while the records are on their way. Nobody waits.
    bool poll(Gpu& gpu, std::uint64_t tag, std::span<glm::vec4> to) {
        auto& snapshot = detail::fieldCopyForPoll(snapshots, tag, to.size());
        if (!arrived(gpu, snapshot))
            return false;
        std::memcpy(to.data(), snapshot.words.data(), to.size_bytes());
        snapshot.consume();
        return true;
    }
    // For an API that takes a list and can drop it later: looks at every snapshot that came back, before the next frame builds on
    // a state that nobody knows. After the first one that is wrong it always throws.
    void confirm(Gpu& gpu) {
        for (auto& snapshot : snapshots)
            if (snapshot.ticket.tag && !snapshot.here && !gpu.free(snapshot.buffer))
                (void)arrived(gpu, snapshot);
        if (uncertain)
            refuse();
    }

    const FieldProgram program;

  private:
    static constexpr std::uint64_t RECORD = sizeof(glm::vec4), PAGE = 1u << 20;
    static constexpr auto PAGES = std::size_t((FieldProgram::maxRecords * RECORD + PAGE - 1) / PAGE);
    // The constants of one step start at a multiple of 256. The first ones also hold a number for the snapshot of the frame.
    struct Row {
        detail::FieldDispatch work;
        std::uint32_t receipt = 0;
        std::array<std::byte, 44> rest{};
    };
    static_assert(sizeof(Row) == 256 && offsetof(Row, receipt) % 4 == 0);
    // Records on their way to the host, with the receipt of their frame behind them. The memory of a list that was dropped can
    // come back as well, and then it still has an older one. It stays with its slot, whatever the frames in flight do.
    struct Snapshot : detail::FieldTicket {
        typename Gpu::Buffer buffer;
        std::uint64_t bytes = 0;
        std::uint32_t receipt = 0;
        std::vector<std::uint32_t> words; // Those that are here.
        bool here = false;
    };

    [[nodiscard]] auto held() { return std::span(states).first(buffers()); }
    void clear(Gpu& gpu, typename Gpu::Recorder& recorder) {
        const auto page = gpu.source(zeros);
        const auto all = program.states * RECORD;
        std::array<rhi::Piece<Gpu>, PAGES> pieces;
        std::size_t count = 0;
        for (std::uint64_t at = 0; at < all; at += PAGE)
            pieces[count++] = {.at = at, .from = &page, .size = std::min(PAGE, all - at)};
        for (const auto& state : held())
            recorder.load(gpu, state, std::span(pieces).first(count));
    }
    bool arrived(Gpu& gpu, Snapshot& snapshot) {
        if (snapshot.here)
            return true;
        const auto records = std::size_t(snapshot.ticket.count) * (RECORD / 4);
        snapshot.words.resize(records + 1);
        if (gpu.take(snapshot.buffer, std::as_writable_bytes(std::span(snapshot.words)), true)) {
            if (snapshot.words[records] == snapshot.receipt)
                return snapshot.here = true;
            uncertain = true;
        } else if (!gpu.free(snapshot.buffer))
            return false;
        snapshot.consume();
        drop(gpu, snapshot);
        if (uncertain)
            refuse();
        throw std::runtime_error("The records of a field snapshot were lost. Ask for them again");
    }
    void drop(Gpu& gpu, Snapshot& snapshot) {
        if (std::exchange(snapshot.bytes, 0))
            gpu.retire(std::move(snapshot.buffer));
    }
    [[noreturn]] static void refuse() { throw std::runtime_error("Unconfirmed field update. Recreate the pipeline and restore the field"); }

    Schedule schedule;
    Plan plan;
    std::span<const glm::vec4> values;
    typename Gpu::Buffer inputs, zeros;
    std::array<typename Gpu::Buffer, 2> states; // A graph has one.
    typename Gpu::Block constants;
    std::array<Row, FieldFrame::maxSteps> rows{};
    typename Gpu::Kernel kernel;
    rhi::LiveTables<Gpu> tables;
    std::array<Snapshot, FieldCopy::slots> snapshots;
    bool recorded = false;  // The plan is in the list of this frame.
    bool uncertain = false; // A list with a snapshot never ran.
};
} // namespace engine::gpu::passes::field
