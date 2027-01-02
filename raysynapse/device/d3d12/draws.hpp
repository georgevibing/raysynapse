// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "context.hpp"
#include <array>
#include <utility>

namespace raysynapse::gpu::d3d12 {

// Buffers that the draws of a view read. Members that a view does not use can stay empty.
struct DrawSources {
    struct Commands {
        ID3D12CommandSignature* signature = nullptr;
        ID3D12Resource* arguments = nullptr;
        UINT64 stride = hidden::Storage::stride;
    };
    // Root parameters for the constants of the view, the draw, its material and the table beside it, and the vertex slot
    // of the object indices.
    UINT constants, object, materials, beside, slot;
    // Bound by Geometry::bind.
    D3D12_INDEX_BUFFER_VIEW triangles;
    D3D12_VERTEX_BUFFER_VIEW numbers;
    bool named = false; // The shaders read the object index from the root constants of the draw, not from `numbers`.
    // From passes::visibility::HiddenObjects, or from passes::CullPass, whose commands contain the object index.
    D3D12_VERTEX_BUFFER_VIEW expected{}, counted{};
    Commands tested{};
    // From ClusterPass.
    D3D12_INDEX_BUFFER_VIEW collected{};
    Commands gathered{};
};

// Draw::cutDone and Draw::points in the scene shaders. They follow the object index.
struct DrawWords {
    UINT cutDone = 0, points = 0;
    bool operator==(const DrawWords&) const = default;
};
// Bindings that one draw list leaves for the next.
struct Carried {
    DrawWords words;
    D3D12_GPU_DESCRIPTOR_HANDLE beside{};
};

// Root arguments and descriptor tables that scene programs read in addition to the material table. The frame declares
// each change. It is recorded immediately, or in bind() after another program has replaced the root signature or heap.
// The template parameters allow a test double that counts calls.
template<class Commands = List, class Heap = Descriptors>
class SceneBindings {
  public:
    // `lost`: bindings that other code replaced on this list.
    SceneBindings(Commands& commands, ID3D12RootSignature* layout, const DrawSources& sources, const Heap& tables, Taken& lost)
        : list(commands), root(layout), from(sources), heap(&tables), taken(lost) {
        taken = {};
    }

    void view(UINT parameter, GpuAddress buffer) { set(parameter, {Argument::view, buffer}); }
    void table(UINT parameter, UINT first) { set(parameter, {Argument::table, first}); }
    // The heap of all tables, including the material tables.
    void tables(const Heap& next) {
        if (std::exchange(heap, &next) != &next)
            taken.tables = true;
    }
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE at(UINT index) const { return heap->gpu(index); }
    // The table beside the material maps, for materials without one of their own.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE beside() const {
        const auto& own = arguments[from.beside];
        return own.kind == Argument::table ? at(UINT(own.value)) : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }
    // Call before a pass draws, with the constants of its view. Every table must be in the current heap, even one that no
    // program reads.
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
    // For programs that set their own bindings without an EffectContext.
    void lost() { taken = {}; }

    Carried carried;

  private:
    struct Argument {
        enum Kind { none, constants, view, table } kind = none;
        std::uint64_t value = 0; // GPU address, or descriptor index.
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
    std::array<Argument, 32> arguments{}; // Indexed by root parameter.
};

// rhi::DrawRecorder. Consecutive indirect draws merge into one ExecuteIndirect. Direct draws stay separate calls, because
// merged ones took 2 to 4.5 percent more GPU time for a frame of the District example on a GeForce RTX 4090. `Commands`
// can be a test double that counts calls.
template<class Commands = List>
class SceneRecorder {
  public:
    struct Program {
        ID3D12PipelineState* state = nullptr;
        DrawWords words;
    };
    struct Table {
        D3D12_GPU_DESCRIPTOR_HANDLE maps{}, beside{}; // `beside`: terrain layers, or the table of the pass.
    };

    SceneRecorder(Commands& commands, const DrawSources& sources, Carried& left)
        : list(commands), from(sources), carried(left), numbers(&sources.numbers), triangles(&sources.triangles) {}
    SceneRecorder(Commands&, const DrawSources&&, Carried&) = delete; // The sources must outlive the recorder.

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
        flush();
        bind(from.triangles, of == rhi::Numbers::expected ? from.expected : from.numbers);
        if (from.named)
            list.SetGraphicsRoot32BitConstant(from.object, draw.object, 0);
        list.DrawIndexedInstanced(draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base);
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
    void flush() {
        if (const auto many = std::exchange(waiting, 0u))
            list.ExecuteIndirect(from.tested.signature, many, from.tested.arguments, from.tested.stride * first, nullptr, 0);
    }
    Commands& list;
    const DrawSources& from;
    Carried& carried;
    ID3D12PipelineState* state = nullptr;
    D3D12_GPU_DESCRIPTOR_HANDLE maps{};
    const D3D12_VERTEX_BUFFER_VIEW* numbers;
    const D3D12_INDEX_BUFFER_VIEW* triangles;
    unsigned first = 0, waiting = 0;
};
static_assert(sizeof(DrawWords) == 8); // Two root constants.
static_assert(rhi::DrawRecorder<SceneRecorder<>>);

} // namespace raysynapse::gpu::d3d12
