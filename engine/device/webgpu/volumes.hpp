#pragma once
// Live fire and smoke of the WebGPU Pipeline over the scene. The plan of the frame is ../volume.hpp and the gas and its light
// are ../passes/smoke.hpp. Everything here exists only with Quality::volumes. See docs/volumes.md.

#include "../hud.hpp"
#include "../passes/smoke.hpp"
#include "effects.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace engine::webgpu {

class VolumePass {
  public:
    using Load = std::function<wgpu::ShaderModule(const char*)>;

    engine::gpu::passes::volume::SmokePass<EffectContext> gas;

    void create(const Device& device, EffectContext& effects, const Load& load, bool pages, unsigned sceneSamples, unsigned count) {
        using namespace wgpu;
        gpu = device;
        shared = &effects;
        samples = sceneSamples;
        gas.create(effects, 1 + unsigned(engine::gpu::maxTargets), count, "", pages);
        const auto make = [&](std::initializer_list<BindGroupLayoutEntry> entries) {
            const BindGroupLayoutDescriptor desc{.entryCount = entries.size(), .entries = entries.begin()};
            return gpu.CreateBindGroupLayout(&desc);
        };
        constexpr auto FS = ShaderStage::Fragment;
        const auto constant = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::Uniform}};
        };
        const auto data = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::ReadOnlyStorage}};
        };
        const auto cells = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .texture = {.sampleType = TextureSampleType::Float, .viewDimension = TextureViewDimension::e3D}};
        };
        const auto picture = [](unsigned id, ShaderStage stage, bool filtered, bool many = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .texture = {.sampleType = filtered ? TextureSampleType::Float : TextureSampleType::UnfilterableFloat,
                                                    .multisampled = many}};
        };
        const auto smooth = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .sampler = {.type = SamplerBindingType::Filtering}};
        };
        const bool many = samples > 1;
        layerLayout = make({constant(13, FS), picture(14, FS, false, many)});
        sceneLayout = make({picture(14, FS, false, many)});
        marchLayout = make({constant(0, FS), data(12, FS), constant(13, FS), picture(14, FS, false), smooth(15, FS), cells(16, FS),
                            cells(17, FS), cells(18, FS), cells(19, FS)});
        joinLayout = make({constant(13, FS), picture(14, FS, false, many), smooth(15, FS), picture(16, FS, false), picture(17, FS, true),
                           picture(18, FS, true), picture(19, FS, true)});
        sparkLayout = make({constant(0, FS), data(12, FS), constant(13, FS | ShaderStage::Vertex), picture(14, FS, false, many), picture(17, FS, true), data(20, ShaderStage::Vertex)});
        const auto vs = load("volume-vs"), sparkVs = load("volume-spark-vs");
        const auto screen = [&](const BindGroupLayout& one, const std::string& file, const char* entry, std::initializer_list<ColorTargetState> colors,
                                unsigned count, bool spark = false) {
            const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &one};
            const FragmentState fragment{.module = load(file.c_str()), .entryPoint = entry, .targetCount = colors.size(), .targets = colors.begin()};
            const RenderPipelineDescriptor desc{.layout = gpu.CreatePipelineLayout(&layout),
                                                .vertex = {.module = spark ? sparkVs : vs, .entryPoint = spark ? "vsSpark" : "vsVolume"},
                                                .primitive = {.topology = PrimitiveTopology::TriangleList},
                                                .multisample = {.count = count},
                                                .fragment = &fragment};
            return gpu.CreateRenderPipeline(&desc);
        };
        const std::string four = many ? "4" : "";
        const BlendState front{.color = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::SrcAlpha},
                               .alpha = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::SrcAlpha}};
        const BlendComponent sum{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::One};
        const BlendComponent cover{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::OneMinusSrcAlpha};
        const BlendState add{.color = sum, .alpha = sum}, over{.color = cover, .alpha = cover};
        layerState = screen(layerLayout, "volume-layer" + four, "psLayer", {{.format = LAYER_DEPTH}}, 1);
        sceneState = screen(sceneLayout, "volume-scene" + four, "psBehind", {{.format = HDR}}, 1);
        marchState = screen(marchLayout, "volume-march", "psMarch", {{.format = HDR, .blend = &front}, {.format = VELOCITY, .blend = &add}}, 1);
        joinState = screen(joinLayout, "volume-join" + four, "psJoin", {{.format = HDR, .blend = &over}}, samples);
        sparkState = screen(sparkLayout, "volume-spark-ps" + four, "psSpark", {{.format = HDR, .blend = &over}}, samples, true);

        const SamplerDescriptor clamp{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear};
        linear = gpu.CreateSampler(&clamp);
        const BufferDescriptor off{.label = "No fog", .usage = BufferUsage::Storage, .size = 64};
        noFog = gpu.CreateBuffer(&off);
    }
    [[nodiscard]] bool ready() const { return gas.ready(); }
    [[nodiscard]] std::uint64_t bytes() const { return gas.bytes() + layerBytes; }
    void release(unsigned view) { gas.release(view); }

    struct Scene {
        // Borrowed from this camera through draw().
        const Image* colour{};
        const Image* depth{};
        wgpu::Buffer fog;    // Empty without volumetric fog.
        glm::uvec2 size{0};  // Scene pixels.
    };
    gpu::passes::volume::Targets attachments(const Scene& scene) const {
        const auto id = [](const Image& image) { return image.view ? reinterpret_cast<std::uintptr_t>(image.texture.Get()) : 0; };
        return {scene.colour ? id(*scene.colour) : 0, scene.depth ? id(*scene.depth) : 0, id(images[0]), id(images[1]),
                id(images[2]), id(images[3]), scene.size, layerSize, copySize};
    }
    // Before the first draw() of a view.
    void open(const engine::gpu::detail::VolumeFrame& frame, const Scene& scene) {
        const auto layer = gpu::passes::volume::layerSize(scene.size, frame.layerScale);
        const auto copy = frame.needsSceneCopy() ? scene.size : glm::uvec2(0);
        if (layer.x > layerSize.x || layer.y > layerSize.y || copy.x > copySize.x || copy.y > copySize.y)
            resize(glm::max(layer, layerSize), glm::max(copy, copySize));
        composition.open(frame, attachments(scene), [&](unsigned slot) { return gas.now(slot); });
    }
    // Opaque background readers can write depth between two groups of smoke.
    void depthChanged() noexcept { composition.depthChanged(); }

    // Puts jobs [begin, end) of the frame over the scene, between two render passes.
    void draw(const wgpu::CommandEncoder& encoder, std::size_t begin, std::size_t end, const wgpu::Buffer& frame, const Scene& scene) {
        const auto layer = composition.extent();
        const auto view = [&](unsigned slot) {
            const auto from = gas.viewOf(*shared, slot);
            return wgpu::BindGroupEntry{.binding = 13, .buffer = from.buffer, .offset = from.offset, .size = from.bytes};
        };
        const auto targets = [&](const char* label, std::initializer_list<wgpu::RenderPassColorAttachment> colors, glm::uvec2 size) {
            const wgpu::RenderPassDescriptor desc{.label = label, .colorAttachmentCount = colors.size(), .colorAttachments = colors.begin()};
            auto pass = beginPass(encoder, desc);
            pass.SetViewport(0, 0, float(size.x), float(size.y), 0, 1);
            return pass;
        };
        const auto fill = [](const wgpu::RenderPassEncoder& pass, const engine::gpu::detail::VolumeRect& r) {
            const auto n = r.high - r.low;
            pass.SetScissorRect(unsigned(r.low.x), unsigned(r.low.y), unsigned(n.x), unsigned(n.y));
            pass.Draw(3);
        };
        const auto fresh = [](const wgpu::TextureView& to, wgpu::Color clear = {0, 0, 0, 0}) {
            return wgpu::RenderPassColorAttachment{.view = to, .loadOp = wgpu::LoadOp::Clear, .storeOp = wgpu::StoreOp::Store, .clearValue = clear};
        };
        const auto depth = [&](const gpu::passes::volume::Group& run, auto rects) {
            auto pass = targets("Depth of the smoke layer", {fresh(images[0].view)}, layer);
            pass.SetPipeline(layerState);
            pass.SetBindGroup(0, group(layerLayout, {view(run.plumes[run.first].slot), {.binding = 14, .textureView = scene.depth->view}}));
            for (const auto& r : rects)
                fill(pass, r);
            pass.End();
        };
        const auto march = [&](const gpu::passes::volume::Group& run) {
            auto pass = targets("Smoke layer", {fresh(images[1].view, {0, 0, 0, 1}), fresh(images[2].view)}, layer);
            pass.SetPipeline(marchState);
            run.march([&](unsigned, const auto& job, const auto& rect) {
                const auto slot = job.slot;
                pass.SetBindGroup(0, group(marchLayout, {{.binding = 0, .buffer = frame}, {.binding = 12, .buffer = scene.fog ? scene.fog : noFog},
                                                         view(slot), {.binding = 14, .textureView = images[0].view}, {.binding = 15, .sampler = linear},
                                                         {.binding = 16, .textureView = gas.gas(slot, job.gas).view}, {.binding = 17, .textureView = gas.flow(slot).view},
                                                         {.binding = 18, .textureView = gas.lit(slot, 0).view}, {.binding = 19, .textureView = gas.lit(slot, 1).view}}));
                fill(pass, rect);
            });
            pass.End();
        };
        const auto copy = [&](auto rects) {
            auto pass = targets("Scene behind the heat", {fresh(images[3].view)}, scene.size);
            pass.SetPipeline(sceneState);
            pass.SetBindGroup(0, group(sceneLayout, {{.binding = 14, .textureView = scene.colour->view}}));
            for (const auto& r : rects)
                fill(pass, r);
            pass.End();
        };
        const auto join = [&](const gpu::passes::volume::Group& run) {
            const wgpu::RenderPassColorAttachment onto{.view = scene.colour->view, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
            auto pass = targets("Smoke over the scene", {onto}, scene.size);
            pass.SetPipeline(joinState);
            pass.SetBindGroup(0, group(joinLayout, {view(run.plumes[run.speaker].slot), {.binding = 14, .textureView = scene.depth->view}, {.binding = 15, .sampler = linear},
                                                    {.binding = 16, .textureView = images[0].view}, {.binding = 17, .textureView = images[1].view},
                                                    {.binding = 18, .textureView = images[2].view},
                                                    {.binding = 19, .textureView = images[run.haze ? 3 : 1].view}})); // Without heat nothing reads it.
            for (const auto& r : run.here)
                fill(pass, r);
            run.sparks([&](unsigned, unsigned slot, unsigned count) {
                pass.SetScissorRect(0, 0, scene.size.x, scene.size.y); // Sparks leave the box.
                pass.SetPipeline(sparkState);
                pass.SetBindGroup(0, group(sparkLayout, {{.binding = 0, .buffer = frame}, {.binding = 12, .buffer = scene.fog ? scene.fog : noFog}, view(slot),
                                                         {.binding = 14, .textureView = scene.depth->view}, {.binding = 17, .textureView = images[1].view},
                                                         {.binding = 20, .buffer = gas.sparks(slot).buffer}}));
                pass.Draw(6, count);
            });
            pass.End();
        };
        composition.record(begin, end, attachments(scene), depth, march, copy, join);
    }

  private:
    static constexpr auto LAYER_DEPTH = wgpu::TextureFormat::R32Float;

    [[nodiscard]] wgpu::BindGroup group(const wgpu::BindGroupLayout& layout, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }
    [[nodiscard]] Image image(glm::uvec2 n, wgpu::TextureFormat format) const {
        const wgpu::TextureDescriptor desc{.label = "Layer of smoke", .usage = ATTACH, .size = {n.x, n.y, 1}, .format = format};
        Image out;
        out.texture = gpu.CreateTexture(&desc);
        out.view = out.texture.CreateView();
        return out;
    }
    void resize(glm::uvec2 layer, glm::uvec2 scene) {
        constexpr std::array formats{LAYER_DEPTH, HDR, VELOCITY, HDR};
        constexpr std::array<unsigned, 4> width{4, 8, 4, 8};
        layerBytes = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (images[i].texture)
                images[i].texture.Destroy();
            const auto size = i == 3 ? scene : layer;
            if (!size.x) // No heat.
                continue;
            images[i] = image(size, formats[i]);
            layerBytes += std::uint64_t(size.x) * size.y * width[i];
        }
        layerSize = layer;
        copySize = scene;
    }

    Device gpu;
    EffectContext* shared = nullptr;
    wgpu::BindGroupLayout layerLayout, sceneLayout, marchLayout, joinLayout, sparkLayout;
    wgpu::RenderPipeline layerState, sceneState, marchState, joinState, sparkState;
    wgpu::Sampler linear;
    wgpu::Buffer noFog;
    gpu::passes::volume::Composition composition;
    std::array<Image, 4> images; // Depth, light and bend of the layer, and the scene behind it.
    glm::uvec2 layerSize{0}, copySize{0};
    std::uint64_t layerBytes = 0;
    unsigned samples = 1;
};

} // namespace engine::webgpu
