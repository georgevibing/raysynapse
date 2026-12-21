#pragma once
// The WebGPU reflection pass reads surface data before shading and builds a pyramid
// after the resolve. Only the result texture is visible to the scene pass.

#include "../reflections.hpp"
#include "scene-pass.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace engine::webgpu {

// New views, including replacements at the same size, start without a source.
struct ReflectionImages {
    engine::gpu::detail::ReflectionSource source;
    std::uint32_t frame = 0;
    wgpu::Texture result;
    wgpu::TextureView reflected;
    std::array<wgpu::BindGroup, 2> trace;
    wgpu::Texture pyramid, depthRange;
    std::array<wgpu::BindGroup, 2> first; // From history 0 or 1 into level 0.
    std::vector<wgpu::BindGroup> reduce;  // Level k - 1 into level k.
    std::array<unsigned, 2> size{};
    // Opaque and glass groups for each AO field (or the empty binding).
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    std::array<std::array<Binding, 3>, 2> samples;
    void destroy() const {
        if (result)
            result.Destroy();
        if (pyramid)
            pyramid.Destroy();
        if (depthRange)
            depthRange.Destroy();
    }
};

class ReflectionPass {
  public:
    void create(const wgpu::Device& device, const wgpu::ShaderModule& firstModule,
                const wgpu::ShaderModule& reduceModule, const wgpu::ShaderModule& traceModule,
                unsigned samples) {
        using namespace wgpu;
        gpu = device;
        const auto compute = ShaderStage::Compute;
        const std::array entries{
            BindGroupLayoutEntry{.binding = 0, .visibility = compute,
                                 .texture = {.sampleType = TextureSampleType::UnfilterableFloat}},
            BindGroupLayoutEntry{.binding = 1, .visibility = compute,
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}},
            BindGroupLayoutEntry{.binding = 2, .visibility = compute,
                                 .texture = {.sampleType = TextureSampleType::UnfilterableFloat}},
            BindGroupLayoutEntry{.binding = 3, .visibility = compute,
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}}};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        layout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
        const auto pipelineLayout = gpu.CreatePipelineLayout(&pipelineShape);
        const ComputePipelineDescriptor firstDesc{.label = "Reflection pyramid", .layout = pipelineLayout,
                                                  .compute = {.module = firstModule, .entryPoint = "reflectFirst"}};
        first = gpu.CreateComputePipeline(&firstDesc);
        const ComputePipelineDescriptor reduceDesc{.label = "Reflection pyramid", .layout = pipelineLayout,
                                                   .compute = {.module = reduceModule, .entryPoint = "reflectReduce"}};
        reduce = gpu.CreateComputePipeline(&reduceDesc);
        const auto input = [&](unsigned slot) {
            return BindGroupLayoutEntry{.binding = slot, .visibility = compute,
                .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = samples > 1}};
        };
        const std::array traceEntries{
            input(0), input(1),
            BindGroupLayoutEntry{.binding = 2, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 3, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 4, .visibility = compute, .buffer = {.type = BufferBindingType::Uniform}},
            BindGroupLayoutEntry{.binding = 5, .visibility = compute, .sampler = {.type = SamplerBindingType::Filtering}},
            BindGroupLayoutEntry{.binding = 6, .visibility = compute,
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}},
            BindGroupLayoutEntry{.binding = 7, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}}};
        const BindGroupLayoutDescriptor traceShape{.entryCount = traceEntries.size(), .entries = traceEntries.data()};
        traceLayout = gpu.CreateBindGroupLayout(&traceShape);
        const PipelineLayoutDescriptor traceGroups{.bindGroupLayoutCount = 1, .bindGroupLayouts = &traceLayout};
        const ComputePipelineDescriptor traceDesc{.label = "Trace reflections", .layout = gpu.CreatePipelineLayout(&traceGroups),
                                                  .compute = {.module = traceModule, .entryPoint = "reflectTraceCS"}};
        trace = gpu.CreateComputePipeline(&traceDesc);
        const BufferDescriptor constants{.label = "Reflection constants",
                                         .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                         .size = sizeof(engine::gpu::detail::ReflectionConstants)};
        uniform = gpu.CreateBuffer(&constants);
        const SamplerDescriptor linear{.magFilter = FilterMode::Linear,
                                       .minFilter = FilterMode::Linear,
                                       .mipmapFilter = MipmapFilterMode::Linear};
        clamp = gpu.CreateSampler(&linear);
    }
    [[nodiscard]] bool ready() const { return bool(first); }

    static unsigned levels(unsigned width, unsigned height) {
        const unsigned w = (width + 1) / 2, h = (height + 1) / 2;
        return std::min<unsigned>(engine::gpu::detail::reflectionLevels, std::bit_width(std::max(w, h)));
    }

    // The result and the two half-size pyramids use about 13.3 bytes per output pixel.
    ReflectionImages images(const wgpu::TextureView& surface, const wgpu::TextureView& position,
                            const std::array<Image, 2>& history, unsigned width, unsigned height) const {
        using namespace wgpu;
        ReflectionImages r;
        const unsigned count = levels(width, height);
        const TextureDescriptor desc{.label = "Reflection pyramid",
                                     .usage = TextureUsage::StorageBinding | TextureUsage::TextureBinding,
                                     .dimension = TextureDimension::e2D,
                                     .size = {(width + 1) / 2, (height + 1) / 2, 1},
                                     .format = HDR,
                                     .mipLevelCount = count};
        r.pyramid = gpu.CreateTexture(&desc);
        const auto all = r.pyramid.CreateView();
        auto ranges = desc;
        ranges.label = "Reflection depth bounds";
        r.depthRange = gpu.CreateTexture(&ranges);
        const auto bounds = r.depthRange.CreateView();
        r.size = {width, height};
        struct Level {
            TextureView colour, depth;
        };
        const auto level = [&](unsigned k) {
            const TextureViewDescriptor one{.baseMipLevel = k, .mipLevelCount = 1};
            return Level{r.pyramid.CreateView(&one), r.depthRange.CreateView(&one)};
        };
        const auto pair = [&](const Level& source, const Level& target) {
            const std::array entries{bind(0, source.colour), bind(1, target.colour),
                                     bind(2, source.depth), bind(3, target.depth)};
            const BindGroupDescriptor group{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
            return gpu.CreateBindGroup(&group);
        };
        const auto base = level(0);
        const TextureDescriptor result{.label = "Reflection result", .usage = desc.usage,
                                       .dimension = TextureDimension::e2D, .size = {width, height, 1}, .format = HDR};
        r.result = gpu.CreateTexture(&result);
        r.reflected = r.result.CreateView();
        for (unsigned i = 0; i < 2; ++i) {
            // The first pass reads colour and axial depth from the same history.
            r.first[i] = pair({history[i].view, history[i].view}, base);
            const std::array entries{bind(0, surface), bind(1, position), bind(2, history[1 - i].view), bind(3, all),
                                     bind(4, uniform), bind(5, clamp), bind(6, r.reflected), bind(7, bounds)};
            const BindGroupDescriptor group{.layout = traceLayout, .entryCount = entries.size(), .entries = entries.data()};
            r.trace[i] = gpu.CreateBindGroup(&group);
        }
        for (unsigned k = 1; k < count; ++k)
            r.reduce.push_back(pair(level(k - 1), level(k)));
        return r;
    }

    // A scaled scene only writes the active viewport in the output-sized attachments.
    void reflect(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const ReflectionImages& r,
                 const engine::gpu::detail::ReflectionConstants& values, unsigned write, unsigned width,
                 unsigned height) const {
        queue.WriteBuffer(uniform, 0, &values, sizeof(values));
        const wgpu::ComputePassDescriptor desc{.label = "Trace reflections"};
        auto pass = encoder.BeginComputePass(&desc);
        pass.SetPipeline(trace);
        pass.SetBindGroup(0, r.trace[write]);
        pass.DispatchWorkgroups((width + 7) / 8, (height + 7) / 8, 1);
        pass.End();
    }

    // After the resolve wrote history `written`.
    void encode(const wgpu::CommandEncoder& encoder, const ReflectionImages& r, unsigned written) const {
        const wgpu::ComputePassDescriptor desc{.label = "Reflection pyramid"};
        auto pass = encoder.BeginComputePass(&desc);
        unsigned w = r.size[0], h = r.size[1];
        for (unsigned k = 0; k <= r.reduce.size(); ++k) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            pass.SetPipeline(k ? reduce : first);
            pass.SetBindGroup(0, k ? r.reduce[k - 1] : r.first[written]);
            pass.DispatchWorkgroups((w + 7) / 8, (h + 7) / 8, 1);
        }
        pass.End();
    }

  private:
    wgpu::Buffer uniform;
    wgpu::Sampler clamp;
    wgpu::Device gpu;
    wgpu::BindGroupLayout layout, traceLayout;
    wgpu::ComputePipeline first, reduce, trace;
};

} // namespace engine::webgpu
