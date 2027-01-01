// SPDX-License-Identifier: MIT
#pragma once

#include "../cull.hpp"
#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "context.hpp"
#include <array>
#include <utility>

namespace engine::gpu::d3d12 {

// The buffers that the draws of a view read. Only what a view uses has to be there.
struct DrawSources {
    struct Commands {
        ID3D12CommandSignature* signature = nullptr;
        ID3D12Resource* arguments = nullptr;
        UINT64 stride = hidden::Storage::stride;
    };
    // Root parameters of the constants of the view, the draw, its material and what stands beside that, and the slot of the numbers.
    UINT constants, object, materials, beside, slot;
    // Geometry::bind left these on the list.
    D3D12_INDEX_BUFFER_VIEW triangles;
    D3D12_VERTEX_BUFFER_VIEW numbers;
    // passes::visibility::HiddenObjects, or passes::CullPass with commands that bring the object number.
    D3D12_VERTEX_BUFFER_VIEW expected{}, counted{};
    Commands tested{};
    // ClusterPass.
    D3D12_INDEX_BUFFER_VIEW collected{};
    Commands gathered{};
    // Slot::stageDraws. Without memory each draw is a call of its own.
    Commands joined{};
    rhi::DrawMemory<cull::RootIndexed>* room = nullptr;
};

// Draw::cutDone and points of the scene's shaders, behind the object number.
struct DrawWords {
    UINT cutDone = 0, points = 0;
    bool operator==(const DrawWords&) const = default;
};
// What one list of draws leaves bound for the next.
struct Carried {
    DrawWords words;
    D3D12_GPU_DESCRIPTOR_HANDLE beside{};
};

// What the programs of the scene read beside the table of a material: root arguments, and tables in one heap. The frame says
// what they are, whenever one changes. The list hears what it does not have yet: at once, or in bind() where another program
// took the rest away. A test counts the calls with a list of its own.
template<class Commands = List, class Heap = Descriptors>
class SceneBindings {
  public:
    // `lost`: what others took from this list.
    SceneBindings(Commands& commands, ID3D12RootSignature* layout, const DrawSources& sources, const Heap& tables, Taken& lost)
        : list(commands), root(layout), from(sources), heap(&tables), taken(lost) {
        taken = {};
    }

    void view(UINT parameter, GpuAddress buffer) { set(parameter, {Argument::view, buffer}); }
    void table(UINT parameter, UINT first) { set(parameter, {Argument::table, first}); }
    // The heap of all tables, also those of the materials.
    void tables(const Heap& next) {
        if (std::exchange(heap, &next) != &next)
            taken.tables = true;
    }
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE at(UINT index) const { return heap->gpu(index); }
    // The table that stands beside the maps of a material, unless it has one of its own there.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE beside() const {
        const auto& own = arguments[from.beside];
        return own.kind == Argument::table ? at(UINT(own.value)) : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }
    // Before a pass draws, with the constants of its view. Every table must lie in the heap that is set, also one that
    // nothing reads.
    template<class Geometry>
    void bind(GpuAddress constants, const Geometry& geometry) {
        set(from.constants, {Argument::constants, constants});
        const bool all = taken.roots, tables = all || taken.tables;
        if (all) {
            list.SetGraphicsRootSignature(root);
            carried.words = {};
            list.SetGraphicsRoot32BitConstants(from.object, 2, &carried.words, 1);
        }
        if (tables) {
            ID3D12DescriptorHeap* const own[] = {heap->get()};
            list.SetDescriptorHeaps(1, own);
            carried.beside = {};
        }
        for (UINT i = 0; tables && i < arguments.size(); ++i)
            if (all || arguments[i].kind == Argument::table)
                apply(i);
        if (all)
            geometry.bind(list);
        taken = {.roots = false, .tables = false};
    }
    // For programs that bind their own without an EffectContext.
    void lost() { taken = {}; }

    Carried carried;

  private:
    struct Argument {
        enum Kind { none, constants, view, table } kind = none;
        std::uint64_t value = 0; // An address, or the place in the heap.
        bool operator==(const Argument&) const = default;
    };
    void set(UINT parameter, Argument next) {
        auto& now = arguments.at(parameter);
        if (now == next)
            return;
        now = next;
        if (!(next.kind == Argument::table ? taken.roots || taken.tables : taken.roots))
            apply(parameter);
    }
    void apply(UINT parameter) {
        const auto& [kind, value] = arguments[parameter];
        if (kind == Argument::constants)
            list.SetGraphicsRootConstantBufferView(parameter, value);
        else if (kind == Argument::view)
            list.SetGraphicsRootShaderResourceView(parameter, value);
        else if (kind == Argument::table)
            list.SetGraphicsRootDescriptorTable(parameter, at(UINT(value)));
        if (kind == Argument::table && parameter == from.beside)
            carried.beside = at(UINT(value));
    }
    Commands& list;
    ID3D12RootSignature* root;
    const DrawSources& from;
    const Heap* heap;
    Taken& taken;
    std::array<Argument, 32> arguments{}; // By root parameter.
};

