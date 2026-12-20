#pragma once
// Screen-space reflections of the WebGPU Pipeline (Quality::screenReflections). Mirrors
// d3d12/reflections.hpp. Exists only when reserved. Builds each view's pyramid of the previous
// frame after the resolve and owns the constants the scene pass reads at group 0 bindings 14 to
// 17. See shaders/reflections.slang, shaders/reflect-pyramid.slang and docs/reflections.md.

#include "../reflections.hpp"
#include "scene-pass.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace engine::webgpu {

// One view's pyramid and the groups that build it, made with the view's histories.
struct ReflectionImages {
    wgpu::Texture pyramid;
    wgpu::TextureView all;                // Every level, for the scene pass.
    std::array<wgpu::BindGroup, 2> first; // From history 0 or 1 into level 0.
    std::vector<wgpu::BindGroup> reduce;  // Level k - 1 into level k.
    std::array<unsigned, 2> size{};
    // Scene group for each history texture and each AO field (or the empty binding).
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    std::array<std::array<Binding, 3>, 2> samples;
    void destroy() const {
        if (pyramid)
            pyramid.Destroy();
    }
};

class ReflectionPass {
  public:
    void create(const wgpu::Device& device, const wgpu::ShaderModule& firstModule,
                const wgpu::ShaderModule& reduceModule, unsigned slots) {
        using namespace wgpu;
        gpu = device;
        const auto compute = ShaderStage::Compute;
        const std::array entries{
            BindGroupLayoutEntry{.binding = 0, .visibility = compute,
                                 .texture = {.sampleType = TextureSampleType::UnfilterableFloat}},
            BindGroupLayoutEntry{.binding = 1, .visibility = compute,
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
        const BufferDescriptor constants{.label = "Reflection constants",
                                         .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                         .size = sizeof(engine::gpu::detail::ReflectionConstants)};
        uniform = gpu.CreateBuffer(&constants);
        const SamplerDescriptor linear{.magFilter = FilterMode::Linear,
                                       .minFilter = FilterMode::Linear,
                                       .mipmapFilter = MipmapFilterMode::Linear};
        clamp = gpu.CreateSampler(&linear);
        // A source before the first frame of a view, never read: strength is zero then.
        const TextureDescriptor blank{.label = "Reflection placeholder",
                                      .usage = TextureUsage::TextureBinding,
                                      .dimension = TextureDimension::e2D,
                                      .size = {1, 1, 1},
                                      .format = HDR};
        placeholder = gpu.CreateTexture(&blank).CreateView();
        sources.resize(slots);
        frames.resize(slots);
    }
    [[nodiscard]] bool ready() const { return bool(first); }

    static unsigned levels(unsigned width, unsigned height) {
        const unsigned w = (width + 1) / 2, h = (height + 1) / 2;
        return std::min<unsigned>(engine::gpu::detail::reflectionLevels, std::bit_width(std::max(w, h)));
    }

    // A view's pyramid and groups. 2.7 bytes a view pixel. Replaces what images held.
    ReflectionImages images(const wgpu::TextureView& history0, const wgpu::TextureView& history1, unsigned width,
                            unsigned height) const {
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
        r.all = r.pyramid.CreateView();
        r.size = {width, height};
        const auto level = [&](unsigned k) {
            const TextureViewDescriptor one{.baseMipLevel = k, .mipLevelCount = 1};
            return r.pyramid.CreateView(&one);
        };
        const auto pair = [&](const TextureView& source, const TextureView& target) {
            const std::array entries{bind(0, source), bind(1, target)};
            const BindGroupDescriptor group{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
            return gpu.CreateBindGroup(&group);
        };
        const auto base = level(0);
        r.first = {pair(history0, base), pair(history1, base)};
        for (unsigned k = 1; k < count; ++k)
            r.reduce.push_back(pair(level(k - 1), level(k)));
        return r;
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

    engine::gpu::detail::ReflectionSource& source(unsigned slot) { return sources.at(slot); }
    // Frames this view has drawn since its last host cut, which shifts the step dither. The frame
    // after a cut dithers as a new view's first frame does.
    std::uint32_t frame(unsigned slot, bool cut) {
        if (cut)
            frames.at(slot) = 0;
        return frames.at(slot)++;
    }

    wgpu::Buffer uniform;
    wgpu::Sampler clamp;
    wgpu::TextureView placeholder;

  private:
    wgpu::Device gpu;
    wgpu::BindGroupLayout layout;
    wgpu::ComputePipeline first, reduce;
    std::vector<engine::gpu::detail::ReflectionSource> sources;
    std::vector<std::uint32_t> frames;
};

} // namespace engine::webgpu
