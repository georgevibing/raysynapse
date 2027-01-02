// SPDX-License-Identifier: MIT
#pragma once
#include "flight.hpp"
#include <array>

namespace raysynapse::gpu::rhi {

// Object IDs belong to one adapter and resource kind. Views of shared storage
// use distinct object IDs and identify the same backing allocation.
template<class Ref>
struct Import {
    Ref handle{};
    std::uint64_t object = 0, allocation = 0;
    bool operator==(const Import&) const = default;

    [[nodiscard]] constexpr std::uint64_t backing() const noexcept { return allocation ? allocation : object; }

    constexpr void validate(Domain owner) const {
        if (!owner.device || !owner.epoch || handle.id.domain != owner || !handle.id.generation ||
            handle.id.slot == UINT32_MAX || !object)
            throw std::invalid_argument("Invalid, foreign or expired RHI import");
    }
};

// One lease per native flight. The adapter retains the native objects exactly
// as it does for other GPU work. Keep this table with that owner until its
// fence retires. No native wrappers, allocation or reference traffic per draw.
template<std::size_t Capacity>
class Lease final {
  public:
    [[nodiscard]] QueueState state() const noexcept { return submission.state(); }
    [[nodiscard]] Ticket ticket() const noexcept { return submission.ticket(); }
    [[nodiscard]] std::size_t size() const noexcept { return used; }

    void begin(Domain owner) { submission.begin(owner); }

    template<class Ref>
    void retain(Import<Ref> item) {
        if (state() != QueueState::preparing)
            throw std::logic_error("Cannot change a sealed or inactive RHI lease");
        if (contains(item)) return;
        if (used == Capacity)
            throw std::length_error("RHI import capacity exceeded");
        entries[used++] = {&kind<Ref>, item.handle.id.slot, item.handle.id.generation, item.object, item.allocation};
    }

    template<class Ref>
    void require(Import<Ref> item) const {
        if (state() != QueueState::recorded && state() != QueueState::preparing)
            throw std::logic_error("Cannot bind imports outside a recording");
        if (!contains(item))
            throw std::invalid_argument("RHI resource missing from this recording");
    }

    void seal() {
        if (!used) throw std::logic_error("Empty RHI lease");
        submission.seal();
    }
    void submitting() { submission.submitting(); }

    // Prefix and full submissions both own every import in their list. A
    // missing or mismatched native ticket leaves the lease quarantined.
    bool submitted(Ticket accepted) noexcept { return submission.submitted(accepted); }
    bool rejected() noexcept {
        if (!submission.rejected()) return false;
        used = 0;
        return true;
    }
    void quarantine() noexcept { submission.quarantine(); }

    [[nodiscard]] bool complete(Ticket completed) noexcept {
        if (!submission.complete(completed)) return false;
        used = 0;
        return true;
    }

    [[nodiscard]] bool abandon() noexcept {
        if (!submission.abandon()) return false;
        used = 0;
        return true;
    }

    void queueDestroyed(Domain destroyed) noexcept {
        if (submission.queueDestroyed(destroyed)) used = 0;
    }

  private:
    // A type token keeps image, view, pipeline and table slots disjoint even
    // with RTTI disabled. Slot numbers are local to the type and domain.
    template<class Ref>
    static inline char kind;
    struct Entry {
        const void* type;
        std::uint32_t slot, generation;
        std::uint64_t object, allocation;
    };
    template<class Ref>
    bool contains(Import<Ref> item) const {
        item.validate(ticket().domain);
        for (std::size_t i = 0; i != used; ++i) {
            const auto& entry = entries[i];
            if (entry.type != &kind<Ref> || entry.slot != item.handle.id.slot) continue;
            if (entry.generation != item.handle.id.generation || entry.object != item.object ||
                entry.allocation != item.allocation)
                throw std::invalid_argument("RHI import changed within a recording");
            return true;
        }
        return false;
    }

    SubmissionState submission;
    std::array<Entry, Capacity> entries;
    std::size_t used = 0;
};

// A native command list can contain imports from several independent
// owners. Each retains its own domain but all share one completion signal.
// The caller visits each participating lease once, in the same order.
template<class Batch>
void pinImports(Batch& batch) {
    batch.eachLease([](auto& lease) {
        if (lease.state() != QueueState::recorded)
            throw std::logic_error("Submission needs sealed imports");
    });
    batch.eachLease([](auto& lease) { lease.submitting(); });
}

template<class Batch>
bool signalImports(Batch& batch, std::uint64_t serial) noexcept {
    bool valid = true;
    batch.eachLease([&](auto& lease) {
        valid &= lease.submitted({lease.ticket().domain, serial});
    });
    if (!valid)
        batch.eachLease([](auto& lease) { lease.quarantine(); });
    return valid;
}

} // namespace raysynapse::gpu::rhi
