// SPDX-License-Identifier: MIT
#include "../../passes/field.hpp"
#include "../../passes/frame-imports.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>

namespace {
using namespace engine::gpu;
namespace fp = passes::field;
using fp::Policy;
constexpr fp::Bindings pair{2, {3, 4}}, arena{2, {3, 0}};
const std::array values{glm::vec4(1)};

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <class Test> void reject(const char* reason, Test test) {
    try {
        test();
    } catch (const std::invalid_argument& issue) {
        if (issue.what() == std::string_view(reason))
            return;
        throw;
    }
    throw std::runtime_error(reason);
}

void ordinary(Policy mode) {
    fp::Schedule owner;
    constexpr FieldProgram program{1, 257};
    const auto record = [&](const FieldFrame& frame) {
        return owner.prepare(program, frame, mode, pair, frame.copy.tag ? std::optional{0u} : std::nullopt);
    };
    const bool retain = mode == Policy::retainAfterResolve;
    auto off = record({});
    require(!off.upload && off.steps.empty() && off.clearInputs == retain &&
                off.clearStates == (mode != Policy::implicitBeforeResolve),
            "First bypass initializes only required buffers");
    owner.submitted(off);
    auto step = record({values, 3});
    require(step.upload && !step.clearStates && step.start == 0 && step.result == 1 &&
                step.buffers == 2 && step.steps.size() == 3 && step.compiled().order.size() == 5,
            "Three updates and one resolve");
    for (unsigned i = 0; i < step.steps.size(); ++i) {
        const auto& pass = step.steps[i];
        require(pass.node == i && pass.source == (i & 1) && pass.target == 1 - pass.source &&
                    pass.groups == 5 && pass.dispatch.words == std::array<unsigned, 4>{1, 257, i, 3},
                "Ordinary dispatch metadata");
    }
    owner.check(step, pair);
    owner.submitted(step);
    require(owner.read() == 1, "Source committed on acceptance");
    auto bypass = record({});
    require(!bypass.upload && !bypass.clearStates && !bypass.clearInputs &&
                bypass.result == 1 && bypass.steps.empty() && bypass.compiled().order.empty() &&
                bypass.compiled().objects.size() == bypass.buffers,
            "Inactive frame preserves state");
    owner.submitted(bypass);
    auto abandoned = record({values, 1, false, {}, {122, 7, 2}});
    auto pause = record({values, 0, false, {}, {123, 251, 6}});
    fp::Snapshot slot;
    slot.accepted(owner.submitted(abandoned), 7);
    require(!slot.ticket.tag && !slot.serial, "A superseded copy reserves nothing");
    require(owner.read() == 1 && pause.steps.empty() && pause.result == 1 && pause.copy.tag == 123 &&
                pause.copyBeforeResolve != retain && pause.compiled().order.size() == 3,
            "Paused copy must use last submitted source");
    const auto copyIndex = retain ? 2u : 1u;
    require(std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.after == copyIndex && edge.resource == 1 &&
                       edge.destination.access == graph::Access::copySource &&
                       std::get<rhi::ByteRange>(edge.range) == rhi::ByteRange{251 * 16, 6 * 16};
            }), "Copy of exact source records at the preserved boundary");
    const auto resolveIndex = retain ? 1u : 2u;
    require(std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.before == 0 && edge.after == resolveIndex && edge.resource == pause.buffers &&
                       edge.destination.stage == graph::Stage::fragment &&
                       edge.destination.access == graph::Access::storageRead;
            }), "An active pause still reads freshly uploaded inputs");
    const auto trailer = mode == Policy::implicitBeforeResolve ? 4u : 0u;
    require(pause.copySlot == 0u && std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.after == copyIndex && edge.resource == pause.buffers + 1 &&
                       edge.destination.access == graph::Access::copyTarget &&
                       std::get<rhi::ByteRange>(edge.range) == rhi::ByteRange{0, 6 * 16 + trailer};
            }), "Declare the reserved readback prefix including the completion word");
    const graph::State readable{graph::Stage::fragment, graph::Access::storageRead, graph::Layout::general};
    const graph::State copied{graph::Stage::transfer, graph::Access::copyTarget, graph::Layout::copyTarget};
    pause.compiled().requireReturn({pause.result, 0}, rhi::ByteRange{0, 257 * 16}, readable);
    pause.compiled().requireReturn({pause.buffers, 1}, rhi::ByteRange{0, 16}, readable);
    pause.compiled().requireReturn({pause.buffers + 1, 1}, rhi::ByteRange{0, 6 * 16 + trailer}, copied);
    reject("Incomplete returned range", [&] {
        pause.compiled().requireReturn({pause.buffers + 1, 1}, rhi::ByteRange{0, 6 * 16 + trailer + 1}, copied);
    });
    slot.accepted(owner.submitted(pause), 10);
    require(slot.ticket.tag == 123 && slot.ticket.first == 251 && slot.serial == 10, "Copy lost its queue serial");
    slot.accepted({124, 0, 1}, 11);
    require(slot.ticket.tag == 123 && slot.serial == 10, "A live copy cannot be replaced");
    slot.consume();
    slot.accepted(owner.submitted(pause), 12);
    require(!slot.ticket.tag && slot.serial == 10, "A repeated notification resurrected a copy");
    auto reset = record({values, 0, true, {}, {124, 0, 1}});
    require(reset.clearStates && reset.steps.empty() && reset.start == unsigned(retain) &&
                reset.result == reset.start && reset.buffers == 2,
            "Preserve each backend's original reset-without-dispatch source");
    require(owner.submitted(reset).tag == 124 && !owner.submitted(reset).tag, "Accept one copy once");
    auto limit = record({values, FieldFrame::maxSteps});
    require(limit.steps.size() == 64 && limit.result == reset.start, "64 alternating updates");
}

