#pragma once

#include "own.hpp"
#include "scene-pass.hpp"
#include "../../render/bend.hpp"
#include "timing.hpp"
#include <stdexcept>

namespace engine::webgpu {
class BendPass {
    struct Slot {
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    wgpu::ComputePipeline pipeline;
    wgpu::Buffer source, output;
    std::vector<Slot> slots;
    size_t vertices{}, capacity{};

  public:
    void create(const Device& device, const wgpu::Queue& queue, const wgpu::ShaderModule& module,
                std::span<const render::Vertex> bindPose, size_t maxVertices, unsigned count) {
        using namespace wgpu;
        Limits limits;
        if (source || !maxVertices || !count || bindPose.empty() || bindPose.size() > UINT32_MAX ||
            device.GetLimits(&limits) != Status::Success ||
            bindPose.size_bytes() > limits.maxStorageBufferBindingSize ||
            maxVertices > limits.maxStorageBufferBindingSize / sizeof(render::Vertex) ||
            maxVertices > size_t(limits.maxComputeWorkgroupsPerDimension) * 128)
            throw std::invalid_argument("Invalid bend allocation");
        const auto allocate = [&](BufferUsage usage, size_t bytes) {
            BufferDescriptor desc{.label = "Bending", .usage = usage, .size = bytes};
            return device.CreateBuffer(&desc);
        };
        vertices = bindPose.size();
        capacity = maxVertices;
        source = allocate(BufferUsage::Storage | BufferUsage::CopyDst, bindPose.size_bytes());
        output = allocate(BufferUsage::Storage | BufferUsage::CopySrc, capacity * sizeof(render::Vertex));
        queue.WriteBuffer(source, 0, bindPose.data(), bindPose.size_bytes());
        const ComputePipelineDescriptor desc{.compute = {.module = module, .entryPoint = "bendVertices"}};
        pipeline = device.CreateComputePipeline(&desc);
        const auto layout = pipeline.GetBindGroupLayout(0);
        for (unsigned i = 0; i < count; ++i) {
            auto field = allocate(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(render::BendProfile));
            std::array entries{bind(0, field), bind(1, source), bind(2, output)};
            BindGroupDescriptor group{
                .layout = layout, .entryCount = entries.size(), .entries = entries.data()};
            slots.push_back({field, device.CreateBindGroup(&group)});
        }
    }
    // One constants buffer per range, written at most once in a submission.
    // The pass ends before each copy, so the same output can be reused.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const wgpu::Buffer& destination, size_t field, size_t offset,
                const render::BendProfile& job) const {
        const auto& slot = slots.at(field);
        const auto groups = job.groups(vertices, capacity);
        const auto bytes = size_t(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetSize();
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid bend target");
        queue.WriteBuffer(slot.field, 0, &job, sizeof(job));
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Bend"});
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(0, slot.group);
        pass.DispatchWorkgroups(groups, 1, 1);
        pass.End();
        encoder.CopyBufferToBuffer(output, job.outputBase * sizeof(render::Vertex), destination, offset,
                                   bytes);
    }
};
} // namespace engine::webgpu
