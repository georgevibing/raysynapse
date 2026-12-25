#pragma once
// Contact shadows of the WebGPU Pipeline, with Quality::contactShadows only. One compute pass between
// the depth of a view and its colour. The shade lies in the light buffer, so the camera pass needs no
// other binding. Mirrors d3d12/contact-shadows.hpp. See shaders/contact-shadows.slang.

#include "scene-pass.hpp"
#include "../contact-shadows.hpp"
#include "../output.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <vector>

namespace engine::webgpu {

class ContactPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    static constexpr unsigned LIGHTS = 1 + gpu::detail::contactSlots; // Of one view: the sun and its lamps.
    using Load = std::function<wgpu::ShaderModule(const char*)>;

    // The programs for a camera with this many samples.
    void add(const wgpu::Device& device, const Load& load, unsigned samples) {
        using namespace wgpu;
        gpu = device;
        if (!constants) {
            const BufferDescriptor frames{.label = "Contact shadows", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 256 * SLOTS * LIGHTS};
            constants = gpu.CreateBuffer(&frames);
            groups.resize(SLOTS);
        }
        const bool four = samples > 1;
        const auto compute = ShaderStage::Compute;
        const std::array entries{
            uniform(0, compute),
            BindGroupLayoutEntry{.binding = 1, .visibility = compute,
                                 .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = four}},
            BindGroupLayoutEntry{.binding = 3, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}}};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        auto& kind = kinds[four];
        kind.layout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &kind.layout};
        const auto layout = gpu.CreatePipelineLayout(&pipelineShape);
        const auto program = [&](const char* name) {
            const ComputePipelineDescriptor desc{.label = "Contact shadows", .layout = layout,
                                                 .compute = {.module = load(name), .entryPoint = "contactPass"}};
            return gpu.CreateComputePipeline(&desc);
        };
        kind.clear = program(four ? "contact-clear4" : "contact-clear");
        kind.march = program(four ? "contact-shadows4" : "contact-shadows");
    }
    [[nodiscard]] bool ready(unsigned samples) const { return bool(kinds[samples > 1].march); }

    // After the view's depth pass, before its colour pass.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, unsigned samples,
                const wgpu::TextureView& depth, const wgpu::Buffer& light, const gpu::detail::ContactPlan& plan) {
        for (unsigned i = 0; i < std::max(1u, plan.count); ++i)
            queue.WriteBuffer(constants, (slot * LIGHTS + i) * 256, &plan.frames[i], sizeof(plan.frames[i]));
        const auto& kind = kinds[samples > 1];
        auto& cached = groups.at(slot);
        if (!cached.lights[0] || cached.depth.Get() != depth.Get() || cached.light.Get() != light.Get()) {
            cached = {{}, depth, light};
            for (unsigned i = 0; i < LIGHTS; ++i) {
                auto uniforms = bind(0, constants);
                uniforms.offset = (slot * LIGHTS + i) * 256;
                uniforms.size = sizeof(gpu::detail::ContactFrame);
                const std::array entries{uniforms, bind(1, depth), bind(3, light)};
                const wgpu::BindGroupDescriptor desc{.layout = kind.layout, .entryCount = entries.size(),
                                                     .entries = entries.data()};
                cached.lights[i] = this->gpu.CreateBindGroup(&desc);
            }
        }
        const wgpu::ComputePassDescriptor label{.label = "Contact shadows"};
        auto pass = beginPass(encoder, label);
        const auto run = [&](const wgpu::ComputePipeline& program, unsigned which, unsigned count) {
            constexpr auto row = gpu::detail::contactRow;
            pass.SetPipeline(program);
            pass.SetBindGroup(0, cached.lights[which]);
            pass.DispatchWorkgroups(row, (count + row - 1) / row, 1);
        };
        const auto& whole = plan.frames[0];
        run(kind.clear, 0, (whole.layout.y * whole.layout.z * unsigned(whole.lamp.z) + 63) / 64);
        for (unsigned i = 0; i < plan.count; ++i)
            run(kind.march, i, gpu::detail::contactLines(plan.frames[i]));
        pass.End();
    }

  private:
    struct Kind {
        wgpu::BindGroupLayout layout;
        wgpu::ComputePipeline clear, march;
    };
    struct Group {
        std::array<wgpu::BindGroup, LIGHTS> lights;
        wgpu::TextureView depth;
        wgpu::Buffer light;
    };
    wgpu::Device gpu;
    std::array<Kind, 2> kinds; // One sample, then four.
    wgpu::Buffer constants;
    std::vector<Group> groups;
};

} // namespace engine::webgpu