void fieldGraph(Policy mode) {
    fp::Schedule owner;
    constexpr FieldProgram program{1, 65, true};
    const FieldRange read[]{{0, 65}}, write[]{{4, 2, FieldAccess::write}}, add[]{{3, 4, FieldAccess::atomic}};
    const unsigned first[]{0}, second[]{1}, third[]{2};
    FieldNode nodes[]{{4, 1, read, second}, {4, 64, add, third}, {4, 65, write}};
    FieldFrame frame{values, 1, true, nodes, {61, 2, 6}};
    const auto record = [&] {
        return owner.prepare(program, frame, mode, arena, frame.copy.tag ? std::optional{1u} : std::nullopt);
    };
    const auto plan = record();
    const auto packed = detail::fieldSchedule(program, frame);
    require(plan.buffers == 1 && plan.clearStates && plan.steps.size() == 3 &&
                packed.size() == 3 && plan.compiled().order.size() == 6,
            "One arena, three updates, copy and resolve");
    for (unsigned i = 0; i < plan.steps.size(); ++i) {
        const auto& step = plan.steps[i];
        require(step.node == 2 - i && !step.source && !step.target && step.groups == (i ? 1u : 2u) &&
                    !std::memcmp(&step.dispatch, &packed[i], sizeof(step.dispatch)),
                "Topological order, host node index and dispatch constants");
    }
    unsigned coverage = 0, pieces = 0;
    for (const auto& edge : plan.compiled().edges)
        if (edge.after == 2 && edge.hazard == graph::Hazard::readAfterWrite && edge.resource == 0) {
            require(edge.destination.access == graph::Access::atomic, "Atomic must consume previous values");
            const auto part = std::get<rhi::ByteRange>(edge.range);
            require(edge.before == (part.offset == 4 * 16 ? 1u : 0u), "Wrong preceding writer");
            for (auto index = part.offset / 16; index < (part.offset + part.size) / 16; ++index)
                coverage |= 1u << index;
            ++pieces;
        }
    require(pieces == 3 && coverage == 0x78, "Atomic crossing cleared and overwritten intervals");
    // The atomic replaces the overlapping write. Snapshot and resolve split
    // the ranges without changing which bytes a fragment consumer receives.
    const graph::State readable{graph::Stage::fragment, graph::Access::storageRead, graph::Layout::general};
    plan.compiled().requireReturn({0, 1}, rhi::ByteRange{0, 3 * 16}, readable);
    plan.compiled().requireReturn({0, 3}, rhi::ByteRange{3 * 16, 4 * 16}, readable);
    plan.compiled().requireReturn({0, 1}, rhi::ByteRange{7 * 16, 58 * 16}, readable);
    reject("Incorrect returned version or state", [&] {
        plan.compiled().requireReturn({0, 2}, rhi::ByteRange{4 * 16, 2 * 16}, readable);
    });
    owner.submitted(plan);
    frame.reset = false;
    frame.passes = {};
    auto pause = record();
    require(pause.steps.empty() && !pause.clearStates && !pause.result && pause.copy.tag == 61,
            "Paused arena survives without dispatch");
    frame.passes = nodes;
    nodes[2].after = first;
    reject("Cycle in field dependencies", [&] { record(); });
    nodes[2].after = {};
    nodes[1].after = {};
    reject("Field nodes 2 and 0 overlap. Declare a dependency", [&] { record(); });
    nodes[1].after = third;
    frame.copy = {77, 65, 1};
    reject("Use a nonzero tag and 1..65536 valid state records for readback", [&] { record(); });
    frame.copy = {};
    require(record().steps.size() == 3, "Graph must recover after rejected recording");
}

