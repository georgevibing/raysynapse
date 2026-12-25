#pragma once
// Ambient occlusion of the WebGPU Pipeline, with Quality::ambientOcclusion only. Mirrors
// d3d12/ambient-occlusion.hpp. After the camera pass, which then stores its depth, two
// compute passes write the view's occlusion field. The next frame's camera pass reads
// it through its own copy of the scene bind group. See docs/ambient-occlusion.md.

#include "scene-pass.hpp"
#include "../ambient-occlusion.hpp"
#include "../output.hpp"
#include "timing.hpp"
#include <functional>
#include <vector>

namespace engine::webgpu {

class OcclusionPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.

    void create(const wgpu::Device& device, const wgpu::ShaderModule& horizonModule,
                const wgpu::ShaderModule& filterModule, const wgpu::ShaderModule& tracedModule,
                const std::array<wgpu::ShaderModule, 3>& pointModules, unsigned samples) {
        using namespace wgpu;
        gpu = device;
        const auto compute = ShaderStage::Compute;
        const auto texture = [&](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute,
                                        .texture = {.sampleType = TextureSampleType::UnfilterableFloat,
                                                    .multisampled = samples > 1}};
        };
        const auto buffer = [&](unsigned id, BufferBindingType type) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute, .buffer = {.type = type}};
        };
        const std::array entries{uniform(0, compute), texture(1), texture(2), buffer(3, BufferBindingType::Storage),
                                 buffer(4, BufferBindingType::ReadOnlyStorage), buffer(5, BufferBindingType::Storage),
                                 buffer(6, BufferBindingType::ReadOnlyStorage),
                                 BindGroupLayoutEntry{.binding = 7, .visibility = compute,
                                                      .sampler = {.type = SamplerBindingType::NonFiltering}}};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        layout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
        const auto pipelines = gpu.CreatePipelineLayout(&pipelineShape);
        const ComputePipelineDescriptor horizonDesc{.layout = pipelines,
                                                    .compute = {.module = horizonModule, .entryPoint = "horizonPass"}};
        horizon = gpu.CreateComputePipeline(&horizonDesc);
        if (tracedModule) {
            const ComputePipelineDescriptor tracedDesc{.layout = pipelines,
                                                       .compute = {.module = tracedModule, .entryPoint = "horizonPass"}};
            traced = gpu.CreateComputePipeline(&tracedDesc);
            constexpr std::array entry{"horizonPass", "smoothPass", "filterPass"};
            for (unsigned i = 0; i < atPoints.size(); ++i) {
                const ComputePipelineDescriptor desc{.layout = pipelines,
                                                     .compute = {.module = pointModules[i], .entryPoint = entry[i]}};
                atPoints[i] = gpu.CreateComputePipeline(&desc);
            }
        }
        const ComputePipelineDescriptor filterDesc{.layout = pipelines,
                                                   .compute = {.module = filterModule, .entryPoint = "filterPass"}};
        filter = gpu.CreateComputePipeline(&filterDesc);
        const BufferDescriptor frames{.label = "Ambient occlusion", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 256 * SLOTS};
        constants = gpu.CreateBuffer(&frames);
        // Bound in place of a field while a view has none. Never read: the strength is zero.
        const BufferDescriptor none{.label = "Ambient occlusion", .usage = BufferUsage::Storage, .size = 16};
        empty = gpu.CreateBuffer(&none);
        const SamplerDescriptor point{}; // Nearest, clamped to the edge.
        nearest = gpu.CreateSampler(&point);
        views.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return bool(horizon); }
    [[nodiscard]] const wgpu::Buffer& unused() const { return empty; }

    // Before the camera pass of a view. Allocates the view's buffers on first use or a new size.
    // Returns the camera pass constant.
    glm::vec4 prepare(unsigned slot, unsigned width, unsigned height, const gpu::AmbientOcclusion& settings, bool cut,
                      bool reset, const gpu::detail::OcclusionCamera& camera, bool accumulate) {
        auto& view = views.at(slot);
        step = gpu::detail::occlusionStep(view.track, settings, width, height, cut, reset, camera, accumulate);
        if (!step.run) {
            view.track.valid = false; // The motion of a later frame does not lead back to this field.
            return glm::vec4(0);
        }
        if (view.width != width || view.height != height) {
            release(slot);
            const wgpu::BufferDescriptor desc{.label = "Ambient occlusion", .usage = wgpu::BufferUsage::Storage,
                                              .size = gpu::detail::occlusionRaw(width, height) * 4};
            view.raw = gpu.CreateBuffer(&desc);
            const wgpu::BufferDescriptor fieldDesc{.label = "Ambient occlusion", .usage = wgpu::BufferUsage::Storage,
                                                   .size = (uint64_t(width) * height + gpu::detail::occlusionHeader) * 4};
            for (auto& field : view.fields)
                field = gpu.CreateBuffer(&fieldDesc);
            view.width = width;
            view.height = height;
            step = gpu::detail::occlusionStep(view.track, settings, width, height, cut, reset, camera, accumulate);
        }
        return gpu::detail::occlusionConstant(step, settings, width, height);
    }
    [[nodiscard]] bool running() const { return step.run; }
    [[nodiscard]] bool history() const { return step.history; }
    [[nodiscard]] unsigned frame() const { return step.frame; }

    unsigned readIndex() const { return step.read; }
    const wgpu::Buffer& readField(unsigned slot) const { return views.at(slot).fields[step.read]; }

    // The camera pass's scene group for this view, reading the field last frame wrote.
    // make builds the stock scene group around a field buffer; generation changes when the
    // stock group is made again.
    const wgpu::BindGroup& shading(unsigned slot, unsigned generation,
                                   const std::function<wgpu::BindGroup(const wgpu::Buffer&)>& make) {
        auto& view = views.at(slot);
        auto& cached = view.shading[step.read];
        if (!cached.group || cached.generation != generation)
            cached = {make(view.fields[step.read]), generation};
        return cached.group;
    }

    // After the camera pass, which stored its depth. A frame that names light points traces from them.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot,
                const wgpu::TextureView& depth, const wgpu::TextureView& motion, const gpu::detail::OcclusionFrame& frame,
                const gpu::AmbientOcclusion& settings, const wgpu::Buffer& trees) {
        auto& view = views.at(slot);
        queue.WriteBuffer(constants, slot * 256, &frame, sizeof(frame));
        auto& images = view.passes[step.write];
        if (!images.group || images.depth.Get() != depth.Get() || images.motion.Get() != motion.Get() ||
            images.trees.Get() != trees.Get()) {
            auto uniforms = bind(0, constants);
            uniforms.offset = slot * 256;
            uniforms.size = sizeof(frame);
            const std::array entries{uniforms,
                                     bind(1, depth),
                                     bind(2, motion),
                                     bind(3, view.raw),
                                     bind(4, view.fields[step.read]),
                                     bind(5, view.fields[step.write]),
                                     bind(6, trees),
                                     bind(7, nearest)};
            const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
            images = {gpu.CreateBindGroup(&desc), depth, motion, trees};
        }
        const unsigned groupsX = (view.width + 7) / 8, groupsY = (view.height + 7) / 8;
        const wgpu::ComputePassDescriptor label{.label = "Ambient occlusion"};
        auto pass = beginPass(encoder, label);
        pass.SetBindGroup(0, images.group);
        // Dispatches in one pass see each other's storage writes.
        const bool points = frame.eye.w > 0;
        if (points) {
            for (const auto* program : {&atPoints[0], &atPoints[1]}) {
                pass.SetPipeline(*program);
                pass.DispatchWorkgroups((view.width + 31) / 32, (view.height + 31) / 32, 2);
            }
        } else {
            pass.SetPipeline(settings.quality == gpu::OcclusionQuality::traced ? traced : horizon);
            pass.DispatchWorkgroups(groupsX, groupsY, 1);
        }
        pass.SetPipeline(points ? atPoints[2] : filter);
        pass.DispatchWorkgroups(groupsX, groupsY, 1);
        pass.End();
        gpu::detail::occlusionRecorded(view.track, settings, view.width, view.height, step);
    }
    void release(unsigned slot) {
        auto& view = views.at(slot);
        for (auto* buffer : {&view.raw, &view.fields[0], &view.fields[1]})
            if (*buffer)
                buffer->Destroy();
        view = {};
    }
    [[nodiscard]] uint64_t bytes(unsigned slot) const {
        const auto& view = views.at(slot);
        return view.raw ? (gpu::detail::occlusionRaw(view.width, view.height) +
                           2 * (uint64_t(view.width) * view.height + gpu::detail::occlusionHeader)) * 4 : 0;
    }

  private:
    struct Shading {
        wgpu::BindGroup group;
        unsigned generation = 0;
    };
    struct Images {
        wgpu::BindGroup group;
        wgpu::TextureView depth, motion;
        wgpu::Buffer trees;
    };
    struct View {
        wgpu::Buffer raw;
        std::array<wgpu::Buffer, 2> fields;
        std::array<Shading, 2> shading;
        std::array<Images, 2> passes;
        unsigned width = 0, height = 0;
        gpu::detail::OcclusionTrack track;
    };
    wgpu::Device gpu;
    wgpu::BindGroupLayout layout;
    wgpu::ComputePipeline horizon, traced, filter;
    std::array<wgpu::ComputePipeline, 3> atPoints; // Rays, smoothing and the filter from light points.
    wgpu::Buffer constants, empty;
    wgpu::Sampler nearest;
    std::vector<View> views;
    gpu::detail::OcclusionStep step; // Of the view being recorded.
};

} // namespace engine::webgpu
