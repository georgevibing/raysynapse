// SPDX-License-Identifier: MIT
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "draws.hpp"
#include "../tests/passes/draw-lists.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>

// Counts the commands of SceneRecorder without a graphics card, and refuses a draw whose state does not fit.
namespace {
using namespace engine::gpu;
using test::require;

const auto program = [](UINT64 id) { return reinterpret_cast<ID3D12PipelineState*>(id); };
const auto signature = [](UINT64 id) { return reinterpret_cast<ID3D12CommandSignature*>(id); };
enum Address : UINT64 { triangles = 1, collected, numbers, expected, counted };
const d3d12::DrawSources views{.constants = 4, .object = 0, .materials = 1, .beside = 2, .slot = 3, .triangles = {triangles}, .numbers = {numbers},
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
    std::span<const std::byte> memory{}; // Of joined draws.
    std::vector<unsigned> drawn{};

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
        drawn.push_back(object);
        ++calls.draws;
    }
    void joined(UINT many, UINT64 offset) {
        for (UINT i = 0; i < many; ++i, offset += sizeof(cull::RootIndexed)) {
            require(offset + sizeof(cull::RootIndexed) <= memory.size(), "A command outside of the memory of the frame");
            cull::RootIndexed command{};
            std::memcpy(&command, memory.data() + offset, sizeof(command));
            ready(command.id, false);
            require(command.draw.indexCount == 300 && command.draw.firstIndex == 300 * command.id && !command.draw.baseVertex, "Other triangles");
            require(objects == numbers && command.draw.firstInstance == command.id && command.draw.instances == 1,
                    "A joined draw takes the wrong numbers");
            drawn.push_back(command.id);
        }
        object = ~0u; // Such a call leaves no number behind.
        ++calls.indirect;
    }
    void ExecuteIndirect(ID3D12CommandSignature* by, UINT many, ID3D12Resource*, UINT64 offset, ID3D12Resource*, UINT64) {
        if (by == signature(4))
            return joined(many, offset);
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

// The calls for a crowd with memory for `room` joined draws, and each of its objects drawn once.
test::Calls crowd(unsigned robots, bool grouped, std::size_t room) {
    test::DrawLists lists(robots);
    std::vector<std::byte> memory(room * sizeof(cull::RootIndexed));
    rhi::DrawMemory<cull::RootIndexed> commands(memory);
    auto from = views;
    from.joined = {signature(4), nullptr, sizeof(cull::RootIndexed)};
    from.room = &commands;
    Commands list{lists};
    list.memory = memory;
    d3d12::Carried carried;
    d3d12::SceneRecorder to(list, from, carried);
    passes::DrawOrder order;
    lists.record(to, grouped ? order.group(lists.all, lists.scene.draws, lists.scene) : std::span<const unsigned>(lists.all), surface);
    list.done();
    std::ranges::sort(list.drawn);
    require(list.drawn == lists.all, "An object of the crowd is lost or draws twice");
    return list.calls;
}
void crowds() {
    for (const unsigned robots : {1u, 7u, 127u}) {
        const test::Calls each{.programs = 8 * robots, .tables = 13 * robots, .constants = 17 * robots, .draws = 17 * robots};
        const test::Calls joined{.programs = 3, .tables = 5, .indirect = 5};
        require(crowd(robots, false, 0) == each, "Without memory each draw is a call of its own");
        require(crowd(robots, false, 17 * robots) == each, "A few draws that follow each other stay calls of their own");
        require(crowd(robots, true, 17 * robots) == (robots == 1 ? each : joined), "A crowd takes one call for each of its materials");
    }
    require(crowd(7, true, 20) == test::Calls{.programs = 3, .tables = 5, .constants = 99, .draws = 99, .indirect = 1},
            "What finds no place draws by itself");
    require(crowd(7, true, 7) == test::Calls{.programs = 3, .tables = 5, .constants = 119, .draws = 119}, "Memory for a few draws joins none");
}

// A list that knows what the programs of the scene find. Another root signature leaves no argument, and another heap no table.
struct Heap {
    UINT64 number;
    [[nodiscard]] ID3D12DescriptorHeap* get() const { return reinterpret_cast<ID3D12DescriptorHeap*>(number); }
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT index) const { return {number << 32 | index}; }
};
struct RootList {
    static constexpr UINT light = 5, sky = 6;
    ID3D12RootSignature* root = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    std::array<UINT64, 8> held{};
    bool geometry = false;
    unsigned calls = 0;

