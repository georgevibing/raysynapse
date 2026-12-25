#pragma once
// Volumetric fog of the WebGPU Pipeline. Mirrors d3d12/fog.hpp. Each view slot keeps two froxel
// buffers, this frame's lit medium and the last one. The integrated volume the scene reads is
// shared, rebuilt for every view, and bound once in the scene's bind group 0. Each view is one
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

    // The scene of a pipeline without volumetric fog reads this header, which says off.
    static wgpu::Buffer offHeader(const wgpu::Device& gpu) {
        const wgpu::BufferDescriptor desc{.label = "Fog off",
                                          .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst,
                                          .size = gpu::detail::fogHeaderWords * 4};
        return gpu.CreateBuffer(&desc); // WebGPU zeroes new buffers.
    }

    struct Modules {
        wgpu::ShaderModule inject, temporal, integrate, skyVs, skyPs;
    };
    void create(const wgpu::Device& device, const Modules& modules, const wgpu::BindGroupLayout& scene, bool pages,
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
                                 writable(15)});
        } else {
            injectLayout = make({constant(0), normals, readable(5), constant(13), writable(15)});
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
        volume = offHeader(gpu);
        views.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return bool(inject); }
    // The buffer the scene's bind group reads. Made again when a larger view needs more room.
    [[nodiscard]] const wgpu::Buffer& volumeBuffer() const { return volume; }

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
    };

    // Before the scene pass. Returns true when the volume buffer was replaced, and the scene's
    // bind groups must be made again before they are used.
    bool encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const gpu::Fog& fog,
                const render::Perspective& camera, glm::uvec2 size, const Inputs& in) {
        using namespace wgpu;
        auto& view = views.at(slot);
        if (!fog.enabled()) {
            view.memory.valid = false;
            if (lit) { // The header the last fogged view wrote still says on.
                const std::array<std::uint32_t, 2> off{};
                queue.WriteBuffer(volume, 0, off.data(), sizeof(off));
                lit = false;
            }
            return false;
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
        bool replaced = false;
        if (!raw || raw.GetSize() < bytes) {
            if (raw)
                raw.Destroy();
            const BufferDescriptor desc{.label = "Fog samples", .usage = BufferUsage::Storage, .size = bytes};
            raw = gpu.CreateBuffer(&desc);
        }
        const auto total = bytes + gpu::detail::fogHeaderWords * 4;
        if (volume.GetSize() < total) {
            volume.Destroy();
            const BufferDescriptor desc{.label = "Fog volume", .usage = BufferUsage::Storage | BufferUsage::CopyDst,
                                        .size = total};
            volume = gpu.CreateBuffer(&desc);
            replaced = true;
        }
        const bool history = !view.cut && view.stored;
        const auto frame = gpu::detail::fogFrame(fog, grid, tile, size, camera, history ? &view.memory.basis : nullptr,
                                                 in.ambient, history ? in.gain / view.memory.gain : 1.f, view.frames);
        // Every view writes the same constants and volume buffers. That is safe because the
        // Pipeline submits each view before it encodes the next, so a view's passes have read
        // them before the next write lands. Encoding several views into one submission would
        // need a buffer per view.
        queue.WriteBuffer(constants, 0, &frame, sizeof(frame));
        const auto entry = [](unsigned id, const Buffer& b) { return BindGroupEntry{.binding = id, .buffer = b}; };
        std::vector<BindGroupEntry> entries{entry(0, in.frame), {.binding = 3, .textureView = in.normals},
                                            entry(5, in.lights), entry(13, constants), entry(15, raw)};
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
        const std::array integrateEntries{entry(13, constants), entry(18, litBuffer), entry(19, volume)};
        const BindGroupDescriptor integrateGroup{.layout = integrateLayout, .entryCount = integrateEntries.size(),
                                                 .entries = integrateEntries.data()};
        pass.SetPipeline(integrate);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&integrateGroup));
        pass.DispatchWorkgroups((grid.x + 7) / 8, (grid.y + 7) / 8, 1);
        pass.End();
        view.stored = keeping;
        view.memory = {true, size, basis, fog, in.gain};
        ++view.frames;
        lit = true;
        return replaced;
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
    // Bytes shared by every view: this frame's samples and the integrated volume.
    [[nodiscard]] std::uint64_t volumeBytes() const { return (raw ? raw.GetSize() : 0) + (volume ? volume.GetSize() : 0); }

  private:
    struct View {
        std::array<wgpu::Buffer, 2> scatter;
        glm::uvec3 grid{0}; // Of the history buffers.
        gpu::detail::FogMemory memory;
        std::uint64_t frames = 0;
        unsigned parity = 0, cut = 0;
        bool stored = false; // The last frame wrote its result to the history buffers.
    };
    wgpu::Device gpu;
    wgpu::BindGroupLayout injectLayout, temporalLayout, integrateLayout;
    wgpu::ComputePipeline inject, temporal, integrate;
    wgpu::RenderPipeline sky;
    wgpu::Buffer constants, raw, volume;
    std::vector<View> views;
    std::uint64_t storageLimit = 0;
    unsigned tile = 0, slices = 0;
    bool paged = false, lit = false;
};

} // namespace engine::webgpu
