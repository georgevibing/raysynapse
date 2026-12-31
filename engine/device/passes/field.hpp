// SPDX-License-Identifier: MIT
#pragma once
#include "../field.hpp"
#include "../graph/plan.hpp"
#include "../rhi/compute.hpp"
#include "../rhi/storage.hpp"
#include <memory>
#include <optional>
#include <span>

namespace engine::gpu::passes::field {
// Each policy preserves the existing source index after reset and what a first frame clears.
enum class Policy { retain, reset, implicit };
struct Bindings {
    std::uint64_t inputs{};
    std::array<std::uint64_t, 2> states{};
    bool operator==(const Bindings&) const = default;
};

struct Step {
    unsigned node, source, target, groups;
    detail::FieldDispatch dispatch;
};
// These values are admitted together for one submission. The graph cache
// deliberately excludes the readback tag and the chosen physical slot.
struct Controls {
    bool upload{}, clearInputs{}, clearStates{};
    unsigned buffers{}, start{}, result{};
    FieldCopy copy{};
    std::optional<unsigned> copySlot; // Physical binding for this submission only.
    bool operator==(const Controls& b) const {
        return upload == b.upload && clearInputs == b.clearInputs && clearStates == b.clearStates &&
               buffers == b.buffers && start == b.start && result == b.result && copySlot == b.copySlot && copy.tag == b.copy.tag &&
               copy.first == b.copy.first && copy.count == b.copy.count;
    }
};
struct Compiled;
struct Plan : Controls {
    std::span<const Step> steps; // Owned by this recording even if its cache entry is replaced.
    [[nodiscard]] const graph::Plan& compiled() const;

  private:
    friend class Schedule;
    friend class Compute;
    std::shared_ptr<const Compiled> recording;
    rhi::Domain owner{};
    std::uint64_t serial{};
};

// A native queue serial proves that this copy finished. The browser watches
// its map result and a completion marker instead.
struct Snapshot : detail::FieldTicket {
    std::uint64_t serial{};

    void accepted(FieldCopy request, std::uint64_t signal) noexcept {
        if (publish(request))
            serial = signal;
    }
};

// One schedule per permanent native set. A new recording supersedes any
// unsubmitted plan. Acceptance advances the source, independently of polling.
class Schedule {
  public:
    [[nodiscard]] Plan prepare(FieldProgram, const FieldFrame&, Policy, Bindings,
                               std::optional<unsigned> copySlot = std::nullopt);
    void check(const Plan&, Bindings) const;
    // Returns the readback that the queue accepted. A superseded or repeated
    // notification returns none and leaves the simulation where it was.
    FieldCopy submitted(const Plan&) noexcept;
    [[nodiscard]] unsigned read() const noexcept { return source; }

  private:
    friend class Compute;
    // One immutable recording per ping-pong phase. A graph only uses phase zero.
    std::array<std::shared_ptr<const Compiled>, 2> cache;
    rhi::Session session;
    std::uint64_t serial{};
    std::optional<Controls> pending;
    bool initialized{};
    unsigned source{};
    Bindings objects{};
    FieldProgram program{};
    Policy policy{};
};

// Slots correspond to the persistent input and state buffers. A graph has
// one atomic arena. An ordinary update selects the set for its source phase.
using Lease = rhi::Lease<16>;
struct Kernel {
    std::uint64_t pipeline{}, layout{};
    std::array<std::uint64_t, 2> tables{};
    Bindings bound{};
    std::uint64_t parameters{}; // Zero for dynamically bound root descriptors.
    unsigned maximum{};
    std::uint64_t inputCapacity{};
    std::array<std::uint64_t, 2> stateCapacity{};
};
struct Memory {
    std::uint64_t object{}, bytes{};
};
// Read the actual fragment bindings, including on paused or bypassed views.
// A snapshot has its own independently reserved slot in the native ring.
struct Resolve {
    std::uint64_t inputs{}, state{};

    // Descriptor-based resolves use fragment storage bindings 5 and 6.
    // Inspect the actual write payload, including the permanent input slot.
    struct Read {
        std::uint64_t table{}, object{};
        unsigned slot{};
        rhi::ByteRange range{};
    };
    static Resolve descriptors(std::uint64_t table, FieldProgram program, Read input, Read result) {
        const auto whole = [table](Read read, unsigned slot, unsigned count) {
            return table && read.table == table && read.slot == slot && read.object &&
                   read.range == rhi::ByteRange{0, sizeof(glm::vec4) * count};
        };
        if (!whole(input, 5, program.inputs) || !whole(result, 6, program.states))
            throw std::invalid_argument("Invalid field resolve descriptors");
        return {input.object, result.object};
    }
};
struct Transfer {
    Memory parameters{}, snapshot{};
    std::uint64_t offset{}, zeros{};
    Resolve resolve{};
    std::optional<unsigned> copySlot;
};

// One scratch recording per active field. The native flight owns the lease,
// so the next recording can reuse this storage without waiting on the CPU.
class Compute {
  public:
    void prepare(const Schedule&, const Plan&, Bindings, const Kernel&, Transfer, Lease&);

    template<class Lower>
    void record(const Schedule& schedule, const Plan& plan, Bindings current, Lower lower) {
        schedule.check(plan, current);
        if (!encoder || !lease || serial != plan.serial || lease->ticket().domain != plan.owner)
            throw std::logic_error("Stale field compute recording");
        std::size_t index = 0;
        encoder->record(*lease, [&](const rhi::Dispatch& command) {
            lower(plan.steps[index++], command);
        });
    }

    static std::uint32_t dynamicOffset(const rhi::Dispatch& command) {
        return std::uint32_t(std::get<rhi::BufferBinding>(command.bindings.front().resource).range.offset);
    }

  private:
    std::array<std::array<rhi::Binding, 4>, FieldFrame::maxSteps> resources;
    std::array<rhi::Dispatch, FieldFrame::maxSteps> commands;
    std::optional<rhi::ComputeEncoder> encoder;
    Lease* lease{};
    std::uint64_t serial{};
};
} // namespace engine::gpu::passes::field
