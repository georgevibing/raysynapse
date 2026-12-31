// SPDX-License-Identifier: MIT
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "draws.hpp"
#include "../tests/passes/draw-lists.hpp"
#include <iostream>

// Counts the commands of SceneRecorder without a graphics card, and refuses a draw whose state does not fit.
namespace {
using namespace engine::gpu;
using test::require;

const auto program = [](UINT64 id) { return reinterpret_cast<ID3D12PipelineState*>(id); };
const auto signature = [](UINT64 id) { return reinterpret_cast<ID3D12CommandSignature*>(id); };
enum Address : UINT64 { triangles = 1, collected, numbers, expected, counted };
const d3d12::DrawSources views{.object = 0, .materials = 1, .slot = 3, .flags = 4, .triangles = {triangles}, .numbers = {numbers},
                                 .expected = {expected}, .counted = {counted}, .tested = {signature(1)},
                                 .collected = {collected}, .gathered = {signature(2)}};

bool layers = false; // The last material shows its clusters.

struct Commands {
    const test::DrawLists& lists;
    const hidden::Plan& plan = lists.plan;
    test::Calls calls{};
    UINT64 state = 0, table = 0, indices = triangles, objects = numbers;
    unsigned object = ~0u, commands = 0, flags = views.flags;

    void SetPipelineState(ID3D12PipelineState* next) { state = reinterpret_cast<UINT64>(next), ++calls.programs; }
    void SetGraphicsRootDescriptorTable(UINT root, D3D12_GPU_DESCRIPTOR_HANDLE next) {
        require(root == views.materials, "The table of another parameter");
        table = next.ptr, ++calls.tables;
    }
    void SetGraphicsRoot32BitConstant(UINT root, UINT value, UINT offset) {
        require(root == views.object && (!offset || offset == 2), "The constant of another parameter");
        (offset ? flags : object) = value, ++calls.constants;
    }
    void IASetVertexBuffers(UINT slot, UINT many, const D3D12_VERTEX_BUFFER_VIEW* view) {
        require(slot == views.slot && many == 1, "Another vertex buffer");
        objects = view->BufferLocation, ++calls.numbers;
    }
    void IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW* view) { indices = view->BufferLocation, ++calls.indices; }
    void DrawIndexedInstanced(UINT count, UINT copies, UINT first, INT vertex, UINT base) {
        ready(object, false);
        require(count == 300 && first % 300 == 0 && !vertex, "Other triangles");
        require(objects == numbers ? base == object : objects == expected && plan.list.at(base) >= object && base + copies <= plan.list.size(),
                "A draw takes the wrong numbers");
        ++calls.draws;
    }
    void ExecuteIndirect(ID3D12CommandSignature* by, UINT many, ID3D12Resource*, UINT64 offset, ID3D12Resource*, UINT64) {
        const bool tests = by == views.tested.signature;
        if (tests) {
            for (unsigned i = 0; i < many; ++i)
                ready(plan.commands.at(commands + i).first, false);
            require(objects == counted, "A counted draw takes the wrong numbers");
            require(offset == 20ull * commands, "A command was left out or drawn twice");
            commands += many;
        } else {
            const auto stands = lists.stands(offset);
            ready(stands, by == views.gathered.signature);
            require(flags == (layers && stands == 10 ? 6u : 4u), "The clusters show in another way");
        }
        ++calls.indirect;
    }
    void OMSetStencilRef(UINT) const { require(commands == plan.commands.size(), "A counted draw waits for another stencil number"); }
    void ready(unsigned drawn, bool collects) const {
        lists.fits(drawn, state, table, collects);
        require(collects || flags == views.flags, "An ordinary draw has the flag of clusters");
        require(indices == (collects ? collected : triangles), "The wrong triangles are bound");
    }
    void done() const {
        require(indices == triangles && objects == numbers && flags == views.flags, "A list has to leave what the frame binds only once");
        require(commands == plan.commands.size(), "A counted draw was left out");
    }
};

rhi::Surface<d3d12::SceneRecorder<Commands>> surface(unsigned material, bool gathered) {
    if (material == test::DrawLists::missing)
        return {};
    return {{program(test::DrawLists::program(material, gathered)), layers && gathered && material == 5}, {test::DrawLists::table(material, gathered)}};
}

test::Calls count(test::DrawLists& lists, std::span<const unsigned> ids, bool tests, bool collects) {
    Commands list{lists};
    d3d12::SceneRecorder to(list, views);
    lists.record(to, ids, surface, tests, collects);
    list.done();
    return list.calls;
}
} // namespace

int main() try {
    test::DrawLists lists;
    require(count(lists, lists.all, false, false) == test::Calls{.programs = 2, .tables = 3, .constants = 5, .draws = 5},
            "Direct draws");
    lists.test(hidden::FIRST, 0b0100'0101);
    require(count(lists, lists.all, true, false) ==
                test::Calls{.programs = 2, .tables = 3, .numbers = 2, .constants = 2, .draws = 2},
            "The first round of the object test");
    lists.plan.enter(hidden::SECOND);
    require(count(lists, lists.all, true, false) == test::Calls{.programs = 2, .tables = 3, .numbers = 2, .indirect = 3},
            "Counted draws of one material that follow each other go in one call");
    lists.test(hidden::SECOND, 0);
    Commands marks{lists};
    d3d12::SceneRecorder to(marks, views);
    for (UINT number = 1; const auto id : {0u, 3u}) {
        marks.OMSetStencilRef(number++);
        lists.record(to, std::array{id}, surface, true);
    }
    marks.done();
    require(marks.calls.indirect == 2 && marks.calls.programs == 1 && marks.calls.tables == 1, "Two lists of one pass bind once");
    lists.test(hidden::BOTH, 0b0100'0101);
    require(count(lists, lists.all, true, false) ==
                test::Calls{.programs = 2, .tables = 3, .numbers = 4, .constants = 1, .draws = 1, .indirect = 3},
            "Both rounds at once");
    lists.test(hidden::NONE, 0);
    lists.collect(clusters::Current::Rounds::both);
    require(count(lists, lists.with(), false, true) ==
                test::Calls{.programs = 4, .tables = 5, .indices = 2, .constants = 5, .draws = 5, .indirect = 4},
            "Clusters");
    layers = true;
    require(count(lists, lists.with(), false, true).constants == 7, "Clusters that show themselves say so once");
    std::cout << "Direct3D 12 scene draws: calls and state\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
