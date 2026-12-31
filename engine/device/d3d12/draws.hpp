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
    UINT object, materials, slot; // Root parameters of the object number and the material, and the slot of the numbers.
    UINT flags = 0;               // What the pass has in word 2 of the object number's parameter. See Draw::points.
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

// rhi::DrawRecorder. Counted draws that follow each other go in one call. A test counts the calls with a list of its own.
template<class Commands = List>
class SceneRecorder {
  public:
    struct Program {
        ID3D12PipelineState* state = nullptr;
        bool layer = false; // Shows the clusters themselves, as word 2 says beside the flags of the pass.
    };
    using Table = D3D12_GPU_DESCRIPTOR_HANDLE;

    SceneRecorder(Commands& commands, const DrawSources& sources)
        : list(commands), from(sources), numbers(&sources.numbers), triangles(&sources.triangles) {}
    SceneRecorder(Commands&, const DrawSources&&) = delete; // Both have to stay.

    bool program(Program next) {
        if (!next.state)
            return false;
        if (state != next.state) {
            flush();
            list.SetPipelineState(state = next.state);
        }
        show(next.layer);
        return true;
    }
    void table(Table next) {
        if (!next.ptr || maps.ptr == next.ptr)
            return;
        flush();
        list.SetGraphicsRootDescriptorTable(from.materials, maps = next);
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
        show(false);
    }

  private:
    void bind(const D3D12_INDEX_BUFFER_VIEW& indices, const D3D12_VERTEX_BUFFER_VIEW& objects) {
        if (std::exchange(numbers, &objects) != &objects)
            list.IASetVertexBuffers(from.slot, 1, &objects);
        if (std::exchange(triangles, &indices) != &indices)
            list.IASetIndexBuffer(&indices);
    }
    void show(bool next) {
        if (std::exchange(layer, next) == next)
            return;
        flush();
        list.SetGraphicsRoot32BitConstant(from.object, from.flags | (next ? 2u : 0u), 2);
    }
    void flush() {
        if (const auto many = std::exchange(waiting, 0u))
            list.ExecuteIndirect(from.tested.signature, many, from.tested.arguments, hidden::Storage::stride * first, nullptr, 0);
    }
    Commands& list;
    const DrawSources& from;
    ID3D12PipelineState* state = nullptr;
    Table maps{};
    const D3D12_VERTEX_BUFFER_VIEW* numbers;
    const D3D12_INDEX_BUFFER_VIEW* triangles;
    unsigned first = 0, waiting = 0;
    bool layer = false;
};
static_assert(rhi::DrawRecorder<SceneRecorder<>>);

} // namespace engine::gpu::d3d12
