#pragma once
// The WebGPU reflection pass builds the previous history's pyramid before tracing.
// Only the result texture is visible to the scene pass.

#include "../reflections.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace engine::webgpu {

struct ReflectionLevels {
    wgpu::Texture pyramid, depthRange;
    std::array<wgpu::BindGroup, 2> first; // From history 0 or 1 into level 0.
    std::vector<wgpu::BindGroup> reduce;  // Level k - 1 into level k.
    std::array<unsigned, 2> size{};
    void destroy() const {
        if (pyramid)
            pyramid.Destroy();
        if (depthRange)
            depthRange.Destroy();
    }
};

// New views, including replacements at the same size, start without a source.
struct ReflectionImages : ReflectionLevels {
    engine::gpu::detail::ReflectionSource source;
    std::uint32_t frame = 0;
    Image radiance, motion, depth;
    wgpu::Texture result;
    wgpu::Buffer tiles, args;
    wgpu::BindGroup dispatch;
    wgpu::TextureView reflected;
    std::array<wgpu::BindGroup, 2> trace, combined;
    unsigned frontRow = 0;
    std::uint64_t extraBytes = 0;
    ReflectionLevels mirror;
    std::array<wgpu::Texture, 2> history;
    std::array<wgpu::BindGroup, 2> resolve;
    // Opaque and glass groups for each AO field (or the empty binding).
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    std::array<std::array<Binding, 3>, 2> samples;
    void destroy() const {
        if (radiance.texture) {
            radiance.texture.Destroy();
            motion.texture.Destroy();
            depth.texture.Destroy();
        }
        if (result) {
            tiles.Destroy();
            args.Destroy();
            result.Destroy();
        }
        for (const auto& t : history)
            if (t)
                t.Destroy();
        mirror.destroy();
        ReflectionLevels::destroy();
    }
};

