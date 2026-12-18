#pragma once

#include "scene-pass.hpp"
#include "../../render/skinning.hpp"
#include <array>
#include <stdexcept>
#include <vector>

namespace engine::webgpu {
// Opt-in linear blend skinning of the whole deformation tail. Rest vertices
// and influences are written once. Each frame writes only palette rows and a
// 16-byte profile; queue ordering covers buffers read by earlier submissions.
class SkinPass {
    wgpu::ComputePipeline pipeline;
    wgpu::Buffer source, influences, palette, profileBuffer, output;
    wgpu::BindGroup group;
    const render::Skinning* setup{};
    render::SkinHistory history;

  public:
    [[nodiscard]] bool active() const { return setup != nullptr; }
    // Empty when disabled. Validates the frame before any command is recorded.
    [[nodiscard]] render::SkinProfile profile(bool packedMotion, unsigned firstPackedDraw) const {
        return setup ? setup->profile(packedMotion, firstPackedDraw) : render::SkinProfile{};
    }

    void create(const wgpu::Device& device, const wgpu::Queue& queue, const wgpu::ShaderModule& module,
                const render::Skinning& skinning, const render::Scene& scene) {
        using namespace wgpu;
        skinning.associate(scene);
        const auto rest = skinning.rest();
        const auto weights = skinning.influences();
        const auto paletteBytes = 2 * skinning.joints() * render::Skinning::JOINT_FLOATS * sizeof(float);
        Limits limits;
        if (source || rest.empty() || !skinning.joints() || device.GetLimits(&limits) != Status::Success ||
            limits.maxStorageBuffersPerShaderStage < 4 ||
            rest.size_bytes() > limits.maxStorageBufferBindingSize ||
            weights.size_bytes() > limits.maxStorageBufferBindingSize ||
            paletteBytes > limits.maxStorageBufferBindingSize ||
            rest.size() > size_t(limits.maxComputeWorkgroupsPerDimension) * 128)
            throw std::invalid_argument("Invalid skinning allocation");
        const auto allocate = [&](BufferUsage usage, size_t bytes) {
            BufferDescriptor desc{.usage = usage, .size = bytes};
            return device.CreateBuffer(&desc);
        };
        source = allocate(BufferUsage::Storage | BufferUsage::CopyDst, rest.size_bytes());
        influences = allocate(BufferUsage::Storage | BufferUsage::CopyDst, weights.size_bytes());
        palette = allocate(BufferUsage::Storage | BufferUsage::CopyDst, paletteBytes);
        profileBuffer = allocate(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(render::SkinProfile));
        output = allocate(BufferUsage::Storage | BufferUsage::CopySrc, rest.size_bytes());
        queue.WriteBuffer(source, 0, rest.data(), rest.size_bytes());
        queue.WriteBuffer(influences, 0, weights.data(), weights.size_bytes());
        const ComputePipelineDescriptor desc{.compute = {.module = module, .entryPoint = "skinVertices"}};
        pipeline = device.CreateComputePipeline(&desc);
        std::array entries{bind(0, profileBuffer), bind(1, source), bind(2, influences), bind(3, palette),
                           bind(4, output)};
        const BindGroupDescriptor bindings{.layout = pipeline.GetBindGroupLayout(0),
                                           .entryCount = entries.size(),
                                           .entries = entries.data()};
        group = device.CreateBindGroup(&bindings);
        history = {};
        setup = &skinning;
    }

    // Records one dispatch and a copy into the vertex stream before scene
    // passes and returns true. An unchanged still pose records nothing and
    // keeps the last submitted result.
    bool encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const wgpu::Buffer& destination, size_t offset, const render::SkinProfile& job, bool reset) {
        if (!setup)
            throw std::invalid_argument("Invalid skinning frame");
        const auto bytes = size_t(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetSize();
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid skinning target");
        const auto plan = history.plan(*setup, job, reset);
        if (!plan.dispatch)
            return false;
        // Still frames write only the current rows. The kernel skips prior rows.
        const auto half = plan.current.size_bytes();
        queue.WriteBuffer(palette, 0, plan.current.data(), half);
        if (!plan.prior.empty())
            queue.WriteBuffer(palette, half, plan.prior.data(), half);
        queue.WriteBuffer(profileBuffer, 0, &job, sizeof(job));
        auto pass = encoder.BeginComputePass();
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(0, group);
        pass.DispatchWorkgroups((job.count + 127u) / 128u, 1, 1);
        pass.End();
        encoder.CopyBufferToBuffer(output, 0, destination, offset, bytes);
        return true;
    }
    // Call beside SkinUpload::committed() after a successful submission.
    void committed() { history.committed(); }
};
} // namespace engine::webgpu
