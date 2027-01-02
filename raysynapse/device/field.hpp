// SPDX-License-Identifier: MIT
#pragma once
#include <glm/vec4.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::gpu {
// A host-defined Slang program staged with raysynapse_stage_field. Counts are
// float4 records. No dimensions, topology or time units are imposed.
struct FieldProgram {
    static constexpr unsigned maxRecords = 65535 * 64;
    unsigned inputs{}, states{};
    bool graph = false; // Use raysynapse_stage_field_graph and explicit passes.
    [[nodiscard]] bool enabled() const { return inputs != 0; }
};

// Logical resources are slices of one persistent arena of float4 records.
// Ordering between conflicting accesses must be explicit, including across aliases.
enum class FieldAccess : uint32_t { read = 1, write, atomic };
struct FieldRange {
    unsigned first{}, count{};
    FieldAccess access = FieldAccess::read;
};
struct FieldNode {
    static constexpr unsigned maxBindings = 12;
    unsigned kernel{}, lanes{};
    std::span<const FieldRange> bindings{};
    std::span<const unsigned> after{}; // Indices in FieldFrame::passes, in any order.
};

struct FieldCopy {
    static constexpr unsigned maxRecords = 65536, slots = 3;
    uint64_t tag{}; // Zero disables the request. Reuse a tag only after consuming it.
    unsigned first{}, count{};
};

struct FieldFrame {
    static constexpr unsigned maxSteps = 64;
    // Borrowed until draw returns. An empty span bypasses both hooks.
    std::span<const glm::vec4> inputs{};
    unsigned steps = 1;                  // Zero renders the retained state without stepping.
    bool reset = false;                  // Clear state before stepping, independent of camera cuts.
    std::span<const FieldNode> passes{}; // Graph mode only. Empty pauses simulation.
    FieldCopy copy{};                    // Optional snapshot after the last update, including on pause.
    void validate(FieldProgram program) const;
};

namespace detail {
// Matches FieldGraphDispatch in field-graph.slang in a 256-byte aligned constant slot.
struct alignas(16) FieldDispatch {
    std::array<uint32_t, 4> words{};
    std::array<std::array<uint32_t, 4>, FieldNode::maxBindings> bindings{};
};
static_assert(sizeof(FieldDispatch) == 208);
std::vector<FieldDispatch> fieldSchedule(FieldProgram program, const FieldFrame& frame);

// One readback reservation. The adapter owns the staging memory and the evidence
// that a copy finished. It publishes only after the queue accepts the work.
struct FieldTicket {
    FieldCopy ticket{};

    // An empty request, or a second one for a live slot, changes nothing.
    [[nodiscard]] bool publish(FieldCopy request) noexcept {
        if (ticket.tag || !request.tag)
            return false;
        ticket = request;
        return true;
    }
    void consume() noexcept { ticket = {}; }
};

// Read-only admission check, so a refused frame reserves nothing.
template <class Slot>
Slot* fieldCopySlot(std::array<Slot, FieldCopy::slots>& slots, std::uint64_t tag) {
    if (!tag)
        return nullptr;
    Slot* free = nullptr;
    for (auto& slot : slots) {
        if (slot.ticket.tag == tag)
            throw std::invalid_argument("Field copy tag already in use");
        if (!slot.ticket.tag && !free)
            free = &slot;
    }
    if (!free)
        throw std::invalid_argument("Poll a field copy before requesting another");
    return free;
}

template <class Slot>
Slot& fieldCopyForPoll(std::array<Slot, FieldCopy::slots>& slots, std::uint64_t tag, std::size_t count) {
    for (auto& slot : slots)
        if (tag && slot.ticket.tag == tag) {
            if (count != slot.ticket.count)
                throw std::invalid_argument("Wrong field copy destination size");
            return slot;
        }
    throw std::invalid_argument("Unknown field copy tag");
}
} // namespace detail
} // namespace raysynapse::gpu