// rhi::DrawRecorder. Draws that follow each other can go in one call, and so do counted ones. A test counts the calls with a
// list of its own.
template<class Commands = List>
class SceneRecorder {
  public:
    struct Program {
        ID3D12PipelineState* state = nullptr;
        DrawWords words;
    };
    struct Table {
        D3D12_GPU_DESCRIPTOR_HANDLE maps{}, beside{}; // Beside the maps: the layers of terrain, or what the pass has there.
    };

    SceneRecorder(Commands& commands, const DrawSources& sources, Carried& left)
        : list(commands), from(sources), carried(left), numbers(&sources.numbers), triangles(&sources.triangles), held(sources.room) {}
    SceneRecorder(Commands&, const DrawSources&&, Carried&) = delete; // All have to stay.

    bool program(Program next) {
        if (!next.state)
            return false;
        if (state != next.state) {
            flush();
            list.SetPipelineState(state = next.state);
        }
        if (carried.words != next.words) {
            flush();
            carried.words = next.words;
            list.SetGraphicsRoot32BitConstants(from.object, 2, &carried.words, 1);
        }
        return true;
    }
    void table(const Table& next) {
        point(from.materials, maps, next.maps);
        point(from.beside, carried.beside, next.beside);
    }
    void draw(const rhi::SceneDraw& draw, rhi::Numbers of) {
        const auto& objects = of == rhi::Numbers::expected ? from.expected : from.numbers;
        if (waiting || numbers != &objects)
            flush();
        bind(from.triangles, objects);
        if (held.add(draw, {draw.object, {draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base}}))
            return;
        flush();
        direct(draw);
    }
    void counted(unsigned command, rhi::ByteRange places) {
        if (waiting && command == first + waiting) {
            ++waiting;
            return;
        }
        flush();
        bind(from.triangles, places.size ? from.counted : from.numbers);
        first = command, waiting = 1;
    }
    void gathered(std::uint64_t at) {
        flush();
        bind(from.collected, from.numbers);
        list.ExecuteIndirect(from.gathered.signature, 1, from.gathered.arguments, at, nullptr, 0);
    }
    void end() {
        flush();
        bind(from.triangles, from.numbers);
    }

  private:
    void bind(const D3D12_INDEX_BUFFER_VIEW& indices, const D3D12_VERTEX_BUFFER_VIEW& objects) {
        if (std::exchange(numbers, &objects) != &objects)
            list.IASetVertexBuffers(from.slot, 1, &objects);
        if (std::exchange(triangles, &indices) != &indices)
            list.IASetIndexBuffer(&indices);
    }
    void point(UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE& now, D3D12_GPU_DESCRIPTOR_HANDLE next) {
        if (!next.ptr || now.ptr == next.ptr)
            return;
        flush();
        list.SetGraphicsRootDescriptorTable(parameter, now = next);
    }
    void direct(const rhi::SceneDraw& draw) {
        list.SetGraphicsRoot32BitConstant(from.object, draw.object, 0);
        list.DrawIndexedInstanced(draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base);
    }
    void flush() {
        if (const auto many = std::exchange(waiting, 0u))
            list.ExecuteIndirect(from.tested.signature, many, from.tested.arguments, from.tested.stride * first, nullptr, 0);
        // These bring the numbers of their objects, and the words behind that stay.
        held.flush([&](const rhi::SceneDraw& draw) { direct(draw); },
                   [&](std::size_t at, unsigned many) {
                       list.ExecuteIndirect(from.joined.signature, many, from.joined.arguments, from.joined.stride * at, nullptr, 0);
                   });
    }
    Commands& list;
    const DrawSources& from;
    Carried& carried;
    ID3D12PipelineState* state = nullptr;
    D3D12_GPU_DESCRIPTOR_HANDLE maps{};
    const D3D12_VERTEX_BUFFER_VIEW* numbers;
    const D3D12_INDEX_BUFFER_VIEW* triangles;
    unsigned first = 0, waiting = 0;
    rhi::WaitingDraws<cull::RootIndexed> held; // Counted draws and these never wait at the same time.
};
static_assert(sizeof(DrawWords) == 8); // Two root constants.
static_assert(rhi::DrawRecorder<SceneRecorder<>>);

} // namespace engine::gpu::d3d12
