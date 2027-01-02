// SPDX-License-Identifier: MIT
#pragma once

#include "../particle-interactions.hpp"
#include "../rhi/effects.hpp"

#include <cstring>
#include <limits>
#include <optional>
#include <vector>

namespace raysynapse::gpu::passes::particles {
namespace fx = raysynapse::device::particles;

// Bindings of particles.slang, and the two additional ones of particle-interactions.slang.
inline constexpr rhi::Slot SLOTS[]{{.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
                                   {.number = 1, .access = rhi::BindingAccess::storageRead, .place = 1},
                                   {.number = 3, .access = rhi::BindingAccess::storageReadWrite, .place = 3},
                                   {.number = 4, .access = rhi::BindingAccess::storageReadWrite, .place = 4},
                                   {.number = 6, .access = rhi::BindingAccess::storageWrite, .place = 6},
                                   {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 2},
                                   {.number = 5, .access = rhi::BindingAccess::storageReadWrite, .place = 5}};
inline constexpr std::size_t PLAIN = 5; // Number of bindings without contacts.

struct Pool {
    unsigned count;
    float step;
    unsigned triangles; // Largest number of triangles of a receiver.
    bool contacts, moving;
};

// The particles of a host, which submits each list itself and decides when to draw them. A list either loads records, or
// steps the pool and sorts it for a camera.
//
// Invalid input is refused before any state changes. submitted() commits a list after its submission. An abandoned list
// changes nothing: the clock, a pending pose and the order stay as they were.
template<rhi::EffectDevice Gpu>
class Batch {
  public:
    using Source = typename Gpu::Source;
    using Buffer = typename Gpu::Buffer;

    // `program` creates a kernel from its description. A pool without slots needs none.
    Batch(Gpu& gpu, const Pool& of, auto&& program) : pool(of), sizes(fx::layout(of.count, true)) {
        if (!std::isnormal(pool.step) || pool.step <= 0 || pool.step > 1)
            throw std::invalid_argument("Particle step must be positive and at most one second");
        if (pool.moving && !pool.contacts)
            throw std::invalid_argument("Moving contacts require particleInteract");
        const auto records = fx::InteractionPlan::recordLimit(pool.triangles, pool.moving);
        const std::uint64_t slots = std::max(1u, pool.count);
        particles = gpu.buffer({.bytes = slots * sizeof(fx::Particle), .label = "Particle pool", .zeroed = true, .corners = true});
        keys = gpu.buffer({.bytes = std::max<std::uint64_t>(8, sizes.keyBytes), .label = "Particle order", .zeroed = true, .corners = true});
        counts = gpu.buffer({.bytes = sizes.argumentBytes, .label = "Particle arguments", .indirect = true});
        still = gpu.buffer({.bytes = sizeof(fx::Vec4), .label = "Particle air at rest", .zeroed = true});
        if (pool.contacts) {
            hits = gpu.buffer({.bytes = slots * hitBytes(), .label = "Particle event counters", .zeroed = true});
            rules = gpu.buffer({.bytes = records * sizeof(fx::Vec4), .label = "Particle interaction rules"});
        }
        if (!pool.count)
            return;
        const auto make = [&](std::string_view entry, std::size_t used) {
            return program(rhi::KernelDesc{.file = entry.data(), .entry = entry.data(), .label = "Particles", .slots = std::span(SLOTS).first(used)});
        };
        for (std::size_t i = 0; i < fx::entries.size(); ++i)
            kernels[i] = make(fx::entries[i], PLAIN);
        if (pool.contacts)
            kernels.back() = make(fx::interactionEntry, std::size(SLOTS));
        rows.resize(fx::SNAPSHOTS);
        constants = gpu.block({rows.size() * sizeof(Row), "Particle steps"});
        // Programs without contacts use a smaller table than the one with contacts, which is used for steps only.
        tables.create(gpu, 1, fx::SNAPSHOTS + (pool.contacts ? fx::MAX_STEPS : 0), std::span(SLOTS).first(pool.contacts ? std::size(SLOTS) : PLAIN), 0);
    }

    // Copies the input. The rules take effect with the next list, and the pool is reset.
    void interact(std::span<const fx::Triangle> mesh, std::span<const fx::Child> chain, float friction) {
        if (!pool.contacts)
            throw std::invalid_argument("Create the batch with particleInteract to use interactions");
        if (mesh.size() > pool.triangles)
            throw std::invalid_argument("Increase maxTriangles at batch creation");
        plan = fx::InteractionPlan::make(pool.count, mesh, chain, friction);
        contacts = !mesh.empty() || !chain.empty();
        unsent = contacts ? 0 : NONE;
        reset();
    }
    // Copies both poses. The next step interpolates from one to the other, and the last pose stays in effect.
    void move(std::span<const fx::Triangle> before, std::span<const fx::Triangle> after) {
        if (!pool.moving || !contacts)
            throw std::invalid_argument("Enable moving particles and install the triangle mesh first");
        plan.updatePoses(before, after);
        unsent = std::min(unsent, std::size_t(fx::InteractionPlan::firstTriangle));
        pending = true;
    }
    void reset() noexcept { clock = 0, pending = sorted = false; }

    // Checks records that replace tick 1. Returns false if the pool has no slots.
    [[nodiscard]] bool prepare(std::span<const fx::Particle> records) const {
        fx::validateRecords(records, roots());
        return pool.count;
    }
    // Copies them. Slots without a record are empty.
    void load(Gpu& gpu, typename Gpu::Recorder& recorder, std::span<const fx::Particle> records) {
        recorded = Work::none;
        const auto known = std::as_bytes(records);
        const auto fill = [&](std::uint64_t at, std::span<std::byte> room) {
            fx::Particle empty{};
            empty.positionAge[3] = -1;
            const auto from = known.subspan(std::min<std::size_t>(std::size_t(at), known.size()));
            const auto some = from.first(std::min(from.size(), room.size()));
            std::ranges::copy(some, room.begin());
            for (auto i = some.size(); i < room.size(); i += sizeof(empty))
                std::memcpy(room.data() + i, &empty, sizeof(empty));
        };
        const auto nothing = [](std::uint64_t, std::span<std::byte> room) { std::ranges::fill(room, std::byte{}); };
        begin(recorder);
        const rhi::Piece<Gpu> slots{.size = sizes.particleBytes, .pack = rhi::Pack::rows(sizeof(fx::Particle), fill)};
        recorder.load(gpu, particles, std::span(&slots, 1));
        if (contacts) {
            const rhi::Piece<Gpu> none{.size = pool.count * hitBytes(), .pack = rhi::Pack::rows(hitBytes(), nothing)};
            recorder.load(gpu, hits, std::span(&none, 1));
        }
        recorded = Work::load;
    }

    // Checks for `readable` below. `same` tells whether a pool buffer is the one that a flow uses.
    void refuseOwn(auto&& same) const {
        for (const Buffer* own : {&particles, &keys, &counts, &hits, &rules})
            if (same(*own))
                throw std::invalid_argument("Particle flow cannot alias batch buffers");
    }
    // Returns false if there is nothing to do: no slots, or a pause before the first tick. `readable` returns the number of
    // cells that the program can read from a flow, or throws if it cannot read it.
    template<class Input>
    [[nodiscard]] bool prepare(const Input& input, auto&& readable) {
        recorded = Work::none;
        const auto frame = fx::batchFrame(input, fx::BatchState{pool.count, clock, pool.step, contacts, plan.shape, plan.friction, plan.nodes}, readable);
        update = fx::batchUpdate(pool.count, clock, steps = input.steps);
        if (!update.tick)
            return false;
        rows[0].frame = frame;
        return true;
    }
    // The draw then reads the pool, the order and its arguments. The owner of the flow keeps it until the list is complete.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const std::optional<Source>& flow) {
        using enum rhi::State;
        begin(recorder);
        if (unsent != NONE) {
            const rhi::Piece<Gpu> rest{.at = unsent * sizeof(fx::Vec4), .bytes = std::as_bytes(std::span(plan.records).subspan(unsent))};
            recorder.load(gpu, rules, std::span(&rest, 1));
        }
        std::size_t used = 0;
        const auto each = [&](auto&& visit) { fx::scheduleBatch(pool.count, steps, contacts, visit); };
        each([&](fx::BatchDispatch work) {
            if (!work.upload)
                return;
            auto& frame = rows[used = work.snapshot].frame;
            frame = rows[0].frame;
            fx::setSnapshot(frame, work, clock, pool.step, pool.moving, pending);
        });
        if (auto next = flow ? *flow : gpu.source(still); !(next == air))
            tables.unbind(), air = std::move(next); // The tables of longer lists would keep the previous flow alive.
        const auto numbers = gpu.write(constants, std::as_bytes(std::span(rows).first(used + 1)), false);

        const std::array<const Buffer*, 4> own{&counts, &keys, &particles, &hits};
        const std::size_t written = contacts ? 4 : 3;
        std::array<rhi::Change<Gpu>, 7> changes{{{.buffer = &counts, .from = none, .to = write}}};
        for (std::size_t i = 1; i < written; ++i) {
            changes[2 * i - 1] = {.buffer = own[i], .from = read, .to = read};
            changes[2 * i] = {.buffer = own[i], .from = read, .to = write};
        }
        recorder.begin("Particles");
        recorder.order(std::span(changes).first(2 * written - 1));
        const auto order = [&](rhi::State from, rhi::State to) {
            for (std::size_t i = 0; i < written; ++i)
                changes[i] = {.buffer = own[i], .from = from, .to = to == read && !i ? arguments : to};
            recorder.order(std::span(changes).first(written));
        };
        unsigned bound = ~0u, table = 0;
        each([&](fx::BatchDispatch work) {
            if (bound != ~0u)
                order(write, write);
            const auto& kernel = work.interaction ? kernels.back() : kernels[unsigned(work.command.pass)];
            if (const auto place = work.snapshot + (work.interaction ? fx::SNAPSHOTS : 0); std::exchange(bound, place) != place) {
                std::array<Source, std::size(SLOTS)> sources{};
                sources[0] = gpu.part(numbers, work.snapshot * sizeof(Row), sizeof(fx::Frame)), sources[1] = air;
                sources[2] = gpu.source(particles), sources[3] = gpu.source(keys), sources[4] = gpu.source(counts);
                if (work.interaction)
                    sources[PLAIN] = gpu.part(gpu.source(rules), 0, plan.records.size() * sizeof(fx::Vec4)), sources[PLAIN + 1] = gpu.source(hits);
                table = tables.bind(gpu, 0, place, kernel, {}, std::span(sources).first(work.interaction ? sources.size() : PLAIN));
            }
            recorder.dispatch(kernel, tables.tables, table, rhi::Groups{work.command.groups});
        });
        order(write, read);
        recorder.end();
        recorded = Work::run;
    }

    // Call after submission. Has no effect if nothing was recorded.
    void submitted() noexcept {
        const auto work = std::exchange(recorded, Work::none);
        if (work == Work::none)
            return;
        fresh = false;
        if (work == Work::load)
            clock = 1, sorted = false;
        else
            update.accepted(clock, pending, sorted), unsent = NONE;
    }

    [[nodiscard]] unsigned tick() const noexcept { return clock; }
    [[nodiscard]] unsigned roots() const noexcept { return contacts ? unsigned(plan.shape[0]) : pool.count; }
    [[nodiscard]] bool ready() const noexcept { return sorted; }
    [[nodiscard]] bool interacting() const noexcept { return contacts; }
    // Bytes per slot, including the report of its last hit if the receiver moves.
    [[nodiscard]] std::uint64_t hitBytes() const noexcept { return pool.moving ? 32 : 16; }

    const Pool pool;
    const fx::Layout sizes;
    // The host draws from these buffers, and may read the counters.
    Buffer particles, keys, counts, hits;
    Buffer rules;

  private:
    static constexpr std::size_t NONE = ~std::size_t(0);
    enum class Work : std::uint8_t { none, load, run };
    // Constants of one step or digit, aligned to 256 bytes.
    struct Row {
        fx::Frame frame;
        std::array<std::byte, 192> rest{};
    };
    static_assert(sizeof(Row) == 512);

    // New memory is not zero everywhere, and each program can read whatever it can write.
    void begin(typename Gpu::Recorder& recorder) {
        if (!fresh)
            return;
        for (const auto* buffer : {&particles, &keys, &still})
            recorder.zero(*buffer);
        if (pool.contacts)
            recorder.zero(hits);
    }

    Buffer still; // An empty flow, bound when there is none. Programs without a flow never read it.
    std::array<typename Gpu::Kernel, fx::entries.size() + 1> kernels; // The last one steps with contacts.
    typename Gpu::Block constants;
    rhi::LiveTables<Gpu> tables;
    Source air; // The flow bound in the tables.
    std::vector<Row> rows; // One per step and digit. The first exists from prepare() on.
    fx::InteractionPlan plan;
    std::size_t unsent = NONE; // Index of the first record that is not uploaded.
    fx::BatchUpdate update{};
    unsigned clock = 0, steps = 0;
    bool contacts = false, pending = false, sorted = false; // `pending`: a pose waits for the next step. `sorted`: the draw arguments belong to this pool.
    bool fresh = true; // No list was submitted yet.
    Work recorded = Work::none;
};
} // namespace raysynapse::gpu::passes::particles
