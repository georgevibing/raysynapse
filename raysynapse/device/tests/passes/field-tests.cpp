// SPDX-License-Identifier: MIT
#include "../../passes/field-simulation.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>

namespace {
using namespace raysynapse::gpu;
namespace fp = passes::field;
using test::Recorded;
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

void ordinary() {
    constexpr FieldProgram program{1, 257};
    fp::Schedule owner(program);
    const auto record = [&](const FieldFrame& frame) {
        return owner.prepare(frame, frame.copy.tag ? std::optional{0u} : std::nullopt);
    };
    auto off = record({});
    require(!off.upload && off.steps.empty() && !off.clearStates && !owner.started(), "A field starts with zeros and nothing to do");
    owner.submitted(off);
    require(owner.started(), "The queue took a frame");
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
    owner.check(step);
    owner.submitted(step);
    require(owner.read() == 1, "Source committed on acceptance");
    auto bypass = record({});
    require(!bypass.upload && !bypass.clearStates && bypass.result == 1 && bypass.steps.empty() && bypass.compiled().order.empty() &&
                bypass.compiled().objects.size() == bypass.buffers,
            "Inactive frame preserves state");
    owner.submitted(bypass);
    auto abandoned = record({values, 1, false, {}, {122, 7, 2}});
    auto pause = record({values, 0, false, {}, {123, 251, 6}});
    require(!owner.submitted(abandoned).tag, "A superseded copy reserves nothing");
    require(owner.read() == 1 && pause.steps.empty() && pause.result == 1 && pause.copy.tag == 123 &&
                pause.compiled().order.size() == 3,
            "Paused copy must use last submitted source");
    constexpr auto copyIndex = 1u, resolveIndex = 2u;
    require(std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.after == copyIndex && edge.resource == 1 &&
                       edge.destination.access == graph::Access::copySource &&
                       std::get<rhi::ByteRange>(edge.range) == rhi::ByteRange{251 * 16, 6 * 16};
            }), "Copy of exact source records at the preserved boundary");
    require(std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.before == 0 && edge.after == resolveIndex && edge.resource == pause.buffers &&
                       edge.destination.stage == graph::Stage::fragment &&
                       edge.destination.access == graph::Access::storageRead;
            }), "An active pause still reads freshly uploaded inputs");
    constexpr auto trailer = 4u;
    require(pause.copySlot == 0u && std::ranges::any_of(pause.compiled().edges, [&](const auto& edge) {
                return edge.after == copyIndex && edge.resource == pause.buffers + 1 &&
                       edge.destination.access == graph::Access::copyTarget &&
                       std::get<rhi::ByteRange>(edge.range) == rhi::ByteRange{0, 6 * 16 + trailer};
            }), "Declare the reserved readback prefix including the receipt");
    const graph::State readable{graph::Stage::fragment, graph::Access::storageRead, graph::Layout::general};
    const graph::State copied{graph::Stage::transfer, graph::Access::copyTarget, graph::Layout::copyTarget};
    pause.compiled().requireReturn({pause.result, 0}, rhi::ByteRange{0, 257 * 16}, readable);
    pause.compiled().requireReturn({pause.buffers, 1}, rhi::ByteRange{0, 16}, readable);
    pause.compiled().requireReturn({pause.buffers + 1, 1}, rhi::ByteRange{0, 6 * 16 + trailer}, copied);
    reject("Incomplete returned range", [&] {
        pause.compiled().requireReturn({pause.buffers + 1, 1}, rhi::ByteRange{0, 6 * 16 + trailer + 1}, copied);
    });
    const auto taken = owner.submitted(pause);
    require(taken.tag == 123 && taken.first == 251 && taken.count == 6, "The queue took another copy");
    require(!owner.submitted(pause).tag, "A repeated notification resurrected a copy");
    auto reset = record({values, 0, true, {}, {124, 0, 1}});
    require(reset.clearStates && reset.steps.empty() && reset.start == 1 &&
                reset.result == reset.start && reset.buffers == 2,
            "A reset clears both states, so the source stays");
    require(owner.submitted(reset).tag == 124 && !owner.submitted(reset).tag, "Accept one copy once");
    auto limit = record({values, FieldFrame::maxSteps});
    require(limit.steps.size() == 64 && limit.result == reset.start, "64 alternating updates");
}

