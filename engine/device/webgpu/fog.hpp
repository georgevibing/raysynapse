#pragma once
// Volumetric fog of the WebGPU Pipeline. Mirrors d3d12/fog.hpp. Each view slot keeps two froxel
// buffers, this frame's lit medium and the last one. The integrated volume the scene reads is
// an AirVolume, shared, rebuilt for every view, and bound once in the scene's bind group 0. Each view is one
// submission, so queue writes stay ordered with the passes that read them. Everything here
// exists only with Quality::fogTile. See docs/fog.md.

#include "scene-pass.hpp"
#include "../fog.hpp"
#include "../hud.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace engine::webgpu {

class FogPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets);
    static constexpr auto COMPUTE = wgpu::ShaderStage::Compute;

    struct Modules {
        wgpu::ShaderModule inject, temporal, integrate, skyVs, skyPs;
    };
    void create(const Device& device, const Modules& modules, const wgpu::BindGroupLayout& scene, bool pages,
                unsigned samples, unsigned pixels, unsigned depth) {
        using namespace wgpu;
        Limits limits;
        if (device.GetLimits(&limits) != Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable for Quality::fogTile");
        storageLimit = std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize);
        gpu = device;
        tile = pixels;
        slices = depth;
        paged = pages;
        const auto make = [&](std::initializer_list<BindGroupLayoutEntry> entries) {
            const BindGroupLayoutDescriptor desc{.entryCount = entries.size(), .entries = entries.begin()};
            return gpu.CreateBindGroupLayout(&desc);
        };
        const auto readable = [](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = COMPUTE,
                                        .buffer = {.type = BufferBindingType::ReadOnlyStorage}};
        };
        const auto writable = [](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = COMPUTE,
                                        .buffer = {.type = BufferBindingType::Storage}};
        };
        const auto constant = [](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = COMPUTE,
                                        .buffer = {.type = BufferBindingType::Uniform}};
        };
        const BindGroupLayoutEntry normals{.binding = 3, .visibility = COMPUTE,
                                           .texture = {.sampleType = TextureSampleType::UnfilterableFloat}};
        if (pages) {
            const BindGroupLayoutEntry atlas{.binding = 8, .visibility = COMPUTE,
                                             .texture = {.sampleType = TextureSampleType::Depth,
                                                         .viewDimension = TextureViewDimension::e2DArray}};
            const BindGroupLayoutEntry compare{.binding = 9, .visibility = COMPUTE,
                                               .sampler = {.type = SamplerBindingType::Comparison}};
            injectLayout = make({constant(0), normals, readable(5), readable(7), atlas, compare, constant(13),
                                 writable(15), writable(19)});
        } else {
            injectLayout = make({constant(0), normals, readable(5), constant(13), writable(15), writable(19)});
        }
        temporalLayout = make({constant(13), readable(14), readable(16), writable(17)});
        integrateLayout = make({constant(13), readable(18), writable(19)});
        const auto pipelineLayout = [&](const BindGroupLayout& one) {
            const PipelineLayoutDescriptor desc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &one};
            return gpu.CreatePipelineLayout(&desc);
        };
        const ComputePipelineDescriptor injectDesc{.layout = pipelineLayout(injectLayout),
                                                   .compute = {.module = modules.inject, .entryPoint = "injectFog"}};
        inject = gpu.CreateComputePipeline(&injectDesc);
        const ComputePipelineDescriptor temporalDesc{
            .layout = pipelineLayout(temporalLayout), .compute = {.module = modules.temporal, .entryPoint = "temporalFog"}};
        temporal = gpu.CreateComputePipeline(&temporalDesc);
        const ComputePipelineDescriptor integrateDesc{
            .layout = pipelineLayout(integrateLayout), .compute = {.module = modules.integrate, .entryPoint = "integrateFog"}};
        integrate = gpu.CreateComputePipeline(&integrateDesc);
        // The background: a triangle on the far plane, drawn where the depth was never written.
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        colors[1].writeMask = ColorWriteMask::None;
        const BlendComponent over{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One,
                                  .dstFactor = BlendFactor::OneMinusSrcAlpha};
        const BlendState blend{.color = over, .alpha = over};
        colors[0].blend = &blend; // Over a sky picture.
        const FragmentState fragment{.module = modules.skyPs, .entryPoint = "psFogSky", .targetCount = 2,
                                     .targets = colors.data()};
        const DepthStencilState equal{.format = DEPTH, .depthWriteEnabled = false,
                                      .depthCompare = CompareFunction::Equal};
        const RenderPipelineDescriptor desc{.layout = pipelineLayout(scene),
                                            .vertex = {.module = modules.skyVs, .entryPoint = "vsFogSky"},
                                            .primitive = {.topology = PrimitiveTopology::TriangleList},
                                            .depthStencil = &equal,
                                            .multisample = {.count = samples},
                                            .fragment = &fragment};
        sky = gpu.CreateRenderPipeline(&desc);
        const BufferDescriptor frames{.label = "Fog constants", .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                      .size = sizeof(gpu::detail::FogFrame)};
        constants = gpu.CreateBuffer(&frames);
        views.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return bool(inject); }
    void validateExtent(unsigned width, unsigned height) const {
        if (tile)
            gpu::detail::validateFogStorage(gpu::detail::fogGrid(width, height, tile, slices), storageLimit);
    }

    struct Inputs {
        wgpu::Buffer frame, lights, pageTable;
        wgpu::TextureView normals, pageAtlas;
        wgpu::Sampler pageCompare;
        glm::vec3 ambient{0};
        float gain = 1;
        bool cut = false;
        wgpu::Buffer volume;    // Large enough for froxelBytes and the parts behind them.
        std::uint32_t parts = 0; // Bits of those, AirTable::bits.
        wgpu::Buffer around;     // Takes the ambient light from 12 bytes of this buffer, unless empty.
        std::uint64_t aroundAt = 0;
        gpu::detail::WeatherAirFrame weather{}; // Joins the fog where its last value is above zero.
    };

    // Of the froxels in the volume of a view, without the header.
    [[nodiscard]] std::uint64_t froxelBytes(glm::uvec2 size) const {
        return gpu::detail::fogVolumeBytes(gpu::detail::fogGrid(size.x, size.y, tile, slices));
    }
    // Before the scene pass.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const gpu::Fog& fog,
                const render::Perspective& camera, glm::uvec2 size, const Inputs& in) {
        using namespace wgpu;
        auto& view = views.at(slot);
        if (!fog.enabled() && in.weather.more.w <= 0) {
            view.memory.valid = false;
            return;
        }
        const auto grid = gpu::detail::fogGrid(size.x, size.y, tile, slices);
        const auto bytes = gpu::detail::fogVolumeBytes(grid);
        const auto basis = gpu::detail::fogBasis(camera);
        view.cut = gpu::detail::fogCut(view.memory, in.cut, size, basis, fog, in.gain);
        if (view.cut)
            view.frames = 0; // The frame after a cut draws what a new view would.
        if (view.grid != grid && view.scatter[0]) {
            for (auto& buffer : view.scatter)
                buffer.Destroy();
            view.scatter = {};
            view.stored = false;
        }
        // History is made on the first frame that can keep it for the next: a view drawn once,
        // or cut every frame, never holds it.
        if (!view.cut && !view.scatter[0]) {
            for (auto& buffer : view.scatter) {
                const BufferDescriptor desc{.label = "Fog froxels", .usage = BufferUsage::Storage, .size = bytes};
                buffer = gpu.CreateBuffer(&desc);
            }
            view.grid = grid;
            view.stored = false;
        }
        const bool keeping = bool(view.scatter[0]);
        if (!raw || raw.GetSize() < bytes) {
            if (raw)
                raw.Destroy();
            const BufferDescriptor desc{.label = "Fog samples", .usage = BufferUsage::Storage, .size = bytes};
            raw = gpu.CreateBuffer(&desc);
        }
        const bool history = !view.cut && view.stored;
        auto frame = gpu::detail::fogFrame(fog, grid, tile, size, camera, history ? &view.memory.basis : nullptr,
                                                 in.ambient, history ? in.gain / view.memory.gain : 1.f, view.frames, in.parts);
        frame.weather = in.weather;
        // Every view writes the same constants and volume buffers. That is safe because the
        // Pipeline submits each view before it encodes the next, so a view's passes have read
        // them before the next write lands. Encoding several views into one submission would
        // need a buffer per view.
        queue.WriteBuffer(constants, 0, &frame, sizeof(frame));
        if (in.around)
            encoder.CopyBufferToBuffer(in.around, in.aroundAt, constants, offsetof(gpu::detail::FogFrame, ambient), 12);
        const auto entry = [](unsigned id, const Buffer& b) { return BindGroupEntry{.binding = id, .buffer = b}; };
        std::vector<BindGroupEntry> entries{entry(0, in.frame), {.binding = 3, .textureView = in.normals},
                                            entry(5, in.lights), entry(13, constants), entry(15, raw),
                                            entry(19, in.volume)}; // For the shadow of clouds.
        if (paged) {
            entries.push_back(entry(7, in.pageTable));
            entries.push_back({.binding = 8, .textureView = in.pageAtlas});
            entries.push_back({.binding = 9, .sampler = in.pageCompare});
        }
        const BindGroupDescriptor injectGroup{.layout = injectLayout, .entryCount = entries.size(),
                                              .entries = entries.data()};
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Fog"});
        pass.SetPipeline(inject);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&injectGroup));
        pass.DispatchWorkgroups((grid.x + 7) / 8, (grid.y + 7) / 8, grid.z);
        Buffer litBuffer = raw; // Without history buffers the samples go straight to the integration.
        if (keeping) {
            const auto& current = view.scatter[view.parity];
            const auto& previous = view.scatter[1 - view.parity];
            const std::array temporalEntries{entry(13, constants), entry(14, previous), entry(16, raw),
                                             entry(17, current)};
            const BindGroupDescriptor temporalGroup{.layout = temporalLayout, .entryCount = temporalEntries.size(),
                                                    .entries = temporalEntries.data()};
            pass.SetPipeline(temporal);
            pass.SetBindGroup(0, gpu.CreateBindGroup(&temporalGroup));
            pass.DispatchWorkgroups((grid.x + 7) / 8, (grid.y + 7) / 8, grid.z);
            litBuffer = current;
            view.parity = 1 - view.parity;
        }
        const std::array integrateEntries{entry(13, constants), entry(18, litBuffer), entry(19, in.volume)};
        const BindGroupDescriptor integrateGroup{.layout = integrateLayout, .entryCount = integrateEntries.size(),
                                                 .entries = integrateEntries.data()};
        pass.SetPipeline(integrate);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&integrateGroup));
        pass.DispatchWorkgroups((grid.x + 7) / 8, (grid.y + 7) / 8, 1);
        pass.End();
        view.stored = keeping;
        view.memory = {true, size, basis, fog, in.gain};
        ++view.frames;
    }

    // After the opaque draws, with the scene's bind group 0 set.
    void background(const wgpu::RenderPassEncoder& pass, bool reversed) const {
        pass.SetPipeline(sky);
        pass.Draw(3, 1, reversed ? 3 : 0, 0);
    }

    void release(unsigned slot) {
        auto& view = views.at(slot);
        for (auto& buffer : view.scatter)
            if (buffer)
                buffer.Destroy();
        view = {};
    }
    // Why the latest frame of a view started its fog again: FogCut bits, zero if it kept history.
    [[nodiscard]] unsigned lastCut(unsigned slot) const { return views.at(slot).cut; }
    [[nodiscard]] std::uint64_t historyBytes(unsigned slot) const {
        const auto& view = views.at(slot);
        return view.scatter[0] ? 2 * view.scatter[0].GetSize() : 0;
    }
    // Bytes shared by every view: the samples of this frame.
    [[nodiscard]] std::uint64_t volumeBytes() const { return raw ? raw.GetSize() : 0; }

  private:
    struct View {
        std::array<wgpu::Buffer, 2> scatter;
        glm::uvec3 grid{0}; // Of the history buffers.
        gpu::detail::FogMemory memory;
        std::uint64_t frames = 0;
        unsigned parity = 0, cut = 0;
        bool stored = false; // The last frame wrote its result to the history buffers.
    };
    Device gpu;
    wgpu::BindGroupLayout injectLayout, temporalLayout, integrateLayout;
    wgpu::ComputePipeline inject, temporal, integrate;
    wgpu::RenderPipeline sky;
    wgpu::Buffer constants, raw;
    std::vector<View> views;
    std::uint64_t storageLimit = 0;
    unsigned tile = 0, slices = 0;
    bool paged = false;
};

} // namespace engine::webgpu
