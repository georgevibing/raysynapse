// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include <utility>
#include <webgpu/webgpu_cpp.h>

namespace raysynapse::webgpu {

// Buffers read by the draws of a view. Only those the view uses must be set.
struct DrawSources {
    const wgpu::Buffer *vertices, *triangles, *numbers;
    const wgpu::Buffer* baked = nullptr; // Baked vertex light.
    // passes::visibility::HiddenObjects.
    const wgpu::Buffer *expected = nullptr, *counted = nullptr, *tested = nullptr;
    // ClusterPass.
    const wgpu::Buffer *collected = nullptr, *gathered = nullptr;
    const wgpu::BindGroup* corners = nullptr;
};

// rhi::DrawRecorder. A pass starts without bindings, so its first draw binds the scene buffers.
class SceneRecorder {
  public:
    enum Stream : unsigned { VERTICES, NUMBERS, BAKED };
    using Program = const wgpu::RenderPipeline*; // Null while the browser compiles it, or when it was rejected.
    struct Table {
        // Groups 1 and 2. Group 2 holds the material lobes, the terrain layers or the host pictures.
        const wgpu::BindGroup *maps = nullptr, *beside = nullptr;
    };

    SceneRecorder(const wgpu::RenderPassEncoder& encoder, const DrawSources& sources) : pass(encoder), from(sources) {}
    // Both are borrowed.
    SceneRecorder(const wgpu::RenderPassEncoder&&, const DrawSources&) = delete;
    SceneRecorder(const wgpu::RenderPassEncoder&, const DrawSources&&) = delete;

    bool program(Program next) {
        if (next && state != next)
            pass.SetPipeline(*(state = next));
        return next != nullptr;
    }
    void table(const Table& next) {
        group(1, bound.maps, next.maps);
        group(2, bound.beside, next.beside);
    }
    void draw(const gpu::rhi::SceneDraw& draw, gpu::rhi::Numbers of) {
        scene();
        const auto* wanted = of == gpu::rhi::Numbers::expected ? from.expected : from.numbers;
        if (std::exchange(numbers, wanted) != wanted)
            pass.SetVertexBuffer(NUMBERS, *wanted);
        pass.DrawIndexed(draw.indexCount, draw.copies, draw.firstIndex, 0, draw.base);
    }
    // The firstInstance of an indirect draw is an optional feature, so the instance numbers are bound at an
    // offset. Without numbers it is used.
    void counted(unsigned command, gpu::rhi::ByteRange places) {
        scene();
        if (places.size) {
            numbers = nullptr;
            pass.SetVertexBuffer(NUMBERS, *from.counted, places.offset, places.size);
        }
        pass.DrawIndexedIndirect(*from.tested, gpu::hidden::Storage::stride * command);
    }
    void gathered(std::uint64_t at) {
        if (std::exchange(triangles, from.collected) != from.collected) {
            pass.SetIndexBuffer(*from.collected, wgpu::IndexFormat::Uint32);
            pass.SetBindGroup(3, *from.corners);
        }
        pass.DrawIndexedIndirect(*from.gathered, at);
    }
    void end() {} // Bindings do not persist across passes.

  private:
    // Materials with the same maps share a bind group.
    void group(unsigned index, const wgpu::BindGroup*& now, const wgpu::BindGroup* next) {
        if (next && (!now || now->Get() != next->Get()))
            pass.SetBindGroup(index, *next);
        if (next)
            now = next;
    }
    void scene() {
        if (triangles == from.triangles)
            return;
        if (!std::exchange(mesh, true)) {
            pass.SetVertexBuffer(VERTICES, *from.vertices);
            if (from.baked)
                pass.SetVertexBuffer(BAKED, *from.baked);
        }
        pass.SetIndexBuffer(*(triangles = from.triangles), wgpu::IndexFormat::Uint32);
    }
    const wgpu::RenderPassEncoder& pass;
    const DrawSources& from;
    Program state = nullptr;
    Table bound;
    const wgpu::Buffer *numbers = nullptr, *triangles = nullptr;
    bool mesh = false;
};
static_assert(gpu::rhi::DrawRecorder<SceneRecorder>);

} // namespace raysynapse::webgpu
