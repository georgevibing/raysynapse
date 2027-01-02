// SPDX-License-Identifier: MIT
#include "../../rhi/compute.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu::rhi;
using enum BindingAccess;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Action>
void reject(Action action) {
    try {
        action();
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("Invalid compute work accepted");
}

constexpr Domain testDomain{1, 2};
template<class Ref>
constexpr Import<Ref> resource(unsigned slot, unsigned object, unsigned allocation = 0) {
    return {Ref{{testDomain, slot, 1}}, object, allocation};
}

struct Work {
    std::array<BindingSlot, 5> slots{{{0, uniform}, {1, sample, 9}, {2, store, 9}, {3, sampler}, {4, storageReadWrite}}};
    std::array<Binding, 5> bindings{{
        {0, uniform, BufferBinding{resource<Buffer>(0, 100), {0, 32}, 128}},
        {1, sample, ImageBinding{resource<View>(0, 100, 500), {0, 1}, 9, 2}},
        {2, store, ImageBinding{resource<View>(1, 101, 500), {1, 1}, 9, 2}},
        {3, sampler, resource<Sampler>(0, 122)},
        {4, storageReadWrite, BufferBinding{resource<Buffer>(0, 100), {32, 96}, 128}},
    }};
    ComputeProgram program{resource<Compute>(0, 333), {resource<BindingLayout>(0, 200), slots, 4}, "step"};
    DescriptorTable table{resource<BindingSet>(0, 210), program.layout.layout, bindings};
    Groups count{2, 1, 1};
    unsigned bytes = 4;
};

void preflight() {
    unsigned called = 0;
    auto emit = [&](const Dispatch&) { ++called; };
    const auto rejected = [&](auto mutate) {
        Work first, last;
        Lease<12> lease;
        lease.begin(testDomain);
        std::array<Dispatch, 2> scratch;
        ComputeEncoder commands(testDomain, scratch, {2, 3, 4});
        commands.dispatch(lease, first.program, first.table, first.count, first.bytes);
        mutate(last);
        reject([&] { commands.dispatch(lease, last.program, last.table, last.count, last.bytes); });
        lease.seal();
        reject([&] { commands.record(lease, emit); });
        require(!called && lease.abandon(), "A refused command emitted its valid prefix");
    };
    rejected([](Work& w) { w.count.x = 0; });
    rejected([](Work& w) { w.count.z = 5; });
    rejected([](Work& w) { w.bytes = 8; });
    rejected([](Work& w) { w.program.shader = {}; });
    rejected([](Work& w) { w.program.pipeline.object = 0; });
    rejected([](Work& w) { w.program.pipeline.handle.id.domain.epoch++; });
    rejected([](Work& w) { w.table.layout.handle.id.generation++; });
    rejected([](Work& w) { w.table.table.handle.id.domain.device++; });
    rejected([](Work& w) { w.table.bindings = w.table.bindings.first(4); });
    rejected([](Work& w) { w.slots[2].slot = w.bindings[2].slot = 1; });
    rejected([](Work& w) { w.slots[4].access = storageRead; });
    rejected([](Work& w) { w.slots[2].format = 1; });
    rejected([](Work& w) { std::get<ImageBinding>(w.bindings[2].resource).range.firstMip = 0; });
    rejected([](Work& w) { std::get<ImageBinding>(w.bindings[2].resource).range.layerCount = 2; });
    rejected([](Work& w) { std::get<BufferBinding>(w.bindings[4].resource).range.offset = 31; });
    rejected([](Work& w) { std::get<BufferBinding>(w.bindings[4].resource).range.size = UINT64_MAX; });
    rejected([](Work& w) { std::get<BufferBinding>(w.bindings[4].resource).buffer.allocation = 500; });
    rejected([](Work& w) { std::get<Import<Sampler>>(w.bindings[3].resource).handle.id.generation++; });
}

void recording() {
    Lease<12> lease;
    Work work;
    std::array<Dispatch, 2> scratch;
    lease.begin(testDomain);
    ComputeEncoder commands(testDomain, scratch);
    unsigned called = 0;
    auto emit = [&](const Dispatch& command) {
        require(command.pipeline == work.program.pipeline && command.table == work.table.table &&
                    command.layout == work.table.layout && command.bindings.size() == 5 &&
                    command.groups == (called ? Groups{1, 2} : Groups{2, 1}),
                "Wrong program, bindings or dispatch count");
        ++called;
    };
    commands.dispatch(lease, work.program, work.table, {2, 1}, 4);
    commands.dispatch(lease, work.program, work.table, {1, 2}, 4);
    reject([&] { commands.record(lease, emit); });
    lease.seal();
    require(lease.size() == 7, "Repeated work retained duplicate handles");
    auto& view = std::get<ImageBinding>(work.bindings[1].resource).view;
    ++view.handle.id.generation;
    reject([&] { commands.record(lease, emit); });
    require(!called, "A stale view reached a native sink");
    --view.handle.id.generation;
    commands.record(lease, emit);
    reject([&] { commands.record(lease, emit); });
    require(called == 2, "Repeated dispatch was lost or replayed");
    lease.submitting();
    require(lease.submitted({testDomain, 12}) && !lease.abandon() && !lease.complete({testDomain, 11}) &&
                lease.complete({testDomain, 12}), "Imported bindings retired before their fence");
    lease.begin(testDomain);
    ComputeEncoder retry(testDomain, scratch);
    retry.dispatch(lease, work.program, work.table, {1}, 4);
    lease.seal();
    reject([&] { retry.record(lease, [](const Dispatch&) { throw std::logic_error("Native refusal"); }); });
    reject([&] { retry.record(lease, emit); });
    require(lease.abandon(), "Rejected encoding retained a stale recording");
}
} // namespace

int main() try {
    preflight();
    recording();
    std::cout << "Compute layout, bindings, dispatch and retirement checks passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
