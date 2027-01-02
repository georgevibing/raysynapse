// SPDX-License-Identifier: MIT
#pragma once
#include "../field.hpp"
#include <bit>
#include <string>

namespace raysynapse::gpu::passes::field {
inline bool fieldConflicts(FieldRange a, FieldRange b) {
    return (a.access != FieldAccess::read || b.access != FieldAccess::read) && a.first < b.first + b.count &&
           b.first < a.first + a.count;
}

template <class Emit> void visit(FieldProgram program, const FieldFrame& frame, Emit emit) {
    static_assert(FieldFrame::maxSteps <= 64);
    const auto nodes = frame.passes;
    if (nodes.empty())
        return;
    if (!program.graph || nodes.size() > FieldFrame::maxSteps)
        throw std::invalid_argument("Field passes require a graph with at most 64 dispatches");
    std::array<uint64_t, FieldFrame::maxSteps> dependencies{};
    const auto error = [](unsigned i, const char* cause) {
        return std::invalid_argument("Field node " + std::to_string(i) + ": " + cause);
    };
    const auto bit = [](unsigned i) { return uint64_t(1) << i; };
    for (unsigned i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (!node.lanes || node.lanes > FieldProgram::maxRecords || node.bindings.empty() ||
            node.bindings.size() > FieldNode::maxBindings || node.after.size() >= nodes.size())
            throw error(i, "Invalid field dispatch size, binding count or dependency count");
        for (auto parent : node.after) {
            if (parent >= nodes.size() || parent == i || (dependencies[i] & bit(parent)))
                throw error(i, "Invalid field dependency index, self reference or duplicate");
            dependencies[i] |= bit(parent);
        }
        for (size_t j = 0; j < node.bindings.size(); ++j) {
            const auto range = node.bindings[j];
            if (!range.count || range.first >= program.states || range.count > program.states - range.first ||
                range.access < FieldAccess::read || range.access > FieldAccess::atomic)
                throw error(i, "Invalid field binding range or access");
            for (const auto other : node.bindings.first(j))
                if (fieldConflicts(range, other))
                    throw error(i, "Overlapping writable bindings in a field dispatch");
        }
    }

    // Stable topological order. Close each predecessor mask while visiting it.
    // Even when two nodes happen to be visited in a safe order, require an
    // explicit path for every overlapping read/write or write/write pair.
    uint64_t done = 0;
    for (size_t n = 0; n < nodes.size(); ++n) {
        unsigned i = 0;
        while (i < nodes.size() && ((done & bit(i)) || (dependencies[i] & ~done)))
            ++i;
        if (i == nodes.size())
            throw std::invalid_argument("Cycle in field dependencies");
        const auto& node = nodes[i];
        for (auto parent : node.after)
            dependencies[i] |= dependencies[parent];
        for (auto mask = done & ~dependencies[i]; mask; mask &= mask - 1) {
            const auto& prior = nodes[std::countr_zero(mask)];
            for (const auto a : prior.bindings)
                for (const auto b : node.bindings)
                    if (fieldConflicts(a, b))
                        throw std::invalid_argument("Field nodes " + std::to_string(i) + " and " +
                                                    std::to_string(std::countr_zero(mask)) +
                                                    " overlap. Declare a dependency");
        }
        detail::FieldDispatch step{};
        step.words = {program.inputs, program.states, node.kernel, node.lanes};
        for (size_t j = 0; j < node.bindings.size(); ++j) {
            const auto binding = node.bindings[j];
            step.bindings[j] = {binding.first, binding.count, uint32_t(binding.access), 0};
        }
        emit(i, step);
        done |= bit(i);
    }
}
} // namespace raysynapse::gpu::passes::field
