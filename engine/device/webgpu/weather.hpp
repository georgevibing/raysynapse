#pragma once
// Rain, snow and shelter of the WebGPU Pipeline. Mirrors d3d12/weather.hpp and exists only with Quality::weather.
// See shaders/weather-rain.slang, detail::DropFrame and docs/weather.md.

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

    void create(const Device& device, const ComputePrograms::Load& load, bool pages) {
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
        kinds.pack = programs.kind({picture(3), data(21, true)});
        kinds.behind = programs.kind({constant(20), data(21, true), picture(23)});
        if (pages) {
            const BindGroupLayoutEntry atlas{.binding = 8, .visibility = ShaderStage::Compute,
                                             .texture = {.sampleType = TextureSampleType::Depth, .viewDimension = TextureViewDimension::e2DArray}};
            const BindGroupLayoutEntry compare{.binding = 9, .visibility = ShaderStage::Compute, .sampler = {.type = SamplerBindingType::Comparison}};
            kinds.drops = programs.kind({constant(0), picture(3), data(5), data(7), atlas, compare, data(12), constant(20), data(21, true), data(22)});
        } else {
            kinds.drops = programs.kind({constant(0), picture(3), data(5), data(12), constant(20), data(21, true), data(22)});
        }
        programs.add(runs.pack, "Shelter", load("weather-shelter"), kinds.pack, "csShelter");
        programs.add(runs.behind, "Light behind drops", load("weather-behind"), kinds.behind, "csBehind");
        programs.add(runs.drops, "Drops", load(pages ? "weather-drops-pages" : "weather-drops"), kinds.drops, "csDrops");

        constexpr auto VS = ShaderStage::Vertex, FS = ShaderStage::Fragment;
        const std::array sees{constant(20, VS | FS), data(21, false, VS), picture(23, FS)};
        const BindGroupLayoutDescriptor schema{.label = "Drops", .entryCount = sees.size(), .entries = sees.data()};
        shown = gpu.CreateBindGroupLayout(&schema);
        const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &shown};
        const BlendState over{.color = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::OneMinusSrcAlpha},
                              .alpha = {.operation = BlendOperation::Add, .srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}};
        const ColorTargetState color{.format = HDR, .blend = &over};
        const FragmentState fragment{.module = load("weather-drops-ps"), .entryPoint = "psDrop", .targetCount = 1, .targets = &color};
        const RenderPipelineDescriptor draws{.label = "Drops",
                                             .layout = gpu.CreatePipelineLayout(&layout),
                                             .vertex = {.module = load("weather-drops-vs"), .entryPoint = "vsDrop"},
                                             .primitive = {.topology = PrimitiveTopology::TriangleStrip},
                                             .fragment = &fragment};
        paint = gpu.CreateRenderPipeline(&draws);
        views.resize(SLOTS);
        page = make(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::detail::PageFrame), "Shelter constants");
        nothing = make(BufferUsage::Storage, 16, "No shelter");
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
        pack.End();
        view.generation = plan.generation;
        ++changes;
    }
    // Into the air of the view, where every program of the camera reads them. `at` are elements of 8 bytes, 0 for a part
    // that is not there.
    void share(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const wgpu::Buffer& air, std::uint32_t shelterAt,
               std::uint32_t groundAt, const std::array<std::uint32_t, 16>& ground) {
        if (groundAt)
            queue.WriteBuffer(air, 8ull * groundAt, ground.data(), sizeof(ground));
        // The heights stay in the buffer from frame to frame, unless another view or a new buffer took their place.
        const Held now{air.Get(), slot, shelterAt, views.at(slot).generation};
        if (!shelterAt || held == now)
            return;
        encoder.CopyBufferToBuffer(views[slot].heights, 0, air, 8ull * shelterAt, gpu::detail::shelterBytes);
        held = now;
    }

    struct Lights {
        wgpu::Buffer frame, lights, pageTable;
        wgpu::TextureView normals, pageAtlas;
        wgpu::Sampler pageCompare;
        wgpu::Buffer around; // Takes the light from all around from 64 bytes of this buffer, unless empty.
    };
    // Over the finished light of a view. `scene` is its picture with the distance of every pixel in w.
    void drops(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const gpu::detail::DropPlan& plan, const Lights& in,
               const wgpu::TextureView& scene, const wgpu::TextureView& target) {
        using namespace wgpu;
        namespace detail = gpu::detail;
        if (!falling) {
            falling = make(BufferUsage::Storage, detail::dropBytes * detail::dropCapacity, "Drops");
            behind = make(BufferUsage::Storage, 16ull * detail::behindAcross * detail::behindDown, "Light behind drops");
            for (auto& turn : turns)
                turn = make(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(detail::DropFrame), "Drop constants");
        }
        // The last frames may still read theirs, and a write to those would hold this frame back.
        now = (now + 1) % unsigned(turns.size());
        const auto& frame = turns[now];
        queue.WriteBuffer(frame, 0, &plan.frame, sizeof(plan.frame));
        if (in.around)
            encoder.CopyBufferToBuffer(in.around, 0, frame, offsetof(detail::DropFrame, around), 64);
        const auto& heights = views.at(slot).heights ? views[slot].heights : nothing;
        const BindGroupEntry seen{.binding = 23, .textureView = scene}, normals{.binding = 3, .textureView = in.normals};
        auto work = beginPass(encoder, ComputePassDescriptor{.label = "Drops"});
        work.SetPipeline(runs.behind);
        work.SetBindGroup(0, programs.group(kinds.behind, {place(20, frame), place(21, behind), seen}));
        work.DispatchWorkgroups(detail::behindAcross, detail::behindDown, 1);
        work.SetPipeline(runs.drops);
        work.SetBindGroup(0, paged ? programs.group(kinds.drops, {place(0, in.frame), normals, place(5, in.lights), place(7, in.pageTable),
                                                                 {.binding = 8, .textureView = in.pageAtlas}, {.binding = 9, .sampler = in.pageCompare},
                                                                 place(12, heights), place(20, frame), place(21, falling), place(22, behind)})
                                   : programs.group(kinds.drops, {place(0, in.frame), normals, place(5, in.lights), place(12, heights), place(20, frame),
                                                                  place(21, falling), place(22, behind)}));
        work.DispatchWorkgroups(plan.count / 64, 1, 1);
        work.End();
        const std::array entries{place(20, frame), place(21, falling), seen};
        const BindGroupDescriptor inputs{.layout = shown, .entryCount = entries.size(), .entries = entries.data()};
        const auto color = attachment(target, true);
        const RenderPassDescriptor desc{.label = "Drops", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(paint);
        pass.SetBindGroup(0, gpu.CreateBindGroup(&inputs));
        pass.Draw(4, plan.count);
        pass.End();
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
        const void* air = nullptr;
        unsigned slot = 0;
        std::uint32_t at = 0;
        unsigned generation = 0;
        bool operator==(const Held&) const = default;
    };
    Device gpu;
    ComputePrograms programs;
    struct {
        ComputeKind pack, behind, drops;
    } kinds;
    struct {
        wgpu::ComputePipeline pack, behind, drops;
    } runs;
    wgpu::BindGroupLayout shown;
    wgpu::RenderPipeline paint;
    wgpu::TextureView depth;
    wgpu::Buffer page, nothing, falling, behind;
    std::array<wgpu::Buffer, 3> turns;
    std::vector<View> views;
    Held held;
    std::uint64_t bytes = 0;
    unsigned now = 0, changes = 0;
    bool paged = false;
};

} // namespace engine::webgpu
