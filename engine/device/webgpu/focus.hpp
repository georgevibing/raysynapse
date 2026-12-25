#pragma once
// Layered focus blur of the WebGPU Pipeline. Mirrors d3d12/focus.hpp. Exists only with
// Quality::focusBlur. Reads a view's finished linear picture and the depth in its resolved history,
// and blends the blurred layers over that picture. See shaders/focus.slang and docs/game-optics.md.

#include "scene-pass.hpp"
#include "../focus.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <vector>

namespace engine::webgpu {

class FocusPass {
  public:
    // load finds a program by name. The last draw takes the vertex program of the output pass.
    void create(const Device& device, const std::function<wgpu::ShaderModule(const char*)>& load, unsigned slots) {
        using namespace wgpu;
        gpu = device;
        half = program(load("focus-half"), "focusHalf", 2, 2, wgpu::TextureFormat::RGBA16Uint);
        level = program(load("focus-level"), "focusLevel", 1, 1);
        tiles = program(load("focus-tiles"), "focusTiles", 1, 1);
        spread = program(load("focus-spread"), "focusSpread", 1, 1);
        gather = program(load("focus-gather"), "focusGather", 5, 2);
        BindGroupLayoutEntry whole = sampled(5);
        whole.texture.sampleType = TextureSampleType::Uint;
        const std::array entries{uniform(0, FRAGMENT), sampled(1), sampled(2), sampled(3), sampled(4), whole, sampled(6), sampler(8)};
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        drawLayout = gpu.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &drawLayout};
        const BlendComponent over{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One,
                                  .dstFactor = BlendFactor::OneMinusSrcAlpha};
        const BlendState blend{.color = over, .alpha = over};
        const ColorTargetState target{.format = HDR, .blend = &blend,
                                      .writeMask = ColorWriteMask::Red | ColorWriteMask::Green | ColorWriteMask::Blue};
        const auto pixels = load("focus-ps");
        const FragmentState fragment{.module = pixels, .entryPoint = "psFocus", .targetCount = 1, .targets = &target};
        const RenderPipelineDescriptor desc{
            .label = "Focus blur",
            .layout = gpu.CreatePipelineLayout(&pipelineShape),
            .vertex = {.module = load("output-vs"), .entryPoint = "vsOutput"},
            .primitive = {.topology = PrimitiveTopology::TriangleList, .cullMode = CullMode::None},
            .fragment = &fragment};
        draw = gpu.CreateRenderPipeline(&desc);
        const SamplerDescriptor linear{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear};
        edges = gpu.CreateSampler(&linear);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return bool(draw); }