void reuse() {
    fp::Schedule owner;
    constexpr FieldProgram program{1, 257};
    constexpr auto mode = Policy::retainAfterResolve;
    const auto record = [&](const FieldFrame& frame, std::optional<unsigned> slot = {}) {
        return owner.prepare(program, frame, mode, pair, slot);
    };
    owner.submitted(record({}));
    const auto even = record({values});
    owner.submitted(even);
    const auto odd = record({values});
    owner.submitted(odd);
    std::array changed{glm::vec4(7)};
    const auto again = record({changed});
    require(again.steps.data() == even.steps.data() && odd.steps.data() != even.steps.data() &&
                &again.compiled() == &even.compiled(),
            "Alternate immutable recordings without retaining the caller's payload");
    reject("Stale or foreign field recording", [&] { owner.check(even, pair); });
    changed[0].x = std::numeric_limits<float>::quiet_NaN();
    reject("Field inputs must be finite", [&] { record({changed}); });
    reject("Stale or foreign field recording", [&] { owner.check(again, pair); });

    FieldFrame frame{values, 0, false, {}, {1, 3, 4}};
    constexpr auto error = "Invalid field copy staging slot";
    reject(error, [&] { record(frame); });
    reject(error, [&] { record(frame, FieldCopy::slots); });
    reject(error, [&] { record({values}, 0); });
    const auto first = record(frame, 0);
    frame.copy.tag += 1ull << 32;
    const auto retag = record(frame, 0);
    require(retag.copy.tag == frame.copy.tag && &retag.compiled() == &first.compiled(),
            "New tag with identical staging range");
    const auto moved = record(frame, 2);
    require(moved.copySlot == 2u && &moved.compiled() == &first.compiled(), "Rebind a disjoint staging slot");
    ++frame.copy.first;
    const auto shifted = record(frame, 2);
    require(&shifted.compiled() != &moved.compiled() && even.steps.front().target == 1,
            "Range changes replace the cache without invalidating earlier plan storage");
}

