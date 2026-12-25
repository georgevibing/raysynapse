#pragma once
// Light points of the WebGPU Pipeline, with probe light or ambient occlusion. One compute pass
// between the depth of a view and its colour. The points lie in the light buffer, so the camera pass
// needs no other binding. Mirrors d3d12/light-points.hpp. See shaders/light-points.slang.

#include "scene-pass.hpp"
#include "../light-points.hpp"
#include "../output.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <vector>

namespace engine::webgpu {

class LightPointPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    using Load = std::function<wgpu::ShaderModule(const char*)>;

    // The programs for a camera with this many samples, for the terms that the Pipeline reserves.
    void add(const wgpu::Device& device, const Load& load, unsigned samples, bool probes, bool occlusion) {
        using namespace wgpu;
        gpu = device;
        if (!constants) {
            const BufferDescriptor frames{.label = "Light points", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 256 * SLOTS};
            constants = gpu.CreateBuffer(&frames);
            const SamplerDescriptor point{}; // Nearest, clamped to the edge.
            nearest = gpu.CreateSampler(&point);
            groups.resize(SLOTS);
        }
        const bool four = samples > 1;
        const auto compute = ShaderStage::Compute;
        const std::array entries{
            uniform(0, compute),
            BindGroupLayoutEntry{.binding = 1, .visibility = compute,
                                 .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = four}},
            BindGroupLayoutEntry{.binding = 3, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}},
            BindGroupLayoutEntry{.binding = 7, .visibility = compute,
                                 .sampler = {.type = SamplerBindingType::NonFiltering}}};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        auto& kind = kinds[four];
        kind.layout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &kind.layout};
        const auto layout = gpu.CreatePipelineLayout(&pipelineShape);
        const auto program = [&](const char* name) {
            const ComputePipelineDescriptor desc{.label = "Light points", .layout = layout,
                                                 .compute = {.module = load(name), .entryPoint = "pointPass"}};
            return gpu.CreateComputePipeline(&desc);
        };
        kind.place = program(four ? "point-place4" : "point-place");
        if (probes)
            kind.probes = program("point-probes");
        if (occlusion) {
            kind.shade = program(four ? "point-shade4" : "point-shade");
            kind.smooth = program("point-smooth");
        }
    }
    [[nodiscard]] bool ready(unsigned samples) const { return bool(kinds[samples > 1].place); }

    // After the view's depth pass, before its colour pass. Terms that are off cost nothing.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, unsigned samples,
                const wgpu::TextureView& depth, const wgpu::Buffer& light, const gpu::detail::PointFrame& frame,
                gpu::LightPointState terms) {
        queue.WriteBuffer(constants, slot * 256, &frame, sizeof(frame));
        const auto& kind = kinds[samples > 1];
        auto& cached = groups.at(slot);
        if (!cached.group || cached.depth.Get() != depth.Get() || cached.light.Get() != light.Get()) {
            auto uniforms = bind(0, constants);
            uniforms.offset = slot * 256;
            uniforms.size = sizeof(frame);
            const std::array entries{uniforms, bind(1, depth), bind(3, light), bind(7, nearest)};
            const wgpu::BindGroupDescriptor desc{.layout = kind.layout, .entryCount = entries.size(),
                                                 .entries = entries.data()};
            cached = {gpu.CreateBindGroup(&desc), depth, light};
        }
        const wgpu::ComputePassDescriptor label{.label = "Light points"};
        auto pass = beginPass(encoder, label);
        pass.SetBindGroup(0, cached.group);
        // Dispatches in one pass see each other's storage writes. The second layer has its own groups.
        const auto run = [&](const wgpu::ComputePipeline& program, unsigned layers) {
            pass.SetPipeline(program);
            pass.DispatchWorkgroups((frame.layout.y + 7) / 8, (frame.layout.z + 7) / 8, layers);
        };
        run(kind.place, 1);
        if (terms.probes)
            run(kind.probes, gpu::detail::pointLayers);
        if (terms.occlusion) {
            run(kind.shade, gpu::detail::pointLayers);
            run(kind.smooth, gpu::detail::pointLayers);
        }
        pass.End();
    }

  private:
    struct Kind {
        wgpu::BindGroupLayout layout;
        wgpu::ComputePipeline place, probes, shade, smooth;
    };
    struct Group {
        wgpu::BindGroup group;
        wgpu::TextureView depth;
        wgpu::Buffer light;
    };
    wgpu::Device gpu;
    std::array<Kind, 2> kinds; // One sample, then four.
    wgpu::Buffer constants;
    wgpu::Sampler nearest;
    std::vector<Group> groups;
};

} // namespace engine::webgpu