void fieldGraph() {
    constexpr FieldProgram program{1, 65, true};
    fp::Schedule owner(program);
    owner.submitted(owner.prepare({}));
    const FieldRange read[]{{0, 65}}, write[]{{4, 2, FieldAccess::write}}, add[]{{3, 4, FieldAccess::atomic}};
    const unsigned first[]{0}, second[]{1}, third[]{2};
    FieldNode nodes[]{{4, 1, read, second}, {4, 64, add, third}, {4, 65, write}};
    FieldFrame frame{values, 1, true, nodes, {61, 2, 6}};
    const auto record = [&] {
        return owner.prepare(frame, frame.copy.tag ? std::optional{1u} : std::nullopt);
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
    fp::Schedule owner({1, 257});
    const auto record = [&](const FieldFrame& frame, std::optional<unsigned> slot = {}) {
        return owner.prepare(frame, slot);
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
    reject("Stale or foreign field recording", [&] { owner.check(even); });
    changed[0].x = std::numeric_limits<float>::quiet_NaN();
    reject("Field inputs must be finite", [&] { record({changed}); });
    reject("Stale or foreign field recording", [&] { owner.check(again); });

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
    constexpr FieldProgram program{1, 1024, true};
    fp::Schedule owner(program);
    owner.submitted(owner.prepare({}));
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
        return owner.prepare({values, 1, true, nodes});
    };
    const auto plan = record();
    const auto& graph = plan.compiled();
    require(graph.versions.size() == 419 && plan.steps.size() == 64,
            "384 writes and 32 atomic bindings each publish one version, plus the inputs, a clear and what was there");
    std::uint64_t bytes = 0;
    for (const auto& item : graph.returned)
        if (item.version.resource == 0) {
            require(item.version.number == 417 && item.initialized, "Full arena returned from the final atomic");
            bytes += std::get<rhi::ByteRange>(item.range).size;
        }
    require(bytes == 1024 * 16, "Complete arena coverage after 769 input intervals");
    require(&record().compiled() == &graph, "Repeated graph reuses immutable storage");
    const auto copy = [&](unsigned i) {
        auto p = owner.prepare({values, 1, true, nodes, {i + 1, 0, 16}}, i % FieldCopy::slots);
        owner.check(p);
        owner.submitted(p);
        return p;
    };
    const auto initial = copy(0);
    for (unsigned i = 1; i < 32; ++i) {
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
    for (const auto wrong : {FieldProgram{0, 1}, FieldProgram{1, 0}, FieldProgram{FieldProgram::maxRecords + 1, 1}, FieldProgram{1, FieldProgram::maxRecords + 1}})
        reject("Invalid field program", [&] { fp::Schedule refused(wrong); });
    constexpr FieldProgram program{1, FieldProgram::maxRecords, true};
    fp::Schedule owner(program);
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
        (void)owner.prepare(frame);
    });
    frame.passes = frame.passes.first(FieldFrame::maxSteps);
    const auto plan = owner.prepare(frame);
    require(plan.steps.size() == 64 && plan.steps.back().groups == 65535 && plan.steps.back().node == 63,
            "Repeated dependent dispatches with unchanged bindings and maximum lane count");
}