void fragmented() {
    fp::Schedule owner;
    constexpr FieldProgram program{1, 1024, true};
    std::array<FieldNode, FieldFrame::maxSteps> nodes{};
    std::array<std::array<FieldRange, FieldNode::maxBindings>, 32> writes;
    const FieldRange atomic[]{{0, program.states, FieldAccess::atomic}};
    std::array<unsigned, FieldFrame::maxSteps> parents{};
    for (unsigned i = 0; i < nodes.size(); ++i) {
        if (i < writes.size()) {
            for (unsigned j = 0; j < writes[i].size(); ++j)
                writes[i][j] = {2 * (FieldNode::maxBindings * i + j) + 1, 1, FieldAccess::write};
            nodes[i] = {i, 1, writes[i]};
        } else {
            nodes[i] = {i, program.states, atomic};
        }
        if (i) {
            parents[i] = i - 1;
            nodes[i].after = {&parents[i], 1};
        }
    }
    const auto record = [&] {
        return owner.prepare(program, {values, 1, true, nodes}, Policy::resetBeforeResolve, arena);
    };
    const auto plan = record();
    const auto& graph = plan.compiled();
    require(graph.versions.size() == 418 && plan.steps.size() == 64,
            "384 writes and 32 atomic bindings each publish one version, plus two initializations");
    std::uint64_t bytes = 0;
    for (const auto& item : graph.returned)
        if (item.version.resource == 0) {
            require(item.version.number == 417 && item.initialized, "Full arena returned from the final atomic");
            bytes += std::get<rhi::ByteRange>(item.range).size;
        }
    require(bytes == 1024 * 16, "Complete arena coverage after 769 input intervals");
    require(&record().compiled() == &graph, "Repeated graph reuses immutable storage");
    const auto copy = [&](unsigned i) {
        auto p = owner.prepare(program, {values, 1, true, nodes, {i + 1, 0, 16}}, Policy::resetBeforeResolve,
                               arena, i % FieldCopy::slots);
        owner.check(p, arena);
        owner.submitted(p);
        return p;
    };
    (void)copy(0); // First use initializes the persistent graph arena.
    const auto initial = copy(1);
    for (unsigned i = 2; i < 32; ++i) {
        const auto next = copy(i);
        require(&next.compiled() == &initial.compiled() && next.copySlot == i % FieldCopy::slots &&
                    next.copy.tag == i + 1, "Rotating readbacks rebuilt a fragmented field graph");
    }
    writes[0][0].count = 0;
    reject("Field node 0: Invalid field binding range or access", [&] { record(); });
    writes[0][0].count = 1;
    nodes.back().kernel = 75;
    const auto updated = record();
    require(updated.steps.back().dispatch.words[2] == 75 && plan.steps.back().dispatch.words[2] == 63,
            "A caller may mutate nodes in place without invalidating an outstanding recording");
}

void limits() {
    fp::Schedule owner;
    constexpr FieldProgram program{1, FieldProgram::maxRecords, true};
    constexpr auto mode = Policy::implicitBeforeResolve;
    const FieldRange add[]{{program.states - 1, 1, FieldAccess::atomic}};
    std::array<FieldNode, FieldFrame::maxSteps + 1> nodes;
    std::array<unsigned, FieldFrame::maxSteps> parents;
    for (unsigned i = 0; i < nodes.size(); ++i) {
        nodes[i] = {0, program.states, add};
        if (i) {
            parents[i - 1] = i - 1;
            nodes[i].after = {&parents[i - 1], 1};
        }
    }
    FieldFrame frame{values, 1, false, nodes};
    reject("Field passes require a graph with at most 64 dispatches", [&] {
        (void)owner.prepare(program, frame, mode, arena);
    });
    frame.passes = frame.passes.first(FieldFrame::maxSteps);
    const auto plan = owner.prepare(program, frame, mode, arena);
    require(plan.steps.size() == 64 && plan.steps.back().groups == 65535 && plan.steps.back().node == 63,
            "Repeated dependent dispatches with unchanged bindings and maximum lane count");
}

void ownership() {
    fp::Schedule owner, other;
    constexpr auto mode = Policy::resetBeforeResolve;
    constexpr FieldProgram program{1, 64};
    constexpr auto stale = "Stale or foreign field recording";
    const auto record = [&](fp::Bindings current) { return owner.prepare(program, {values}, mode, current); };
    for (const auto& wrong : {fp::Bindings{}, arena, fp::Bindings{2, {2, 4}}, fp::Bindings{2, {3, 3}}})
        reject("Missing or aliased field buffers", [&] { record(wrong); });
    const auto dropped = record(pair);
    const auto current = record(pair);
    require(current.clearStates && owner.read() == 0, "Dropped first draw cannot initialize storage");
    reject(stale, [&] { owner.check(dropped, pair); });
    reject(stale, [&] { owner.check(current, {2, {3, 5}}); });
    const auto foreign = other.prepare(program, {values}, mode, pair);
    reject(stale, [&] { other.check(current, pair); });
    owner.submitted(foreign);
    require(!owner.read(), "Foreign acceptance");
    owner.check(current, pair);
    owner.submitted(current);
    reject(stale, [&] { owner.check(current, pair); });
    reject("Changed persistent field bindings, program or policy", [&] { record({2, {3, 5}}); });
    require(owner.read() == 1, "Rejected binding replacement changed committed source");
}

