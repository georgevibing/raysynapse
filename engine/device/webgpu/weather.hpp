#pragma once
// Rain, snow and shelter of the WebGPU Pipeline. Mirrors d3d12/weather.hpp and exists only with Quality::weather.
// See shaders/weather-rain.slang, detail::DropFrame and docs/rain-and-snow.md.

#include "compute.hpp"
#include "scene-pass.hpp"
#include "../shelter.hpp"
#include "../weather.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace engine::webgpu {

class WeatherPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets);

    void create(const Device& device, const ComputePrograms::Load& load, bool pages, const wgpu::BindGroupLayout& scene, unsigned samples) {
        using namespace wgpu;
        gpu = device;
        paged = pages;
        programs.begin(device, false);
        const auto constant = [](unsigned id, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::Uniform}};
        };
        const auto data = [](unsigned id, bool writes = false, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .buffer = {.type = writes ? BufferBindingType::Storage : BufferBindingType::ReadOnlyStorage}};
        };
        const auto picture = [](unsigned id, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .texture = {.sampleType = TextureSampleType::UnfilterableFloat}};
        };
        const BindGroupLayoutEntry shells{.binding = 24, .visibility = ShaderStage::Compute,
                                          .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR, .viewDimension = TextureViewDimension::e2DArray}};
        kinds.pack = programs.kind({picture(3), data(21, true)});
        kinds.behind = programs.kind({constant(20), data(21, true), picture(23)});
        if (pages) {
            const BindGroupLayoutEntry atlas{.binding = 8, .visibility = ShaderStage::Compute,
                                             .texture = {.sampleType = TextureSampleType::Depth, .viewDimension = TextureViewDimension::e2DArray}};
            const BindGroupLayoutEntry compare{.binding = 9, .visibility = ShaderStage::Compute, .sampler = {.type = SamplerBindingType::Comparison}};
            kinds.drops = programs.kind({constant(0), picture(3), data(5), data(7), atlas, compare, data(12), constant(20), data(21, true), data(22)});
            kinds.veil = programs.kind({constant(0), picture(3), data(5), data(7), atlas, compare, data(12), constant(20), data(22), shells});
        } else {
            kinds.drops = programs.kind({constant(0), picture(3), data(5), data(12), constant(20), data(21, true), data(22)});
            kinds.veil = programs.kind({constant(0), picture(3), data(5), data(12), constant(20), data(22), shells});
        }
        programs.add(runs.pack, "Shelter", load("weather-shelter"), kinds.pack, "csShelter");
        programs.add(runs.squares, "Squares of shelter", load("weather-squares"), kinds.pack, "csSquares");
        programs.add(runs.mask, "Mask of shelter", load("weather-mask"), kinds.pack, "csMask");
        programs.add(runs.behind, "Light behind drops", load("weather-behind"), kinds.behind, "csBehind");
        programs.add(runs.drops, "Drops", load(pages ? "weather-drops-pages" : "weather-drops"), kinds.drops, "csDrops");
        programs.add(runs.veil, "Light of distant drops", load(pages ? "weather-veil-pages" : "weather-veil"), kinds.veil, "csVeil");

        constexpr auto VS = ShaderStage::Vertex, FS = ShaderStage::Fragment;
        const std::array sees{constant(20, VS | FS), data(21, false, VS), picture(23, FS),
                              BindGroupLayoutEntry{.binding = 24, .visibility = FS, .texture = {.sampleType = TextureSampleType::Float, .viewDimension = TextureViewDimension::e2DArray}},
                              BindGroupLayoutEntry{.binding = 25, .visibility = FS, .sampler = {.type = SamplerBindingType::Filtering}}};
        const BindGroupLayoutDescriptor schema{.label = "Drops", .entryCount = sees.size(), .entries = sees.data()};
        shown = gpu.CreateBindGroupLayout(&schema);
        const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &shown};
        const BlendState over{.color = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::OneMinusSrcAlpha},
                              .alpha = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}};
        const ColorTargetState color{.format = HDR, .blend = &over};
        const FragmentState fragment{.module = load("weather-drops-ps"), .entryPoint = "psDrop", .targetCount = 1, .targets = &color};
        RenderPipelineDescriptor draws{.label = "Drops",
                                             .layout = gpu.CreatePipelineLayout(&layout),
                                             .vertex = {.module = load("weather-drops-vs"), .entryPoint = "vsDrop"},
                                             .primitive = {.topology = PrimitiveTopology::TriangleStrip},
                                             .fragment = &fragment};
        paint = gpu.CreateRenderPipeline(&draws);
        const FragmentState distant{.module = load("weather-veil-ps"), .entryPoint = "psVeil", .targetCount = 1, .targets = &color};
        draws.label = "Distant drops";
        draws.vertex = {.module = load("weather-veil-vs"), .entryPoint = "vsVeil"};
        draws.primitive = {.topology = PrimitiveTopology::TriangleList};
        draws.fragment = &distant;
        veil = gpu.CreateRenderPipeline(&draws);
        const SamplerDescriptor clamped{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear};
        smooth = gpu.CreateSampler(&clamped);
        // The weather in front of the sky, where nothing wrote depth. The fog has the same pass for what its froxels hold.
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        colors[1].writeMask = ColorWriteMask::None;
        const BlendComponent dims{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::OneMinusSrcAlpha};
        const BlendState blend{.color = dims, .alpha = dims};
        colors[0].blend = &blend;
        const FragmentState horizon{.module = load("weather-sky-ps"), .entryPoint = "psFogSky", .targetCount = 2, .targets = colors.data()};
        const DepthStencilState equal{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = CompareFunction::Equal};
        const PipelineLayoutDescriptor whole{.bindGroupLayoutCount = 1, .bindGroupLayouts = &scene};
        const RenderPipelineDescriptor veil{.label = "Weather before the sky",
                                            .layout = gpu.CreatePipelineLayout(&whole),
                                            .vertex = {.module = load("weather-sky-vs"), .entryPoint = "vsFogSky"},
                                            .primitive = {.topology = PrimitiveTopology::TriangleList},
                                            .depthStencil = &equal,
                                            .multisample = {.count = samples},
                                            .fragment = &horizon};
        sky = gpu.CreateRenderPipeline(&veil);
        views.resize(SLOTS);
        page = make(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::detail::PageFrame), "Shelter constants");
    }
    [[nodiscard]] bool ready() const { return bool(paint); }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }

    // Draws the map of what keeps rain away when the plan of a view asks for it. `draws(pass, view)` draws what is in it
    // with the programs of the shadow pages, whose constants are constants().
    [[nodiscard]] const wgpu::Buffer& constants() const { return page; }
    template <class Draws>
    void shelter(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const gpu::detail::ShelterPlan::View& plan, float packed,
                 float time, Draws&& draws) {
        using namespace wgpu;
        namespace detail = gpu::detail;
        auto& view = views.at(slot);
        if (view.generation == plan.generation)
            return;
        if (!depth) {
            const TextureDescriptor desc{.label = "Shelter", .usage = TextureUsage::RenderAttachment | TextureUsage::TextureBinding,
                                         .size = {detail::shelterAcross, detail::shelterAcross, 1}, .format = DEPTH};
            depth = gpu.CreateTexture(&desc).CreateView();
            bytes += 4ull * detail::shelterAcross * detail::shelterAcross;
        }
        if (!view.heights)
            view.heights = make(BufferUsage::Storage | BufferUsage::CopySrc | BufferUsage::CopyDst, detail::shelterBytes, "Shelter");
        const detail::PageFrame frame{.matrix = detail::shelterMatrix(plan.place), .motion = {packed, time, 0, 0}};
        queue.WriteBuffer(page, 0, &frame, sizeof(frame));
        const RenderPassDepthStencilAttachment z{.view = depth, .depthLoadOp = LoadOp::Clear, .depthStoreOp = StoreOp::Store, .depthClearValue = 0};
        const RenderPassDescriptor desc{.label = "Shelter", .depthStencilAttachment = &z};
        auto pass = beginPass(encoder, desc);
        draws(pass);
        pass.End();
        const auto header = detail::shelterHeader(plan.place);
        queue.WriteBuffer(view.heights, 0, header.data(), sizeof(header));
        auto pack = beginPass(encoder, ComputePassDescriptor{.label = "Shelter"});
        pack.SetPipeline(runs.pack);
        pack.SetBindGroup(0, programs.group(kinds.pack, {{.binding = 3, .textureView = depth}, place(21, view.heights)}));
        pack.DispatchWorkgroups(detail::shelterAcross / 32, detail::shelterAcross / 8, 1);
        pack.SetPipeline(runs.squares);
        pack.DispatchWorkgroups(detail::shelterAcross / detail::shelterSquare / 16, detail::shelterAcross / detail::shelterSquare / 8, 1);
        pack.SetPipeline(runs.mask);
        pack.DispatchWorkgroups(detail::shelterAcross / 64, detail::shelterAcross / 8, 1);
        pack.End();
        view.generation = plan.generation;
        ++changes;
    }
    // Into the air of the view, where every program of the camera reads them.
    void share(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const AirVolume& volume, const gpu::detail::AirTable& table,
               const gpu::detail::WeatherWork& work, const wgpu::Buffer& around, std::uint64_t aroundAt) {
        using gpu::detail::AirPart;
        const auto& air = volume.buffer();
        const auto shelterAt = table.at[unsigned(AirPart::shelter)], groundAt = table.at[unsigned(AirPart::ground)], mediumAt = table.at[unsigned(AirPart::weather)];
        if (groundAt) {
            queue.WriteBuffer(air, 8ull * groundAt, work.header.data(), sizeof(work.header));
            if (tiled != volume.moves()) {
                const auto& tile = gpu::detail::groundTile();
                queue.WriteBuffer(air, 8ull * groundAt + sizeof(work.header), tile.data(), 4 * tile.size());
                tiled = volume.moves();
            }
        }
        if (mediumAt) {
            queue.WriteBuffer(air, 8ull * mediumAt, &work.medium, sizeof(work.medium));
            if (around) // The light from everywhere, which the open sky knows on the graphics card alone.
                encoder.CopyBufferToBuffer(around, aroundAt, air, 8ull * mediumAt, 12);
        }
        // The heights stay in the buffer from frame to frame, unless another view or a new buffer took their place.
        const Held now{volume.moves(), slot, views.at(slot).generation};
        if (!shelterAt || held == now)
            return;
        encoder.CopyBufferToBuffer(views[slot].heights, 0, air, 8ull * shelterAt, gpu::detail::shelterBytes);
        held = now;
    }

    struct Lights {
        wgpu::Buffer frame, lights, pageTable, air; // `air` holds the map of shelter and that of clouds.
        wgpu::TextureView normals, pageAtlas;
        wgpu::Sampler pageCompare;
        wgpu::Buffer around; // Takes the light from all around from 64 bytes of this buffer, unless empty.
    };
    // Over the finished light of a view. `scene` is its picture with the distance of every pixel in w.
    void drops(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const gpu::detail::DropPlan& plan, const Lights& in,
               const wgpu::TextureView& scene, const wgpu::TextureView& target) {
        using namespace wgpu;
        namespace detail = gpu::detail;
        if (!falling) {
            falling = make(BufferUsage::Storage, detail::dropBytes * detail::dropCapacity, "Drops");
            behind = make(BufferUsage::Storage, 16ull * detail::behindAcross * detail::behindDown, "Light behind drops");
            const Extent3D cells{detail::veilAcross, detail::veilDown, detail::veilShells};
            const TextureDescriptor glow{.label = "Light of distant drops", .usage = TextureUsage::StorageBinding | TextureUsage::TextureBinding, .size = cells, .format = HDR};
            const TextureViewDescriptor all{.dimension = TextureViewDimension::e2DArray};
            shine = gpu.CreateTexture(&glow).CreateView(&all);
            bytes += 8ull * cells.width * cells.height * cells.depthOrArrayLayers;
            for (auto& turn : turns)
                turn = make(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(detail::DropFrame), "Drop constants");
        }
        // The last frames may still read theirs, and a write to those would hold this frame back.
        now = (now + 1) % unsigned(turns.size());
        const auto& frame = turns[now];
        queue.WriteBuffer(frame, 0, &plan.frame, sizeof(plan.frame));
        if (in.around)
            encoder.CopyBufferToBuffer(in.around, 0, frame, offsetof(detail::DropFrame, around), 64);
        const BindGroupEntry seen{.binding = 23, .textureView = scene}, normals{.binding = 3, .textureView = in.normals};
        auto work = beginPass(encoder, ComputePassDescriptor{.label = "Drops"});
        work.SetPipeline(runs.behind);
        work.SetBindGroup(0, programs.group(kinds.behind, {place(20, frame), place(21, behind), seen}));
        work.DispatchWorkgroups(detail::behindAcross, detail::behindDown, 1);
        work.SetPipeline(runs.drops);
        work.SetBindGroup(0, paged ? programs.group(kinds.drops, {place(0, in.frame), normals, place(5, in.lights), place(7, in.pageTable),
                                                                 {.binding = 8, .textureView = in.pageAtlas}, {.binding = 9, .sampler = in.pageCompare},
                                                                 place(12, in.air), place(20, frame), place(21, falling), place(22, behind)})
                                   : programs.group(kinds.drops, {place(0, in.frame), normals, place(5, in.lights), place(12, in.air), place(20, frame),
                                                                  place(21, falling), place(22, behind)}));
        work.DispatchWorkgroups(plan.count / 64, 1, 1);
        const BindGroupEntry glows{.binding = 24, .textureView = shine};
        work.SetPipeline(runs.veil);
        work.SetBindGroup(0, paged ? programs.group(kinds.veil, {place(0, in.frame), normals, place(5, in.lights), place(7, in.pageTable),
                                                                {.binding = 8, .textureView = in.pageAtlas}, {.binding = 9, .sampler = in.pageCompare},
                                                                place(12, in.air), place(20, frame), place(22, behind), glows})
                                   : programs.group(kinds.veil, {place(0, in.frame), normals, place(5, in.lights), place(12, in.air), place(20, frame),
                                                                 place(22, behind), glows}));
        work.DispatchWorkgroups((detail::veilAcross + 7) / 8, (detail::veilDown + 7) / 8, detail::veilShells);
        work.End();
        const std::array entries{place(20, frame), place(21, falling), seen, glows, BindGroupEntry{.binding = 25, .sampler = smooth}};
        const BindGroupDescriptor inputs{.layout = shown, .entryCount = entries.size(), .entries = entries.data()};
        const auto color = attachment(target, true);
        const RenderPassDescriptor desc{.label = "Drops", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(veil);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&inputs));
        pass.Draw(3);
        pass.SetPipeline(paint);
        pass.Draw(4, plan.count);
        pass.End();
    }
    // After the sky, with the scene's bind group 0 set.
    void background(const wgpu::RenderPassEncoder& pass, bool reversed) const {
        pass.SetPipeline(sky);
        pass.Draw(3, 1, reversed ? 3 : 0, 0);
    }
    void release(unsigned slot) {
        auto& view = views.at(slot);
        if (view.heights) {
            bytes -= view.heights.GetSize();
            gpu.retire(view.heights);
        }
        view = {};
        held = {};
    }
    // How often a map was drawn so far.
    [[nodiscard]] unsigned maps() const { return changes; }

  private:
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::Buffer& buffer) { return {.binding = id, .buffer = buffer}; }
    wgpu::Buffer make(wgpu::BufferUsage usage, std::uint64_t size, const char* name) {
        const wgpu::BufferDescriptor desc{.label = name, .usage = usage, .size = size};
        bytes += size;
        return gpu.CreateBuffer(&desc);
    }
    struct View {
        wgpu::Buffer heights;
        unsigned generation = 0;
    };
    struct Held {
        unsigned moves = 0, slot = 0, generation = 0;
        bool operator==(const Held&) const = default;
    };
    Device gpu;
    ComputePrograms programs;
    struct {
        ComputeKind pack, behind, drops, veil;
    } kinds;
    struct {
        wgpu::ComputePipeline pack, squares, mask, behind, drops, veil;
    } runs;
    wgpu::BindGroupLayout shown;
    wgpu::RenderPipeline paint, veil, sky;
    wgpu::Sampler smooth;
    wgpu::TextureView depth, shine;
    wgpu::Buffer page, falling, behind;
    std::array<wgpu::Buffer, 3> turns;
    std::vector<View> views;
    Held held;
    unsigned tiled = 0;
    std::uint64_t bytes = 0;
    unsigned now = 0, changes = 0;
    bool paged = false;
};

} // namespace engine::webgpu
