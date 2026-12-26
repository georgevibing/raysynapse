#pragma once
// Bloom pyramid of the WebGPU Pipeline (Finish::bloomFilter pyramid). Mirrors
// d3d12/bloom.hpp. Exists only with Quality::bloomPyramid. Reads a view's linear
// image from the output pass and leaves the sum of every level at half the view's
// size for the display pass. See shaders/bloom.slang and docs/finish.md#bloom-pyramid.

#include "scene-pass.hpp"
#include "../output.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace engine::webgpu {

class BloomPyramid {
  public:
    static constexpr unsigned LEVELS = 6;
    static constexpr unsigned PASSES = 2 * LEVELS - 1;
    static constexpr unsigned SOURCES = 3; // The linear image and a view's two histories.

    void create(const Device& device, const wgpu::ShaderModule& downModule, const wgpu::ShaderModule& upModule,
                unsigned slots) {
        using namespace wgpu;
        gpu = device;
        const auto compute = ShaderStage::Compute;
        const auto texture = [&](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute,
                                        .texture = {.sampleType = TextureSampleType::Float}};
        };
        const std::array entries{
            uniform(0, compute), texture(1), texture(2),
            BindGroupLayoutEntry{.binding = 3, .visibility = compute,
                                 .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR}},
            BindGroupLayoutEntry{.binding = 4, .visibility = compute, .sampler = {.type = SamplerBindingType::Filtering}}};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        layout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
        const auto pipelineLayout = gpu.CreatePipelineLayout(&pipelineShape);
        const ComputePipelineDescriptor downDesc{.label = "Bloom downsample", .layout = pipelineLayout,
                                                 .compute = {.module = downModule, .entryPoint = "bloomDown"}};
        down = gpu.CreateComputePipeline(&downDesc);
        const ComputePipelineDescriptor upDesc{.label = "Bloom upsample", .layout = pipelineLayout,
                                               .compute = {.module = upModule, .entryPoint = "bloomUp"}};
        up = gpu.CreateComputePipeline(&upDesc);
        mirror = mirrored(gpu);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return bool(down); }

    // The sampler both the pyramid and the display pass read it with: linear, mirrored edges.
    static wgpu::Sampler mirrored(const wgpu::Device& device) {
        const wgpu::SamplerDescriptor desc{.addressModeU = wgpu::AddressMode::MirrorRepeat,
                                           .addressModeV = wgpu::AddressMode::MirrorRepeat,
                                           .magFilter = wgpu::FilterMode::Linear,
                                           .minFilter = wgpu::FilterMode::Linear};
        return device.CreateSampler(&desc);
    }

    // Images for a view of this size, made on first use and again when the size or the
    // linear image changes. Returns the sum of every level, at half the view's size.
    const wgpu::TextureView& prepare(const wgpu::Queue& queue, unsigned slot, const wgpu::TextureView& linear,
                                     unsigned width, unsigned height) {
        auto& v = views.at(slot);
        const bool resized = v.width != width || v.height != height;
        if (resized) {
            release(slot);
            v.levels = gpu::detail::bloomLevels(width, height);
            unsigned w = width, h = height;
            for (unsigned i = 0; i < v.levels; ++i) {
                w = (w + 1) / 2;
                h = (h + 1) / 2;
                v.downs.push_back(image(w, h, "Bloom level"));
                if (i + 1 < v.levels)
                    v.ups.push_back(image(w, h, "Bloom sum"));
                v.sizes.push_back({w, h});
            }
            v.width = width;
            v.height = height;
            const wgpu::BufferDescriptor constants{.label = "Bloom constants", .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
                                                   .size = PASSES * 256};
            v.constants = gpu.CreateBuffer(&constants);
        }
        // The first pass reads one of a few images in turn. Keep a group for each.
        auto known = std::ranges::find(v.sources, linear.Get(), [](const auto& s) { return s.view.Get(); });
        if (known == v.sources.end()) {
            if (v.sources.size() == SOURCES)
                v.sources.erase(v.sources.begin());
            v.sources.push_back({linear, pass(queue, v, 0, {width, height}, v.sizes[0], linear, linear, v.downs[0].view)});
            known = v.sources.end() - 1;
        }
        v.first = known->group;
        if (resized) {
            unsigned p = 1;
            for (unsigned i = 1; i < v.levels; ++i, ++p) {
                const auto& input = v.downs[i - 1].view;
                v.groups.push_back(pass(queue, v, p, v.sizes[i - 1], v.sizes[i], input, input, v.downs[i].view));
            }
            for (unsigned i = v.levels - 1; i-- > 0; ++p) {
                const auto& coarser = i + 2 == v.levels ? v.downs[i + 1].view : v.ups[i + 1].view;
                v.groups.push_back(pass(queue, v, p, v.sizes[i + 1], v.sizes[i], coarser, v.downs[i].view, v.ups[i].view));
            }
        }
        return v.ups.empty() ? v.downs[0].view : v.ups[0].view;
    }
    void release(unsigned slot) {
        auto& v = views.at(slot);
        for (auto* list : {&v.downs, &v.ups})
            for (auto& level : *list)
                level.texture.Destroy();
        if (v.constants)
            v.constants.Destroy();
        v = {};
    }

    void encode(const wgpu::CommandEncoder& encoder, unsigned slot) {
        auto& v = views.at(slot);
        const wgpu::ComputePassDescriptor desc{.label = "Bloom pyramid"};
        auto pass = beginPass(encoder, desc);
        unsigned p = 0;
        for (unsigned i = 0; i < v.levels; ++i, ++p) {
            pass.SetPipeline(down);
            pass.SetBindGroup(0, p == 0 ? v.first : v.groups[p - 1]);
            pass.DispatchWorkgroups((v.sizes[i][0] + 7) / 8, (v.sizes[i][1] + 7) / 8, 1);
        }
        for (unsigned i = v.levels - 1; i-- > 0; ++p) {
            pass.SetPipeline(up);
            pass.SetBindGroup(0, v.groups[p - 1]);
            pass.DispatchWorkgroups((v.sizes[i][0] + 7) / 8, (v.sizes[i][1] + 7) / 8, 1);
        }
        pass.End();
    }

  private:
    struct Level {
        wgpu::Texture texture;
        wgpu::TextureView view;
    };
    struct Source {
        wgpu::TextureView view;
        wgpu::BindGroup group;
    };
    struct View {
        unsigned width = 0, height = 0, levels = 0;
        std::vector<Level> downs, ups;
        std::vector<std::array<unsigned, 2>> sizes;
        wgpu::Buffer constants;
        std::vector<Source> sources;
        wgpu::BindGroup first;               // Reads the image of this frame.
        std::vector<wgpu::BindGroup> groups; // The passes after it.
    };
    Level image(unsigned w, unsigned h, const char* label) const {
        const wgpu::TextureDescriptor desc{.label = label,
                                           .usage = wgpu::TextureUsage::StorageBinding | wgpu::TextureUsage::TextureBinding,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = {w, h, 1},
                                           .format = HDR};
        Level level{gpu.CreateTexture(&desc)};
        level.view = level.texture.CreateView();
        return level;
    }
    wgpu::BindGroup pass(const wgpu::Queue& queue, View& v, unsigned p, std::array<unsigned, 2> source,
                         std::array<unsigned, 2> target, const wgpu::TextureView& input, const wgpu::TextureView& detail,
                         const wgpu::TextureView& output) {
        const float constants[8] = {float(source[0]), float(source[1]), 1.f / float(source[0]), 1.f / float(source[1]),
                                    float(target[0]), float(target[1]), 1.f / float(target[0]), 1.f / float(target[1])};
        queue.WriteBuffer(v.constants, p * 256, constants, sizeof(constants));
        auto slice = bind(0, v.constants);
        slice.offset = p * 256;
        slice.size = sizeof(constants);
        const std::array entries{slice, bind(1, input), bind(2, detail), bind(3, output), bind(4, mirror)};
        const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return gpu.CreateBindGroup(&desc);
    }
    Device gpu;
    wgpu::BindGroupLayout layout;
    wgpu::ComputePipeline down, up;
    wgpu::Sampler mirror;
    std::vector<View> views;
};

} // namespace engine::webgpu
