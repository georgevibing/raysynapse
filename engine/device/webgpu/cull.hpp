#pragma once

#include "own.hpp"
#include "../cull.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <cstdio>
#include <stdexcept>

namespace engine::webgpu {
// Opt-in view culling for the stock forward pass. The WGSL vertex shader reads
// the draw ID from the instance index, so every indirect command passes it as
// firstInstance. That requires the indirect-first-instance device feature. Without
// it the pass stays on the host and culls with the same predicate before direct draws.
class CullPass {
  public:
    [[nodiscard]] static bool supported(const wgpu::Device& device) {
        return device.HasFeature(wgpu::FeatureName::IndirectFirstInstance);
    }

    // load is called only when the device can execute the GPU path.
    template <class Load>
    void enable(const Device& device, const render::Scene& scene, const wgpu::Buffer& instances,
                Load&& load) {
        using namespace wgpu;
        const auto draws = scene.draws.size();
        if (source || !draws || draws > gpu::cull::MAX_COMMANDS)
            throw std::invalid_argument("Invalid culling allocation");
        source = &scene;
        capacity = draws;
        if (!supported(device)) {
            std::fprintf(stderr, "GPU culling needs indirect-first-instance. Culling on the host.\n");
            return;
        }
        Limits limits;
        if (device.GetLimits(&limits) != Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        const auto storage = limits.maxStorageBufferBindingSize;
        if (draws * sizeof(gpu::cull::Bounds) > storage || draws * sizeof(gpu::cull::Command) > storage ||
            draws * sizeof(gpu::cull::Indexed) > storage ||
            gpu::cull::groups(draws) > limits.maxComputeWorkgroupsPerDimension)
            throw std::invalid_argument("Scene exceeds WebGPU culling limits");
        const auto allocate = [&](BufferUsage usage, size_t bytes, const char* label) {
            BufferDescriptor desc{.label = label, .usage = usage, .size = bytes};
            auto buffer = device.CreateBuffer(&desc);
            if (!buffer)
                throw std::runtime_error("WebGPU culling allocation failed");
            return buffer;
        };
        params =
            allocate(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::cull::Params), "Cull params");
        bounds = allocate(BufferUsage::Storage | BufferUsage::CopyDst, draws * sizeof(gpu::cull::Bounds),
                          "Cull bounds");
        list = allocate(BufferUsage::Storage | BufferUsage::CopyDst, draws * sizeof(gpu::cull::Command),
                        "Cull commands");
        args = allocate(BufferUsage::Storage | BufferUsage::Indirect, draws * sizeof(gpu::cull::Indexed),
                        "Culled draw arguments");
        const wgpu::ShaderModule module = load();
        const ComputePipelineDescriptor desc{.label = "Cull",
                                             .compute = {.module = module, .entryPoint = "cullMain"}};
        pipeline = device.CreateComputePipeline(&desc);
        if (!pipeline)
            throw std::runtime_error("WebGPU culling pipeline failed");
        const std::array entries{bind(0, params), bind(1, instances), bind(2, bounds), bind(3, list),
                                 bind(4, args)};
        const BindGroupDescriptor group{.layout = pipeline.GetBindGroupLayout(0),
                                        .entryCount = entries.size(),
                                        .entries = entries.data()};
        resources = device.CreateBindGroup(&group);
    }

    // True once Config::gpuCulling was requested, even on the host fallback.
    [[nodiscard]] bool enabled() const { return source != nullptr; }
    [[nodiscard]] bool onGpu() const { return static_cast<bool>(pipeline); }

    // Host only. Call before acquiring the canvas. Returns false when this frame
    // must use survivors() and direct draws instead.
    bool prepare(std::span<const render::Draw> draws, std::span<const unsigned> ids, bool instanceRuns,
                 uint32_t firstSkinned) {
        if (!enabled())
            throw std::logic_error("Enable Config::gpuCulling for gpuDriven frames");
        if (source->draws.size() != draws.size() || draws.size() != capacity)
            throw std::invalid_argument("Rebuild the device after scene topology changes");
        if (gpu::cull::refresh(source->draws, firstSkinned, table))
            dirty = true;
        if (!onGpu())
            return false;
        if (plan.build(draws, ids, instanceRuns, capacity))
            return true;
        if (!warned) {
            std::fprintf(stderr, "GPU culling capacity exceeded. Culling this frame on the host.\n");
            warned = true;
        }
        return false;
    }

    std::span<const unsigned> survivors(const glm::mat4& viewProjection,
                                        std::span<const render::Instance> instances,
                                        std::span<const unsigned> ids) {
        gpu::cull::filter(viewProjection, instances, table, ids, kept);
        return kept;
    }

    // Queue writes precede this submission and follow every earlier one.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const glm::mat4& viewProjection, size_t instanceCount) {
        recorded = false;
        if (!onGpu())
            throw std::logic_error("GPU culling unavailable");
        if (dirty) {
            queue.WriteBuffer(bounds, 0, table.data(), table.size() * sizeof(gpu::cull::Bounds));
            dirty = false;
        }
        const auto count = plan.commands.size();
        if (!count)
            return;
        const auto p = gpu::cull::params(viewProjection, count, gpu::cull::FIRST_INSTANCE_ID, instanceCount);
        queue.WriteBuffer(params, 0, &p, sizeof(p));
        queue.WriteBuffer(list, 0, plan.commands.data(), count * sizeof(gpu::cull::Command));
        const wgpu::ComputePassDescriptor label{.label = "Cull"};
        auto pass = beginPass(encoder, label);
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(0, resources);
        pass.DispatchWorkgroups(gpu::cull::groups(count), 1, 1);
        pass.End();
        recorded = true;
    }

    // Same pipeline and material policy as ScenePass::draw. Later draws rebind
    // their own vertex, index, pipeline and material state.
    void draw(const wgpu::RenderPassEncoder& pass, const wgpu::Buffer& vertices, const wgpu::Buffer& indices,
              std::span<const SurfaceMaterial> materials, const Sides& sides) {
        if (!recorded)
            return;
        pass.SetVertexBuffer(0, vertices);
        pass.SetIndexBuffer(indices, wgpu::IndexFormat::Uint32);
        unsigned active = UINT32_MAX;
        for (const auto& run : plan.runs) {
            const auto& m = materials[run.material];
            const unsigned side = m.doubleSided ? 1u : 0u;
            if (active != side) {
                pass.SetPipeline(sides[side]);
                active = side;
            }
            pass.SetBindGroup(1, m.maps);
            for (uint32_t i = run.first; i < run.first + run.count; ++i)
                pass.DrawIndexedIndirect(args, uint64_t(i) * sizeof(gpu::cull::Indexed));
        }
        recorded = false;
    }

  private:
    wgpu::ComputePipeline pipeline;
    wgpu::Buffer params, bounds, list, args;
    wgpu::BindGroup resources;
    const render::Scene* source = nullptr;
    std::vector<gpu::cull::Bounds> table;
    std::vector<unsigned> kept;
    gpu::cull::Plan plan;
    size_t capacity = 0;
    bool dirty = true, recorded = false, warned = false;
};
} // namespace engine::webgpu
