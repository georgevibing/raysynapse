// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "context.hpp"
#include <utility>

namespace engine::gpu::d3d12 {

// The buffers that the draws of a view read. Only what a view uses has to be there.
struct DrawSources {
    struct Commands {
        ID3D12CommandSignature* signature = nullptr;
        ID3D12Resource* arguments = nullptr;
    };
    UINT object, materials, beside, slot; // Root parameters of the draw, its material and what stands beside that, and the slot of the numbers.
    // Geometry::bind left these on the list.
    D3D12_INDEX_BUFFER_VIEW triangles;
    D3D12_VERTEX_BUFFER_VIEW numbers;
    // passes::visibility::HiddenObjects.
    D3D12_VERTEX_BUFFER_VIEW expected{}, counted{};
    Commands tested{};
    // ClusterPass.
    D3D12_INDEX_BUFFER_VIEW collected{};
    Commands gathered{};
};

// Draw::cutDone and points of the scene's shaders, behind the object number.
struct DrawWords {
    UINT cutDone = 0, points = 0;
    bool operator==(const DrawWords&) const = default;
};
// What one list of draws leaves bound for the next. Whoever sets the root signature or the heap anew says so here.
struct Carried {
    DrawWords words;
    D3D12_GPU_DESCRIPTOR_HANDLE beside{};
};

// rhi::DrawRecorder. Counted draws that follow each other go in one call. A test counts the calls with a list of its own.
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
        : list(commands), from(sources), carried(left), numbers(&sources.numbers), triangles(&sources.triangles) {}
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
        flush();
        bind(from.triangles, of == rhi::Numbers::expected ? from.expected : from.numbers);
        list.SetGraphicsRoot32BitConstant(from.object, draw.object, 0);
        list.DrawIndexedInstanced(draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base);
    }
    void counted(unsigned command, rhi::ByteRange) {
        if (waiting && command == first + waiting) {
            ++waiting;
            return;
        }
        flush();
        bind(from.triangles, from.counted);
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
            list.ExecuteIndirect(from.tested.signature, many, from.tested.arguments, hidden::Storage::stride * first, nullptr, 0);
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

} // namespace engine::gpu::d3d12