void compute(Policy mode) {
    constexpr FieldProgram program{1, 257};
    fp::Schedule owner;
    fp::Lease flight;
    auto commands = std::make_unique<fp::Compute>();
    const auto root = mode == Policy::retainAfterResolve;
    const fp::Kernel kernel{10, 11, {12, 13}, pair, root ? 0u : 14u, 5, 16, {257 * 16, 257 * 16}};
    fp::Transfer pages{{14, 64 * 256}, {}, 0, 15, {2, 3}, {}};
    const auto empty = owner.prepare(program, {}, mode, pair);
    commands->prepare(owner, empty, pair, kernel, pages, flight);
    require(flight.state() == rhi::QueueState::recorded && flight.size() == (root ? 4u : 3u),
            "Bypass must retain the resolve buffers and any clear page");
    unsigned calls = 0;
    const auto count = [&](const fp::Step&, const rhi::Dispatch&) { ++calls; };
    commands->record(owner, empty, pair, count);
    require(!calls && flight.abandon(), "Drop bypass without dispatch");

    const auto pause = owner.prepare(program, {values, 0, true, {}, {21, 64, 2}}, mode, pair, 2);
    const auto altered = [&](auto change) {
        auto stale = pause;
        change(stale);
        reject("Stale or foreign field recording", [&] { owner.check(stale, pair); });
        owner.check(pause, pair);
    };
    altered([](auto& work) { work.copy.first = UINT32_MAX; });
    altered([](auto& work) { ++work.copy.count; });
    altered([](auto& work) { ++work.copy.tag; });
    altered([](auto& work) { work.copySlot = 1u; });
    altered([](auto& work) { work.copyBeforeResolve = !work.copyBeforeResolve; });
    altered([](auto& work) { work.clearStates = !work.clearStates; });
    altered([](auto& work) { work.clearInputs = !work.clearInputs; });
    altered([](auto& work) { work.upload = !work.upload; });
    altered([](auto& work) { work.start = 1 - work.start; });
    altered([](auto& work) { work.result = 1 - work.result; });
    pages.snapshot = {16, 32};
    pages.copySlot = 2;
    const auto wrong = [&](auto change) {
        auto stale = pages;
        change(stale);
        reject("Field resolve or copy slot differs from the prepared recording",
               [&] { commands->prepare(owner, pause, pair, kernel, stale, flight); });
        require(!flight.size() && !calls, "Work encoded before field consumer preflight");
    };
    wrong([](auto& transfer) { transfer.copySlot.reset(); });
    wrong([](auto& transfer) { transfer.copySlot = 0; });
    wrong([](auto& transfer) { transfer.resolve.state = 4; });
    wrong([](auto& transfer) { transfer.resolve.inputs = 1; });
    const fp::Resolve::Read input{17, 2, 5, {0, 16}}, result{17, 3, 6, {0, 257 * 16}};
    const auto descriptor = [&](auto change) {
        auto in = input, out = result;
        change(in, out);
        reject("Invalid field resolve descriptors", [&] { fp::Resolve::descriptors(17, program, in, out); });
        require(!flight.size() && !calls, "Invalid descriptor admitted a field recording");
    };
    descriptor([](auto& in, auto&) { ++in.table; });
    descriptor([](auto&, auto& out) { ++out.table; });
    descriptor([](auto& in, auto&) { ++in.slot; });
    descriptor([](auto&, auto& out) { --out.slot; });
    descriptor([](auto& in, auto&) { ++in.range.offset; });
    descriptor([](auto&, auto& out) { --out.range.size; });
    wrong([&](auto& transfer) {
        auto stale = result;
        stale.object = pair.states[1];
        transfer.resolve = fp::Resolve::descriptors(17, program, input, stale);
    });
    pages.resolve = fp::Resolve::descriptors(17, program, input, result);
    if (mode == Policy::implicitBeforeResolve) {
        reject("Invalid field readback allocation", [&] { commands->prepare(owner, pause, pair, kernel, pages, flight); });
        pages.snapshot.bytes += 4;
    }
    commands->prepare(owner, pause, pair, kernel, pages, flight);
    commands->record(owner, pause, pair, count);
    const auto domain = flight.ticket().domain;
    flight.require(rhi::Import<rhi::Buffer>{{{domain, 5, 1}}, 16});
    require(!calls && flight.abandon(), "Pause must admit snapshot without dispatch");

    pages.snapshot = {};
    pages.copySlot.reset();
    const auto work = owner.prepare(program, {values, 64}, mode, pair);
    auto stale = kernel;
    for (unsigned i = 0; i < 3; ++i) {
        auto resized = kernel;
        --(i == 0 ? resized.inputCapacity : resized.stateCapacity[i - 1]);
        reject("Field buffers are shorter than the declared program",
               [&] { commands->prepare(owner, work, pair, resized, pages, flight); });
        require(!flight.size(), "Short field storage retained a partial table");
    }
    stale.bound.states[1] = 77;
    reject("Stale or aliased field resources", [&] { commands->prepare(owner, work, pair, stale, pages, flight); });
    stale = kernel;
    stale.maximum = 4;
    reject("Invalid compute program or dispatch dimensions",
           [&] { commands->prepare(owner, work, pair, stale, pages, flight); });
    stale = kernel;
    stale.tables[1] = 0;
    reject("Invalid, foreign or expired RHI import", [&] { commands->prepare(owner, work, pair, stale, pages, flight); });
    auto shortPage = pages;
    shortPage.parameters.bytes = root ? 15 : 64 * 256 - 1;
    reject("Invalid field upload allocation", [&] { commands->prepare(owner, work, pair, kernel, shortPage, flight); });
    require(flight.state() == rhi::QueueState::idle && !flight.size(), "Abandon the entire rejected batch");

    commands->prepare(owner, work, pair, kernel, pages, flight);
    reject("Stale or foreign field recording", [&] { commands->record(owner, work, {2, {3, 5}}, count); });
    commands->record(owner, work, pair, [&](const fp::Step& step, const rhi::Dispatch& command) {
        require(command.pipeline.object == 10 && command.layout.object == 11 &&
                    command.table.object == 12 + calls % 2 && command.groups == rhi::Groups{5} &&
                    command.bindings.size() == (root ? 3u : 4u) && step.dispatch.words[2] == calls &&
                    (root || fp::Compute::dynamicOffset(command) == 256 * calls),
                "Checked ping-pong table, constant offset and launch count");
        const auto& out = std::get<rhi::BufferBinding>(command.bindings.back().resource);
        require(out.buffer.object == pair.states[1 - calls % 2] && out.range.size == 257 * 16,
                "Bound state size and generation");
        ++calls;
    });
    require(calls == 64, "Every repeated invocation must execute");
    flight.submitting();
    require(flight.submitted({domain, 7}) && !flight.complete({domain, 6}) && flight.complete({domain, 7}),
            "Retire only after the accepted update");
}

