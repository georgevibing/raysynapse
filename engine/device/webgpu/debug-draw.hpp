#pragma once
// Debug shapes of the WebGPU Pipeline. Mirrors d3d12/debug-draw.hpp and exists only with Quality::debugDraw.
// One instanced draw over the finished picture. See shaders/debug-draw.slang.

#include "scene-pass.hpp"
#include "../debug-draw.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <utility>

namespace engine::webgpu {

class DebugPass {
  public:
    struct Programs {
        Prepared show, showHdr;
    } programs;
    wgpu::BindGroupLayout layout;

    void create(const Device& device) {
        using namespace wgpu;
        gpu = device;
        const std::array entries{uniform(0, ShaderStage::Vertex | ShaderStage::Fragment), storage(1, ShaderStage::Vertex),
                                 BindGroupLayoutEntry{.binding = 2, .visibility = FRAGMENT,
                                                      .texture = {.sampleType = TextureSampleType::UnfilterableFloat}}};
        const BindGroupLayoutDescriptor desc{.label = "Debug shapes", .entryCount = entries.size(), .entries = entries.data()};
        layout = gpu.CreateBindGroupLayout(&desc);
        const BufferDescriptor constants{.label = "Debug shapes", .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                         .size = sizeof(gpu::detail::DebugFrame)};
        for (auto& turn : turns)
            turn.frame = gpu.CreateBuffer(&constants);
    }
    [[nodiscard]] bool ready() const { return bool(layout); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t sum = 0;
        for (const auto& turn : turns)
            sum += turn.capacity;
        return sum;
    }

    // Queue writes come before the submission of this encoder. scene is the resolved history of this frame.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const gpu::detail::DebugWork& work,
                const wgpu::TextureView& scene, const wgpu::TextureView& output, bool hdr) {
        // The last frames may still read theirs, and a write to those would hold this frame back.
        now = (now + 1) % unsigned(turns.size());
        auto& turn = turns[now];
        const auto bytes = std::uint64_t(work.records.size() * sizeof(render::DebugRecord));
        if (bytes > turn.capacity) {
            turn.capacity = std::bit_ceil((std::max)(bytes, std::uint64_t(4096)));
            const wgpu::BufferDescriptor desc{.label = "Debug shapes",
                                              .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = turn.capacity};
            gpu.replace(turn.records, gpu.CreateBuffer(&desc));
        }
        queue.WriteBuffer(turn.frame, 0, &work.frame, sizeof(work.frame));
        queue.WriteBuffer(turn.records, 0, work.records.data(), std::size_t(bytes));
        const std::array entries{bind(0, turn.frame), bind(1, turn.records), bind(2, scene)};
        const wgpu::BindGroupDescriptor inputs{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        const auto color = attachment(output, true);
        const wgpu::RenderPassDescriptor desc{.label = "Debug shapes", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(hdr ? programs.showHdr : programs.show);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&inputs));
        pass.Draw(6, std::uint32_t(work.records.size()));
        pass.End();
    }

  private:
    struct Turn {
        wgpu::Buffer frame, records;
        std::uint64_t capacity = 0;
    };
    std::array<Turn, 4> turns;
    unsigned now = 0;
    Device gpu;
};

} // namespace engine::webgpu