    void SetGraphicsRootSignature(ID3D12RootSignature* next) { root = next, held = {}, geometry = false, ++calls; }
    void SetDescriptorHeaps(UINT, ID3D12DescriptorHeap* const* next) {
        heap = *next, ++calls;
        for (const auto parameter : {views.materials, views.beside, sky})
            held[parameter] = 0;
    }
    void SetGraphicsRoot32BitConstants(UINT, UINT, const void*, UINT) { ++calls; }
    void SetGraphicsRootConstantBufferView(UINT parameter, UINT64 at) { held[parameter] = at, ++calls; }
    void SetGraphicsRootShaderResourceView(UINT parameter, UINT64 at) { held[parameter] = at, ++calls; }
    void SetGraphicsRootDescriptorTable(UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE at) { held[parameter] = at.ptr, ++calls; }
    // An effect. It says what it takes, unless it forgets that.
    void effect(d3d12::Taken& taken, bool draws, bool says = true) {
        ID3D12DescriptorHeap* const own = reinterpret_cast<ID3D12DescriptorHeap*>(99);
        SetDescriptorHeaps(1, &own);
        if (draws)
            SetGraphicsRootSignature(reinterpret_cast<ID3D12RootSignature*>(99));
        if (says)
            taken.tables = true, taken.roots |= draws;
        calls = 0;
    }
};
struct Vertices {
    void bind(RootList& list) const { list.geometry = true; }
};

void bindings() {
    const auto root = reinterpret_cast<ID3D12RootSignature*>(1);
    const Heap window{1}, monitor{2};
    d3d12::Taken taken;
    RootList list;
    d3d12::SceneBindings scene(list, root, views, window, taken);
    const Vertices vertices;
    const auto bind = [&](UINT64 constants, unsigned calls, const char* message) {
        list.calls = 0;
        scene.bind(constants, vertices);
        require(list.calls == calls, message);
    };
    const auto ready = [&](const Heap& heap, UINT64 constants, UINT64 light, UINT sky) {
        return list.root == root && list.heap == heap.get() && list.geometry && list.held[views.constants] == constants &&
               list.held[RootList::light] == light && list.held[RootList::sky] == heap.gpu(sky).ptr &&
               list.held[views.beside] == heap.gpu(7).ptr && scene.carried.beside.ptr == heap.gpu(7).ptr;
    };
    scene.view(RootList::light, 100);
    scene.table(RootList::sky, 3);
    scene.table(views.beside, 7);
    require(!list.calls, "An argument waits for the root signature");
    bind(10, 7, "The first pass binds everything");
    require(ready(window, 10, 100, 3), "The first pass");
    bind(10, 0, "A pass binds again what the list has");
    bind(11, 1, "Another view needs its constants alone");
    list.calls = 0;
    scene.table(RootList::sky, 4), scene.view(RootList::light, 100);
    require(list.calls == 1 && ready(window, 11, 100, 4), "A change goes to the list at once");
    list.effect(taken, false);
    scene.table(RootList::sky, 5), scene.view(RootList::light, 200);
    require(list.calls == 1, "A table waits for its heap, and the address of a buffer does not");
    scene.carried.beside = window.gpu(50); // Terrain drew last.
    bind(11, 3, "The heap and its tables are back");
    require(ready(window, 11, 200, 5), "After an effect that computes");
    list.effect(taken, true);
    scene.view(RootList::light, 300);
    require(!list.calls, "An address waits for the root signature");
    bind(12, 7, "Everything is back");
    require(ready(window, 12, 300, 5), "After an effect that draws");
    scene.tables(monitor);
    bind(12, 3, "The tables of another heap");
    require(ready(monitor, 12, 300, 5) && scene.at(9).ptr == monitor.gpu(9).ptr, "In another heap");
    scene.tables(monitor);
    bind(12, 0, "The same heap");
    // What this test is for: a step that takes something and does not say so.
    list.effect(taken, false, false);
    bind(12, 0, "Nobody said that something is gone");
    require(!ready(monitor, 12, 300, 5), "A lost heap has to show");
    scene.lost();
    bind(12, 7, "Whoever has no context says it here");
    require(ready(monitor, 12, 300, 5), "After a pass without a context");
}
} // namespace

int main() try {
    bindings();
    crowds();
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
    // Config::gpuCulling: the commands bring the number of their object, so they are longer, and nothing binds numbers.
    struct Named {
        unsigned calls = 0, draws = 0, binds = 0;
        void SetPipelineState(ID3D12PipelineState*) { ++binds; }
        void SetGraphicsRootDescriptorTable(UINT, D3D12_GPU_DESCRIPTOR_HANDLE) { ++binds; }
        void SetGraphicsRoot32BitConstant(UINT, UINT, UINT) { require(false, "A command brings its number"); }
        void SetGraphicsRoot32BitConstants(UINT, UINT, const void*, UINT) { require(false, "No words behind it"); }
        void IASetVertexBuffers(UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*) { require(false, "A command needs no numbers"); }
        void IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW*) { require(false, "Other triangles"); }
        void DrawIndexedInstanced(UINT, UINT, UINT, INT, UINT) { require(false, "The graphics card counts these"); }
        void ExecuteIndirect(ID3D12CommandSignature* by, UINT many, ID3D12Resource*, UINT64 offset, ID3D12Resource*, UINT64) {
            require(by == signature(3) && offset == sizeof(cull::RootIndexed) * draws, "A command was left out or drawn twice");
            draws += many, ++calls;
        }
    } named;
    cull::Plan ahead;
    require(ahead.build(lists.scene.draws, lists.all, true, lists.scene.draws.size()) && ahead.runs.size() > 1, "A list to cull");
    auto from = views;
    from.tested = {signature(3), nullptr, sizeof(cull::RootIndexed)};
    d3d12::Carried nothing;
    d3d12::SceneRecorder culled(named, from, nothing);
    passes::record(culled, ahead, [](unsigned material, bool, auto& surface) { surface = {{program(100 + material)}, {{200 + material}}}; });
    require(named.draws == ahead.commands.size() && named.calls == ahead.runs.size() && named.binds == 2 * ahead.runs.size(),
            "One call for all commands of a material");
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