void graphCompute(Policy mode) {
    fp::Schedule owner;
    fp::Lease flight;
    auto commands = std::make_unique<fp::Compute>();
    const FieldRange add[]{{0, 65, FieldAccess::atomic}};
    const unsigned after[]{1};
    const FieldNode nodes[]{{4, 65, add, after}, {4, 1, add}};
    const auto work = owner.prepare({1, 65, true}, {values, 1, true, nodes}, mode, arena);
    const bool root = mode == Policy::retainAfterResolve;
    const fp::Kernel kernel{10, 11, {12, 0}, arena, root ? 0u : 14u, 2, 16, {65 * 16, 0}};
    const fp::Transfer pages{{14, 3 * 256}, {}, root ? 256u : 0u, 15, {2, 3}, {}};
    commands->prepare(owner, work, arena, kernel, pages, flight);
    unsigned calls = 0;
    commands->record(owner, work, arena, [&](const fp::Step& step, const rhi::Dispatch& command) {
        require(step.node == 1 - calls && command.groups.x == 1 + calls && command.table.object == 12 &&
                    fp::Compute::dynamicOffset(command) == pages.offset + 256 * calls &&
                    command.bindings.back().access == rhi::BindingAccess::storageReadWrite &&
                    std::get<rhi::BufferBinding>(command.bindings.front().resource).range.size ==
                        sizeof(detail::FieldDispatch),
                "Ordered graph dispatches share the atomic arena with separate constants");
        ++calls;
    });
    require(calls == 2 && flight.abandon(), "Graph abandonment does not publish");
}

