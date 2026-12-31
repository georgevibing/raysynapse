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
const d3d12::DrawSources views{.object = 0, .materials = 1, .beside = 2, .slot = 3, .triangles = {triangles}, .numbers = {numbers},
                                 .expected = {expected}, .counted = {counted}, .tested = {signature(1)},
                                 .collected = {collected}, .gathered = {signature(2)}};

bool layers = false; // The last material shows its clusters.
bool dressed = false; // Something stands beside the maps.
d3d12::DrawWords asked; // By the pass.

struct Commands {
    const test::DrawLists& lists;
    const hidden::Plan& plan = lists.plan;
    test::Calls calls{};
    UINT64 state = 0, table = 0, beside = 0, indices = triangles, objects = numbers;
    unsigned object = ~0u, commands = 0;
    d3d12::DrawWords now{};

    void SetPipelineState(ID3D12PipelineState* next) { state = reinterpret_cast<UINT64>(next), ++calls.programs; }
    void SetGraphicsRootDescriptorTable(UINT root, D3D12_GPU_DESCRIPTOR_HANDLE next) {
        require(root == views.materials || root == views.beside, "The table of another parameter");
        root == views.beside ? (beside = next.ptr, ++calls.beside) : (table = next.ptr, ++calls.tables);
    }
    void SetGraphicsRoot32BitConstant(UINT root, UINT value, UINT offset) {
        require(root == views.object && !offset, "The constant of another parameter");
        object = value, ++calls.constants;
    }
    void SetGraphicsRoot32BitConstants(UINT root, UINT many, const void* values, UINT offset) {
        require(root == views.object && many == 2 && offset == 1, "The words of another parameter");
        now = *static_cast<const d3d12::DrawWords*>(values), ++calls.constants;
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
            ready(lists.stands(offset), by == views.gathered.signature);
        }
        ++calls.indirect;
    }
    void OMSetStencilRef(UINT) const { require(commands == plan.commands.size(), "A counted draw waits for another stencil number"); }
    void ready(unsigned drawn, bool collects) const {
        lists.fits(drawn, state, table, collects);
        if (dressed)
            lists.fitsBeside(drawn, beside);
        require(now == d3d12::DrawWords{asked.cutDone, asked.points | (layers && drawn == 10 ? 2u : 0u)}, "A draw has the words of another");
        require(indices == (collects ? collected : triangles), "The wrong triangles are bound");
    }
    void done() const {
        require(indices == triangles && objects == numbers, "A list has to leave what the frame binds only once");
        require(commands == plan.commands.size(), "A counted draw was left out");
    }
};

rhi::Surface<d3d12::SceneRecorder<Commands>> surface(unsigned material, bool gathered) {
    if (material == test::DrawLists::missing)
        return {};
    return {{program(test::DrawLists::program(material, gathered)), {asked.cutDone, asked.points | (layers && gathered && material == 5 ? 2u : 0u)}},
            {{test::DrawLists::table(material, gathered)}, {dressed ? test::DrawLists::beside(material) : 0}}};
}

test::Calls count(test::DrawLists& lists, std::span<const unsigned> ids, bool tests, bool collects) {
    Commands list{lists};
    d3d12::Carried carried;
    d3d12::SceneRecorder to(list, views, carried);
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
    d3d12::Carried carried;
    d3d12::SceneRecorder to(marks, views, carried);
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
    require(count(lists, lists.with(), false, true).constants == 6, "Clusters that show themselves say so once");
    // A depth pass and the shading behind it: terrain between surfaces that find something else beside their maps.
    dressed = true;
    Commands view{lists, lists.plan, {}, 0, 0, test::DrawLists::beside(0)}; // The pass binds that with the root signature.
    d3d12::Carried left{.beside = {view.beside}};
    const auto pass = [&](d3d12::DrawWords next) {
        asked = next, view.calls = {};
        for (const auto& run : lists.runs) {
            d3d12::SceneRecorder each(view, views, left);
            lists.record(each, run, surface, false, true);
        }
        view.done();
        return view.calls;
    };
    require(pass({}) == test::Calls{.programs = 4, .tables = 5, .beside = 3, .indices = 4, .constants = 6, .draws = 5, .indirect = 4},
            "Terrain between other surfaces");
    require(pass({1, 1}).constants == 7, "The words of a pass go in one call, and those of the clusters beside them");
    std::cout << "Direct3D 12 scene draws: calls and state\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