void ownership() {
    fp::Schedule owner({1, 64}), other({1, 64});
    constexpr auto stale = "Stale or foreign field recording";
    const auto dropped = owner.prepare({values});
    const auto current = owner.prepare({values});
    require(!owner.started() && owner.read() == 0, "Dropped first draw cannot start the field");
    reject(stale, [&] { owner.check(dropped); });
    const auto foreign = other.prepare({values});
    reject(stale, [&] { other.check(current); });
    owner.submitted(foreign);
    require(!owner.read() && !owner.started(), "Foreign acceptance");
    owner.check(current);
    owner.submitted(current);
    reject(stale, [&] { owner.check(current); });
    require(owner.read() == 1, "The accepted step is the source");

    const auto pause = owner.prepare({values, 0, true, {}, {21, 60, 2}}, 2);
    const auto altered = [&](auto change) {
        auto wrong = pause;
        change(wrong);
        reject(stale, [&] { owner.check(wrong); });
        owner.check(pause);
    };
    altered([](auto& work) { work.copy.first = UINT32_MAX; });
    altered([](auto& work) { ++work.copy.count; });
    altered([](auto& work) { ++work.copy.tag; });
    altered([](auto& work) { work.copySlot = 1u; });
    altered([](auto& work) { work.clearStates = !work.clearStates; });
    altered([](auto& work) { work.upload = !work.upload; });
    altered([](auto& work) { work.start = 1 - work.start; });
    altered([](auto& work) { work.result = 1 - work.result; });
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

// A field on the stand-in, as an adapter plays it.
struct Host {
    using Work = Recorded::Recorder::Work;
    Recorded gpu;
    fp::Simulation<Recorded> field;
    explicit Host(FieldProgram program) : field(gpu, program) {}
    [[nodiscard]] int inputs() const { return field.shown(gpu, 0)[0].id; }
    [[nodiscard]] int state(unsigned i) const { return field.shown(gpu, i)[1].id; }
    auto& item(int id) { return gpu.world->items.at(id); }
    // The list of a view. Its resolve reads the inputs and the state of this frame.
    std::vector<Work> record(const FieldFrame& frame) {
        field.prepare(gpu, frame);
        Recorded::Recorder recorder(gpu);
        field.record(gpu, recorder);
        recorder.done();
        require(!gpu.world->reopened, "A state goes on from where the list left it");
        for (const auto& source : field.shown(gpu, field.result())) {
            auto& shown = item(source.id);
            require(shown.alive && shown.written() && shown.rests() && shown.parts[0].dirty.empty(), "The resolve reads what is not ready");
            gpu.world->use(shown);
        }
        require(recorder.labels == std::vector<std::string>{"Field"}, "A field has one scope");
        return recorder.work;
    }
    void sent() { field.submitted(), gpu.next(); }
    std::vector<Work> play(const FieldFrame& frame) {
        auto work = record(frame);
        sent();
        return work;
    }
    // What a poll finds: 1 for the records, 0 while they are on their way, -1 for a mistake of the host and -2 for a fault.
    int poll(std::uint64_t tag, std::span<glm::vec4> to) {
        const std::vector before(to.begin(), to.end());
        try {
            if (field.poll(gpu, tag, to))
                return 1;
        } catch (const std::invalid_argument&) {
            require(std::ranges::equal(before, to), "A refused poll wrote records");
            return -1;
        } catch (const std::runtime_error&) {
            require(std::ranges::equal(before, to), "A failed poll wrote records");
            return -2;
        }
        require(std::ranges::equal(before, to), "An early poll wrote records");
        return 0;
    }
    bool confirmed() {
        try {
            field.confirm(gpu);
            return true;
        } catch (const std::runtime_error&) {
            return false;
        }
    }
};
std::vector<std::string> names(const std::vector<Host::Work>& work) {
    std::vector<std::string> all;
    for (const auto& step : work)
        all.push_back(step.kernel);
    return all;
}
using Names = std::vector<std::string>;
// Where the records of a frame went, and what the graphics card then has there. The receipt behind them stays.
int snapshot(const std::vector<Host::Work>& work) {
    require(work.size() > 1 && work.back().kernel == "copy" && work[work.size() - 2].writes == work.back().writes, "A snapshot has records and a receipt");
    return work.back().writes[0];
}
void hold(Host& host, int buffer, std::span<const glm::vec4> records) {
    std::ranges::copy(std::as_bytes(records), host.item(buffer).constants.begin());
}

void steps() {
    Host host({1, 257});
    auto& gpu = host.gpu;
    const auto first = host.record({values, 3, false, {}, {7, 251, 6}});
    require(names(first) == Names{"zero", "zero", "zero", "zero", "load", "field-step", "field-step", "field-step", "copy", "copy"},
            "Zeros, inputs, steps and the snapshot in this order");
    require(first[4].writes == std::vector{host.inputs()} && first[4].pieces.size() == 1 && first[4].pieces[0].bytes.size() == 16, "The inputs of the host");
    for (unsigned i = 0; i < 3; ++i) {
        const auto& step = first[5 + i];
        require(step.reads.size() == 3 && step.reads[1] == host.inputs() && step.reads[2] == host.state(i & 1) &&
                    step.writes == std::vector{host.state(1 - (i & 1))} && step.groups == rhi::Groups{5} &&
                    step.block<detail::FieldDispatch>().words == std::array<unsigned, 4>{1, 257, i, 3},
                "Each step reads the result of the one before, with constants of its own");
    }
    const auto& records = first[8];
    const auto& receipt = first[9];
    require(records.reads == std::vector{host.state(1)} && records.regions == std::vector{rhi::CopyRegion{251 * 16, 0, 96}}, "The records of the last state");
    require(receipt.reads == std::vector{first[5].reads[0]} && receipt.regions == std::vector{rhi::CopyRegion{sizeof(detail::FieldDispatch), 96, 4}},
            "The receipt comes from the constants of the same list");
    require(host.field.lasting(), "Steps stay");
    host.sent();
    const auto second = host.play({values});
    require(names(second) == Names{"load", "field-step"} && second[1].reads[2] == host.state(1) && second[1].writes == std::vector{host.state(0)},
            "The next frame starts from the last state");

    // A pause shows new inputs over the same state, and a bypass does nothing.
    const auto pause = host.record({values, 0});
    require(names(pause) == Names{"load"} && !host.field.lasting() && host.field.result() == 0, "A pause only takes new inputs");
    host.sent();
    require(host.record({}).empty() && !host.field.lasting(), "A bypass costs nothing");
    host.sent();
    // Tables and memory settle.
    for (unsigned i = 0; i < 12; ++i)
        host.play({values});
    const auto fills = gpu.fills;
    const auto made = gpu.world->made;
    for (unsigned i = 0; i < 12; ++i)
        host.play({values});
    require(gpu.fills == fills && gpu.world->made == made && !gpu.waits, "A steady field makes, binds and waits for nothing");
}

void clears() {
    constexpr auto page = (1u << 20) / 16;
    Host host({1, 2 * page + 3});
    host.play({values});
    const auto reset = host.record({values, 2, true});
    require(names(reset) == Names{"load", "load", "load", "field-step", "field-step"}, "A reset clears both states before the steps");
    for (unsigned i = 0; i < 2; ++i) {
        const auto& clear = reset[1 + i];
        require(clear.writes == std::vector{host.state(i)} && clear.pieces.size() == 3 && clear.pieces[1].at == 1u << 20 && clear.pieces[2].size == 48 &&
                    host.item(clear.reads[0]).zeroed, "Zeros reach the end of a state");
    }
    require(reset[3].reads[2] == host.state(1) && host.field.lasting(), "The source stays");
    host.sent();
    require(host.play({values, 0, true}).size() == 3, "A reset without steps");
    require(names(host.play({values})) == Names{"load", "field-step"}, "A reset is for one frame");
}

void arena() {
    Host host({1, 65, true});
    const FieldRange read[]{{0, 65}}, write[]{{4, 2, FieldAccess::write}}, add[]{{3, 4, FieldAccess::atomic}};
    const unsigned second[]{1}, third[]{2};
    const FieldNode nodes[]{{4, 1, read, second}, {4, 64, add, third}, {4, 65, write}};
    const FieldFrame frame{values, 1, false, nodes, {61, 2, 6}};
    const auto packed = detail::fieldSchedule({1, 65, true}, frame);
    for (const bool reset : {false, true}) {
        auto next = frame;
        next.reset = reset, next.copy.tag += reset;
        const auto work = host.play(next);
        require(names(work) == (reset ? Names{"load", "load", "field-graph", "field-graph", "field-graph", "copy", "copy"}
                                      : Names{"zero", "zero", "zero", "load", "field-graph", "field-graph", "field-graph", "copy", "copy"}),
                "A graph works in one state");
        for (unsigned i = 0; i < 3; ++i) {
            const auto& step = work[(reset ? 2 : 4) + i];
            const auto sent = step.block<detail::FieldDispatch>();
            require(step.reads == std::vector{step.reads[0], host.inputs(), host.state(0)} && step.writes == std::vector{host.state(0)} &&
                        step.groups == rhi::Groups{i ? 1u : 2u} && !std::memcmp(&sent, &packed[i], sizeof(sent)),
                    "Nodes in the order of their dependencies, with constants of their own");
        }
    }
    require(host.field.buffers() == 1 && !host.gpu.waits, "One state is enough");
}

// A camera that has to wait, a list that fails and a picture that fails after the queue has the list.
void lost() {
    Host host({1, 64});
    const FieldFrame frame{values, 1, false, {}, {5, 0, 2}};
    std::array<glm::vec4, 2> to{glm::vec4(-1), glm::vec4(-1)};
    host.record(frame), host.gpu.abandon();
    require(host.poll(5, to) == -1, "A lost frame published its snapshot");
    const auto again = host.record(frame);
    require(std::ranges::count(names(again), "zero") == 4 && again[5].reads[2] == host.state(0), "The first frame starts again, with the same tag");
    host.field.submitted(), host.field.submitted(); // A failed presentation reports nothing else.
    host.gpu.next();
    require(host.poll(5, to) == 1, "The queue took this frame");
    const auto after = host.record({values});
    require(names(after) == Names{"load", "field-step"} && after[1].reads[2] == host.state(1), "An accepted step counts once, whatever its picture did");
    host.gpu.abandon();
    require(host.play({values})[1].reads[2] == host.state(1), "A lost step changed the state");
    // An earlier view submits a part of the work without the field, and the host asks again.
    host.field.prepare(host.gpu, {values, 1, false, {}, {6, 0, 2}});
    host.field.submitted();
    host.gpu.next();
    require(host.poll(6, to) == -1 && host.play({values})[1].reads[2] == host.state(0), "A step that nobody recorded was published");
    // A mistake ends the plan before it.
    host.field.prepare(host.gpu, {values});
    std::array wrong{glm::vec4(1), glm::vec4(2)};
    reject("Field input count must match Quality::field.inputs", [&] { host.field.prepare(host.gpu, {wrong}); });
    Recorded::Recorder recorder(host.gpu);
    reject("Stale or foreign field recording", [&] { host.field.record(host.gpu, recorder); });
    host.field.submitted();
    require(recorder.work.empty() && host.play({values})[1].reads[2] == host.state(1), "A refused frame left work behind");
    require(!host.gpu.waits, "A lost frame waited");
}

void snapshots() {
    Host host({1, 4096});
    auto& gpu = host.gpu;
    const std::array records{glm::vec4(1, 2, 3, 4), glm::vec4(5, 6, 7, 8)};
    const std::array nothing{glm::vec4(-1), glm::vec4(-1)};
    auto to = nothing;
    const auto ask = [&](std::uint64_t tag, unsigned count = 2) { return FieldFrame{values, 0, false, {}, {tag, 9, count}}; };
    require(host.poll(1, to) == -1, "Nothing was asked for");
    const auto first = snapshot(host.record(ask(1)));
    host.field.submitted();
    require(host.poll(1, to) == 0, "The graphics card still works on it");
    host.gpu.next();
    hold(host, first, records);
    const auto second = snapshot(host.play(ask(2))), third = snapshot(host.play(ask(3)));
    require(first != second && second != third && third != first, "Three snapshots can wait");
    reject("Poll a field copy before requesting another", [&] { host.record(ask(4)); });
    reject("Field copy tag already in use", [&] { host.record(ask(2)); });
    require(host.poll(1, std::span(to).first(1)) == -1 && host.confirmed(), "A wrong length takes nothing");
    require(host.poll(1, to) == 1 && to == records && host.poll(1, to) == -1, "The records come once");

    // The same memory serves again. More records need more of it, while older frames may still write there.
    require(snapshot(host.play(ask(1))) == first && host.poll(1, to) == 1, "A free slot keeps its memory");
    const auto alive = gpu.alive();
    gpu.refuse = 1;
    try {
        host.record(ask(1, 3000));
        throw std::logic_error("Memory appeared from nowhere");
    } catch (const std::runtime_error&) {
    }
    require(gpu.alive() == alive && snapshot(host.play(ask(1))) == first && host.poll(1, to) == 1, "A refusal changes nothing");
    const auto longer = snapshot(host.play(ask(1, 3000)));
    require(longer != first && host.item(first).alive && host.item(longer).bytes == 3000 * 16 + 4, "Memory went away under a frame");
    for (unsigned i = 0; i < Recorded::flights + 1; ++i)
        host.play({values});
    std::vector<glm::vec4> all(3000);
    require(!host.item(first).alive && gpu.alive() == alive && host.poll(1, all) == 1, "Old memory stayed");

    // The readback of a snapshot fails. The state of the field stays valid.
    require(host.poll(2, to) == 1, "The second one waited all the time");
    const auto gone = snapshot(host.play(ask(2)));
    to = nothing;
    gpu.lose(gone);
    require(host.confirmed() && host.poll(2, to) == -2 && to == nothing && host.confirmed() && host.poll(2, to) == -1, "A lost snapshot says so once");
    const auto fresh = snapshot(host.play(ask(2)));
    require(fresh != gone && host.poll(2, to) == 1, "A lost snapshot can be asked for again");

    // A browser took the list and dropped it later. What comes back is what an earlier one left there.
    for (const bool polled : {true, false}) {
        Host dropped({1, 4096});
        (void)dropped.play(ask(1));
        require(dropped.poll(1, to) == 1, "The first one ran");
        const auto last = snapshot(dropped.record(ask(1)));
        dropped.field.submitted();
        auto& bytes = dropped.item(last).constants;
        bytes.back() ^= std::byte(1);
        dropped.gpu.next();
        to = nothing;
        if (polled)
            require(dropped.poll(1, to) == -2 && to == nothing && dropped.poll(1, to) == -1, "A dropped list handed over old records");
        require(!dropped.confirmed() && !dropped.confirmed(), "The next frame builds on a state that nobody knows");
    }
    require(!gpu.waits, "A snapshot waited");
}

void release() {
    Recorded gpu;
    const auto world = gpu.world;
    for (int refuse = 1; refuse <= 4; ++refuse) {
        gpu.refuse = refuse;
        try {
            fp::Simulation<Recorded> field(gpu, {1, 64});
            throw std::logic_error("Memory appeared from nowhere");
        } catch (const std::runtime_error&) {
        }
        require(!gpu.alive(), "A refused field kept its memory");
    }
    {
        Host host({1, 64});
        const auto kept = host.gpu.world;
        host.play({values, 1, false, {}, {1, 0, 1}});
        require(host.gpu.alive() == 1 + 1 + 2 + long(Recorded::flights) + 1, "Inputs, zeros, states, constants and a snapshot");
    }
    reject("Invalid field program", [&] { fp::Simulation<Recorded> field(gpu, {}); });
    require(!gpu.alive(), "A field that is off has memory");
}
} // namespace

int main() try {
    ordinary();
    fieldGraph();
    limits();
    reuse();
    fragmented();
    ownership();
    tags();
    steps();
    clears();
    arena();
    lost();
    snapshots();
    release();
    std::cout << "Field schedules, graph ranges, steps, lost frames and snapshots passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
