// SPDX-License-Identifier: MIT
#pragma once

#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include <utility>
#include <webgpu/webgpu_cpp.h>

namespace engine::webgpu {

// The buffers that the draws of a view read. Only what a view uses has to be there.
struct DrawSources {
    const wgpu::Buffer *vertices, *triangles, *numbers;
    const wgpu::Buffer* baked = nullptr; // Light of the vertices.
    // passes::visibility::HiddenObjects.
    const wgpu::Buffer *expected = nullptr, *counted = nullptr, *tested = nullptr;
    // ClusterPass.
    const wgpu::Buffer *collected = nullptr, *gathered = nullptr;
    const wgpu::BindGroup* corners = nullptr;
};

// rhi::DrawRecorder. A pass starts with nothing bound, so the first draw of the scene binds its buffers.
class SceneRecorder {
  public:
    enum Stream : unsigned { VERTICES, NUMBERS, BAKED };
    using Program = const wgpu::RenderPipeline*; // None while the browser compiles it, or after a refusal.
    struct Table {
        // Groups 1 and 2. Beside the maps stand the lobes, the layers of terrain or the pictures of the game.
        const wgpu::BindGroup *maps = nullptr, *beside = nullptr;
    };

    SceneRecorder(const wgpu::RenderPassEncoder& encoder, const DrawSources& sources) : pass(encoder), from(sources) {}
    // Both have to stay.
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
    // Not every device lets an indirect draw name its first copy, so the numbers start at the bound byte. Without numbers it does.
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
    void end() {} // The next pass binds its own.

  private:
    // Materials with the same maps share a group.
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

} // namespace engine::webgpu