    // Blurs `picture`, whose depths lie in the alpha of `depths`. Both have the size in the frame.
    // Makes the images on first use and again when the size changes.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot,
                const gpu::detail::FocusFrame& frame, const wgpu::TextureView& picture, const wgpu::TextureView& depths) {
        auto& v = views.at(slot);
        const unsigned width = unsigned(frame.size.x), height = unsigned(frame.size.y);
        if (v.width != width || v.height != height)
            allocate(slot, width, height);
        // The last frame may still read its constants, and a write to those would hold this one back.
        if (!v.written || std::memcmp(&v.shown, &frame, sizeof(frame)) != 0) {
            v.turn = (v.turn + 1) % TURNS;
            queue.WriteBuffer(v.constants[v.turn], 0, &frame, sizeof(frame));
            v.shown = frame;
            v.written = true;
        }
        auto known = std::ranges::find_if(v.sources, [&](const auto& s) {
            return s.picture.Get() == picture.Get() && s.depths.Get() == depths.Get();
        });
        if (known == v.sources.end()) {
            if (v.sources.size() == SOURCES)
                v.sources.erase(v.sources.begin());
            Source next{picture, depths, {}, {}};
            for (unsigned turn = 0; turn < TURNS; ++turn) {
                next.half[turn] = group(half.layout, v.constants[turn], {&picture, &depths}, {&v.levels[0], &v.shares});
                const std::array entries{bind(0, v.constants[turn]), bind(1, v.behind.view), bind(2, v.front.view),
                                         bind(3, v.spread.view), bind(4, depths), bind(5, v.shares.view), bind(6, v.levels[0].view), bind(8, edges)};
                const wgpu::BindGroupDescriptor desc{.layout = drawLayout, .entryCount = entries.size(), .entries = entries.data()};
                next.draw[turn] = gpu.CreateBindGroup(&desc);
            }
            v.sources.push_back(std::move(next));
            known = v.sources.end() - 1;
        }
        const auto sizes = gpu::detail::focusSizes(width, height);
        const auto& groups = v.groups[v.turn];
        const wgpu::ComputePassDescriptor label{.label = "Focus layers"};
        auto pass = beginPass(encoder, label);
        const auto run = [&](const Program& with, const wgpu::BindGroup& group, glm::uvec2 size) {
            pass.SetPipeline(with.pipeline);
            pass.SetBindGroup(0, group);
            pass.DispatchWorkgroups((size.x + 7) / 8, (size.y + 7) / 8, 1);
        };
        run(half, known->half[v.turn], sizes.layer);
        for (unsigned i = 1; i < gpu::detail::focusLevels; ++i)
            run(level, groups.levels[i - 1], sizes.levels[i]);
        run(tiles, groups.tiles, sizes.tiles);
        run(spread, groups.spread, sizes.tiles);
        run(gather, groups.gather, sizes.layer);
        pass.End();
        const wgpu::RenderPassColorAttachment color{.view = picture, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        const wgpu::RenderPassDescriptor desc{.label = "Focus blur", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto over = beginPass(encoder, desc);
        over.SetPipeline(draw);
        over.SetBindGroup(0, known->draw[v.turn]);
        over.Draw(3);
        over.End();
    }
    void release(unsigned slot) {
        auto& v = views.at(slot);
        for (auto* image : {&v.levels[0], &v.levels[1], &v.levels[2], &v.levels[3], &v.tiles, &v.spread, &v.behind, &v.front, &v.shares})
            if (image->texture)
                image->texture.Destroy();
        for (const auto& own : v.constants)
            if (own)
                own.Destroy();
        v = {};
    }

  private:
    static constexpr unsigned TURNS = 2;   // Sets of constants, so a frame never writes what the last one reads.
    static constexpr unsigned SOURCES = 2; // A view has two histories.
    struct Program {
        wgpu::BindGroupLayout layout;
        wgpu::ComputePipeline pipeline;
    };
    struct Source {
        wgpu::TextureView picture, depths;
        std::array<wgpu::BindGroup, TURNS> half, draw;
    };
    struct Groups {
        std::array<wgpu::BindGroup, gpu::detail::focusLevels - 1> levels;
        wgpu::BindGroup tiles, spread, gather;
    };
    struct View {
        unsigned width = 0, height = 0, turn = 0;
        std::array<Image, gpu::detail::focusLevels> levels;
        Image tiles, spread, behind, front, shares;
        std::array<wgpu::Buffer, TURNS> constants;
        std::array<Groups, TURNS> groups;
        std::vector<Source> sources;
        gpu::detail::FocusFrame shown{};
        bool written = false;
    };
    // Reads at 1 to 5, images written at 6 and 7, the sampler at 8.
    Program program(const wgpu::ShaderModule& module, const char* entry, unsigned reads, unsigned writes,
                    wgpu::TextureFormat second = HDR) const {
        using namespace wgpu;
        std::vector<BindGroupLayoutEntry> entries{uniform(0, ShaderStage::Compute)};
        for (unsigned i = 0; i < reads; ++i)
            entries.push_back({.binding = 1 + i, .visibility = ShaderStage::Compute, .texture = {.sampleType = TextureSampleType::Float}});
        for (unsigned i = 0; i < writes; ++i)
            entries.push_back({.binding = 6 + i, .visibility = ShaderStage::Compute,
                               .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = i ? second : HDR}});
        entries.push_back({.binding = 8, .visibility = ShaderStage::Compute, .sampler = {.type = SamplerBindingType::Filtering}});
        const BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        Program made{gpu.CreateBindGroupLayout(&shape), {}};
        const PipelineLayoutDescriptor pipelineShape{.bindGroupLayoutCount = 1, .bindGroupLayouts = &made.layout};
        const ComputePipelineDescriptor desc{.label = entry, .layout = gpu.CreatePipelineLayout(&pipelineShape),
                                             .compute = {.module = module, .entryPoint = entry}};
        made.pipeline = gpu.CreateComputePipeline(&desc);
        return made;
    }
    wgpu::BindGroup group(const wgpu::BindGroupLayout& layout, const wgpu::Buffer& constants,
                          std::initializer_list<const wgpu::TextureView*> reads, std::initializer_list<const Image*> writes) const {
        std::vector<wgpu::BindGroupEntry> entries{bind(0, constants)};
        for (unsigned i = 1; const auto* view : reads)
            entries.push_back(bind(i++, *view));
        for (unsigned i = 6; const auto* image : writes)
            entries.push_back(bind(i++, image->view));
        entries.push_back(bind(8, edges));
        const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return gpu.CreateBindGroup(&desc);
    }
    Image image(glm::uvec2 size, const char* label, wgpu::TextureFormat format = HDR) const {
        const wgpu::TextureDescriptor desc{.label = label,
                                           .usage = wgpu::TextureUsage::StorageBinding | wgpu::TextureUsage::TextureBinding,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = {size.x, size.y, 1},
                                           .format = format};
        Image made{gpu.CreateTexture(&desc), {}};
        made.view = made.texture.CreateView();
        return made;
    }
    void allocate(unsigned slot, unsigned width, unsigned height) {
        release(slot);
        auto& v = views.at(slot);
        const auto sizes = gpu::detail::focusSizes(width, height);
        for (unsigned i = 0; i < gpu::detail::focusLevels; ++i)
            v.levels[i] = image(sizes.levels[i], "Focus level");
        v.tiles = image(sizes.tiles, "Focus tiles");
        v.spread = image(sizes.tiles, "Focus reach");
        v.behind = image(sizes.layer, "Focus behind");
        v.front = image(sizes.layer, "Focus in front");
        v.shares = image(sizes.layer, "Focus silhouettes", wgpu::TextureFormat::RGBA16Uint);
        const wgpu::BufferDescriptor constants{.label = "Focus constants", .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
                                               .size = sizeof(gpu::detail::FocusFrame)};
        for (unsigned turn = 0; turn < TURNS; ++turn) {
            const auto& frame = v.constants[turn] = gpu.CreateBuffer(&constants);
            auto& g = v.groups[turn];
            for (unsigned i = 1; i < gpu::detail::focusLevels; ++i)
                g.levels[i - 1] = group(level.layout, frame, {&v.levels[i - 1].view}, {&v.levels[i]});
            g.tiles = group(tiles.layout, frame, {&v.levels[0].view}, {&v.tiles});
            g.spread = group(spread.layout, frame, {&v.tiles.view}, {&v.spread});
            g.gather = group(gather.layout, frame,
                             {&v.levels[0].view, &v.levels[1].view, &v.levels[2].view, &v.levels[3].view, &v.spread.view},
                             {&v.behind, &v.front});
        }
        v.width = width;
        v.height = height;
    }
    Device gpu;
    Program half, level, tiles, spread, gather;
    wgpu::BindGroupLayout drawLayout;
    wgpu::RenderPipeline draw;
    wgpu::Sampler edges;
    std::vector<View> views;
};

} // namespace engine::webgpu