class ReflectionPass {
  public:
    void create(const wgpu::Device& device, const wgpu::ShaderModule& firstModule,
                const wgpu::ShaderModule& reduceModule, const wgpu::ShaderModule& traceModule,
                const wgpu::ShaderModule& classifyModule, const wgpu::ShaderModule& resetModule,
                unsigned samples, const wgpu::ShaderModule& resolveModule, const wgpu::Buffer& mirrorFrame) {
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
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}},
            BindGroupLayoutEntry{.binding = 4, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}}};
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
        auto virtualView = input(8);
        if (resolveModule) {
            virtualView.texture.multisampled = false;
            camera = mirrorFrame;
            const std::array resolveEntries{
                BindGroupLayoutEntry{.binding = 0, .visibility = compute, .buffer = {.type = BufferBindingType::Uniform}},
                input(1), input(2),
                BindGroupLayoutEntry{.binding = 3, .visibility = compute,
                                     .texture = {.sampleType = TextureSampleType::UnfilterableFloat}},
                BindGroupLayoutEntry{.binding = 4, .visibility = compute,
                                     .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}}};
            const BindGroupLayoutDescriptor resolveShape{.entryCount = resolveEntries.size(),
                                                         .entries = resolveEntries.data()};
            historyLayout = gpu.CreateBindGroupLayout(&resolveShape);
            const PipelineLayoutDescriptor groups{.bindGroupLayoutCount = 1, .bindGroupLayouts = &historyLayout};
            const ComputePipelineDescriptor cs{.label = "Resolve mirrored view", .layout = gpu.CreatePipelineLayout(&groups),
                                               .compute = {.module = resolveModule, .entryPoint = "reflectHistoryCS"}};
            resolve = gpu.CreateComputePipeline(&cs);
        }
        const std::array traceEntries{
            input(0), input(1), virtualView,
            BindGroupLayoutEntry{.binding = 9, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 10, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 2, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 3, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 4, .visibility = compute, .buffer = {.type = BufferBindingType::Uniform}},
            BindGroupLayoutEntry{.binding = 5, .visibility = compute, .sampler = {.type = SamplerBindingType::Filtering}},
            BindGroupLayoutEntry{.binding = 6, .visibility = compute,
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}},
            BindGroupLayoutEntry{.binding = 7, .visibility = compute, .texture = {.sampleType = TextureSampleType::Float}},
            BindGroupLayoutEntry{.binding = 11, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}}};
        const BindGroupLayoutDescriptor traceShape{.entryCount = traceEntries.size(), .entries = traceEntries.data()};
        traceLayout = gpu.CreateBindGroupLayout(&traceShape);
        const PipelineLayoutDescriptor traceGroups{.bindGroupLayoutCount = 1, .bindGroupLayouts = &traceLayout};
        const ComputePipelineDescriptor traceDesc{.label = "Trace reflections", .layout = gpu.CreatePipelineLayout(&traceGroups),
                                                  .compute = {.module = traceModule, .entryPoint = "reflectTraceCS"}};
        trace = gpu.CreateComputePipeline(&traceDesc);
        // Keep the argument buffer out of the indirect dispatch's storage bindings.
        const BindGroupLayoutEntry arg{.binding = 0, .visibility = compute,
                                       .buffer = {.type = BufferBindingType::Storage}};
        const BindGroupLayoutDescriptor argShape{.entryCount = 1, .entries = &arg};
        dispatchLayout = gpu.CreateBindGroupLayout(&argShape);
        const std::array groups{traceLayout, dispatchLayout};
        const PipelineLayoutDescriptor shapeTiles{.bindGroupLayoutCount = groups.size(), .bindGroupLayouts = groups.data()};
        const auto classifyLayout = gpu.CreatePipelineLayout(&shapeTiles);
        const ComputePipelineDescriptor resetDesc{.label = "Reset reflection tiles", .layout = classifyLayout,
                                                  .compute = {.module = resetModule, .entryPoint = "reflectResetCS"}};
        reset = gpu.CreateComputePipeline(&resetDesc);
        const ComputePipelineDescriptor classifyDesc{.label = "Classify reflection tiles", .layout = classifyLayout,
                                                  .compute = {.module = classifyModule, .entryPoint = "reflectClassifyCS"}};
        classify = gpu.CreateComputePipeline(&classifyDesc);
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

    void prepare(ReflectionLevels& r, const wgpu::Buffer& requests, unsigned width, unsigned height,
                 const wgpu::TextureView& source0,
                 const wgpu::TextureView& source1, const wgpu::TextureView& fullSize = {}) const {
        using namespace wgpu;
        const unsigned count = levels(width, height);
        const TextureDescriptor desc{.label = "Reflection pyramid",
                                     .usage = TextureUsage::StorageBinding | TextureUsage::TextureBinding,
                                     .dimension = TextureDimension::e2D,
                                     .size = {(width + 1) / 2, (height + 1) / 2, 1},
                                     .format = HDR,
                                     .mipLevelCount = count};
        r.pyramid = gpu.CreateTexture(&desc);
        auto ranges = desc;
        ranges.label = "Reflection depth bounds";
        r.depthRange = gpu.CreateTexture(&ranges);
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
                                     bind(2, source.depth), bind(3, target.depth), bind(4, requests)};
            const BindGroupDescriptor group{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
            return gpu.CreateBindGroup(&group);
        };
        const auto base = level(0);
        // A combined view's first reduction reads both radiance and depth from source0.
        // Give the shader the exact output dimensions so it can exclude the lower region.
        r.first[0] = pair({source0, fullSize ? fullSize : source0}, base);
        if (source1)
            r.first[1] = pair({source1, source1}, base);
        for (unsigned k = 1; k < count; ++k)
            r.reduce.push_back(pair(level(k - 1), level(k)));
    }

    // The result and the two half-size pyramids use about 13.3 bytes per output pixel.
    ReflectionImages images(const wgpu::TextureView& surface, const wgpu::TextureView& position,
                            const std::array<Image, 2>& history, unsigned width, unsigned height,
                            const wgpu::TextureView& mirror, bool filterMirror,
                            const wgpu::TextureView& motion, bool packed) const {
        using namespace wgpu;
        ReflectionImages r;
        const BufferDescriptor list{.label = "Reflection tiles", .usage = BufferUsage::Storage,
                                    .size = engine::gpu::detail::reflectionTiles(width, height)};
        r.tiles = gpu.CreateBuffer(&list);
        prepare(r, r.tiles, width, height, history[0].view, history[1].view);
        const auto all = r.pyramid.CreateView();
        const auto bounds = r.depthRange.CreateView();
        std::array<TextureView, 2> resolved;
        if (mirror && (filterMirror || resolve)) {
            const auto size = engine::gpu::detail::mirrorExtent(width, height);
            if (resolve) {
                const TextureDescriptor desc{.label = "Mirror history",
                                             .usage = TextureUsage::StorageBinding | TextureUsage::TextureBinding,
                                             .dimension = TextureDimension::e2D, .size = {size.x, size.y, 1}, .format = HDR};
                for (unsigned i = 0; i < 2; ++i) {
                    r.history[i] = gpu.CreateTexture(&desc);
                    resolved[i] = r.history[i].CreateView();
                }
                for (unsigned i = 0; i < 2; ++i) {
                    const std::array inputs{bind(0, camera), bind(1, mirror), bind(2, motion),
                                            bind(3, resolved[1 - i]), bind(4, resolved[i])};
                    const BindGroupDescriptor group{.layout = historyLayout, .entryCount = inputs.size(),
                                                    .entries = inputs.data()};
                    r.resolve[i] = gpu.CreateBindGroup(&group);
                }
                prepare(r.mirror, r.tiles, size.x, size.y, resolved[0], resolved[1]);
            } else {
                prepare(r.mirror, r.tiles, size.x, size.y, mirror, {}, packed ? surface : TextureView{});
            }
        }
        const auto filtered = r.mirror.pyramid ? r.mirror.pyramid.CreateView() : all;
        const auto distance = r.mirror.depthRange ? r.mirror.depthRange.CreateView() : bounds;
        const TextureDescriptor result{.label = "Reflection result", .usage = TextureUsage::StorageBinding | TextureUsage::TextureBinding,
                                       .dimension = TextureDimension::e2D, .size = {width, height, 1}, .format = HDR};
        const BufferDescriptor args{.label = "Trace dispatch", .usage = BufferUsage::Storage | BufferUsage::Indirect,
                                    .size = 12};
        r.args = gpu.CreateBuffer(&args);
        const auto item = bind(0, r.args);
        const BindGroupDescriptor groupArgs{.layout = dispatchLayout, .entryCount = 1, .entries = &item};
        r.dispatch = gpu.CreateBindGroup(&groupArgs);
        r.result = gpu.CreateTexture(&result);
        r.reflected = r.result.CreateView();
        for (unsigned i = 0; i < 2; ++i) {
            // The first pass reads colour and axial depth from the same history.
            const auto& input = resolved[i] ? resolved[i] : mirror ? mirror : resolve ? history[0].view : surface;
            std::array entries{bind(0, surface), bind(1, position), bind(2, history[1 - i].view), bind(3, all),
                                     bind(4, uniform), bind(5, clamp), bind(6, r.reflected), bind(7, bounds),
                                     bind(8, input), bind(9, filtered), bind(10, distance), bind(11, r.tiles)};
            const BindGroupDescriptor group{.layout = traceLayout, .entryCount = entries.size(), .entries = entries.data()};
            r.trace[i] = gpu.CreateBindGroup(&group);
            if (packed) {
                entries[0] = bind(0, mirror);
                entries[1] = bind(1, motion);
                r.combined[i] = gpu.CreateBindGroup(&group);
            }
        }
        return r;
    }

    // A scaled scene only writes the active viewport in the output-sized attachments.
    void reflect(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const ReflectionImages& r,
                 const engine::gpu::detail::ReflectionConstants& values, unsigned write, unsigned width,
                 unsigned height) const {
        queue.WriteBuffer(uniform, 0, &values, sizeof(values));
        const wgpu::ComputePassDescriptor desc{.label = "Trace reflections"};
        auto pass = beginPass(encoder, desc);
        const auto& inputs = values.mirror.w > 0 && r.frontRow ? r.combined[write] : r.trace[write];
        pass.SetPipeline(reset);
        pass.SetBindGroup(0, inputs);
        pass.SetBindGroup(1, r.dispatch);
        pass.DispatchWorkgroups(1, 1, 1);
        if (values.mirror.w > 0 && r.mirror.pyramid) {
            if (r.resolve[write]) {
                pass.SetPipeline(resolve);
                pass.SetBindGroup(0, r.resolve[write]);
                pass.DispatchWorkgroups((r.mirror.size[0] + 7) / 8, (r.mirror.size[1] + 7) / 8, 1);
            }
            filter(pass, r.mirror, r.resolve[write] ? write : 0);
        }
        pass.SetPipeline(classify);
        pass.SetBindGroup(0, inputs);
        pass.SetBindGroup(1, r.dispatch);
        pass.DispatchWorkgroups((width + 7) / 8, (height + 7) / 8, 1);
        pass.SetBindGroup(1, nullptr);
        if (values.limits.x > 0)
            filter(pass, r, 1 - write);
        pass.SetPipeline(trace);
        pass.SetBindGroup(0, inputs);
        pass.DispatchWorkgroupsIndirect(r.args, 0);
        pass.End();
    }

    void filter(const wgpu::ComputePassEncoder& pass, const ReflectionLevels& r, unsigned written) const {
        unsigned w = r.size[0], h = r.size[1];
        for (unsigned k = 0; k <= r.reduce.size(); ++k) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            pass.SetPipeline(k ? reduce : first);
            pass.SetBindGroup(0, k ? r.reduce[k - 1] : r.first[written]);
            pass.DispatchWorkgroups((w + 7) / 8, (h + 7) / 8, 1);
        }
    }

  private:
    wgpu::Buffer uniform, camera;
    wgpu::Sampler clamp;
    wgpu::Device gpu;
    wgpu::BindGroupLayout layout, traceLayout, historyLayout, dispatchLayout;
    wgpu::ComputePipeline first, reduce, trace, resolve, reset, classify;
};

} // namespace engine::webgpu