void tags() {
    struct Slot {
        FieldCopy ticket{};
    };
    std::array<Slot, FieldCopy::slots> slots;
    const auto request = [&](std::uint64_t tag) { return detail::fieldCopySlot(slots, tag); };
    const auto poll = [&](std::uint64_t tag, unsigned count) -> Slot& {
        return detail::fieldCopyForPoll(slots, tag, count);
    };
    require(!request(0) && request(1) == request(2), "Disabled and dropped copies consume no slots");
    reject("Unknown field copy tag", [&] { poll(0, 0); });
    for (unsigned i = 0; i < slots.size(); ++i) {
        auto* slot = request(i + 1);
        require(slot == &slots[i], "First free staging slot");
        slot->ticket = {i + 1, i, 2};
    }
    reject("Field copy tag already in use", [&] { request(2); });
    reject("Poll a field copy before requesting another", [&] { request(4); });
    reject("Wrong field copy destination size", [&] { poll(2, 3); });
    require(&poll(2, 2) == &slots[1] && poll(2, 2).ticket.tag == 2, "Pending ticket survives repeated lookup");
    poll(2, 2).ticket = {};
    reject("Unknown field copy tag", [&] { poll(2, 2); });
    reject("Field copy tag already in use", [&] { request(3); });
    require(request(2) == &slots[1], "Consumed tag and slot may be reused");
}
// The imports of a frame follow the acceptance of the queue. A failed presentation can follow a submission that was
// accepted, and must not free what that work reads.
void retirement() {
    using enum rhi::QueueState;
    constexpr rhi::Domain domain{4, 9};
    passes::FrameImports slot;
    auto& field = slot.field;
    const auto record = [&] {
        field.begin(domain);
        field.retain(rhi::Import<rhi::Buffer>{{{domain, 0, 1}}, 42});
        field.seal();
    };
    const auto refuse = [](const char* reason, auto action) {
        try {
            action();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error(reason);
    };
    slot.submitting(); // A frame without a field.
    slot.submitted(1);
    slot.retire([](auto) { return false; });
    field.begin(domain);
    refuse("An unsealed field joined the final submission", [&] { slot.submitting(); });
    require(field.abandon(), "An unsealed field stayed");
    {
        passes::FrameImports::Recording attempt{slot};
        record();
    }
    require(field.state() == idle, "An abandoned frame kept its imports");
    record();
    slot.submitting();
    slot.rejected();
    require(!field.size(), "A rejected submission left imports pinned");
    {
        passes::FrameImports::Recording attempt{slot};
        record();
        slot.submitting();
        slot.submitted(11);
        slot.rejected(); // A presentation error cannot reject the accepted list.
    }
    refuse("Imports were released before the fence", [&] { slot.retire([](auto serial) { return serial < 11; }); });
    require(field.size() == 1, "A failed presentation cancelled accepted imports");
    slot.retire([](auto serial) { return serial == 11; });
    record();
    slot.submitting();
    slot.submitted(21);
    slot.finished(21, true);
    require(!field.size(), "The callback of a browser failed to retire resources");
    record();
    slot.submitting();
    slot.submitted(21);
    slot.finished(21, true);
    require(field.state() == uncertain && field.size() == 1, "A repeated ticket released imports");
    field.queueDestroyed(domain);
    record();
    slot.submitting();
    slot.submitted(22);
    slot.finished(22, false);
    slot.rejected();
    require(field.state() == uncertain && field.size() == 1, "A late error recycled resources");
}
} // namespace

int main() try {
    retirement();
    for (auto mode : {Policy::retainAfterResolve, Policy::resetBeforeResolve, Policy::implicitBeforeResolve}) {
        ordinary(mode);
        fieldGraph(mode);
        compute(mode);
        graphCompute(mode);
    }
    limits();
    reuse();
    fragmented();
    ownership();
    tags();
    std::cout << "Field schedules, graph ranges, bindings and copy slots passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
