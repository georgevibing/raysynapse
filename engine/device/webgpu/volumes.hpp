#pragma once
// Live fire and smoke of the WebGPU Pipeline. Mirrors d3d12/volumes.hpp: the plan of the frame is ../volume.hpp
// and the programs are the same. Each view is one submission, so queue writes stay ordered with the passes that
// read them. Everything here exists only with Quality::volumes. See docs/volumes.md.

#include "../hud.hpp"
#include "../volume.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace engine::webgpu {

class VolumePass {
  public:
    using Load = std::function<wgpu::ShaderModule(const char*)>;

    void create(const Device& device, const Load& load, bool pages, unsigned sceneSamples, unsigned count) {
        using namespace wgpu;
        gpu = device;
        paged = pages;
        samples = sceneSamples;
        const auto make = [&](std::initializer_list<BindGroupLayoutEntry> entries) {
            const BindGroupLayoutDescriptor desc{.entryCount = entries.size(), .entries = entries.begin()};
            return gpu.CreateBindGroupLayout(&desc);
        };
        constexpr auto CS = ShaderStage::Compute, FS = ShaderStage::Fragment;
        const auto constant = [](unsigned id, ShaderStage stage, bool moves = true) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::Uniform, .hasDynamicOffset = moves}};
        };
        const auto data = [](unsigned id, ShaderStage stage, bool writes = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .buffer = {.type = writes ? BufferBindingType::Storage : BufferBindingType::ReadOnlyStorage}};
        };
        const auto cells = [](unsigned id, ShaderStage stage, bool filtered = true) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .texture = {.sampleType = filtered ? TextureSampleType::Float : TextureSampleType::UnfilterableFloat,
                                                    .viewDimension = TextureViewDimension::e3D}};
        };
        const auto writes = [](unsigned id, TextureFormat format) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = format,
                                                           .viewDimension = TextureViewDimension::e3D}};
        };
        const auto picture = [](unsigned id, ShaderStage stage, bool filtered, bool many = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .texture = {.sampleType = filtered ? TextureSampleType::Float : TextureSampleType::UnfilterableFloat,
                                                    .multisampled = many}};
        };
        const auto smooth = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .sampler = {.type = SamplerBindingType::Filtering}};
        };
        const auto compute = [&](const BindGroupLayout& one, const char* file, const char* entry) {
            const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &one};
            const ComputePipelineDescriptor desc{.label = file, .layout = gpu.CreatePipelineLayout(&layout),
                                                 .compute = {.module = load(file), .entryPoint = entry}};
            return gpu.CreateComputePipeline(&desc);
        };
        const bool many = samples > 1;
        voxelLayout = make({constant(0, CS), picture(1, CS, true), smooth(2, CS), writes(3, HDR)});
        advectLayout = make({constant(0, CS), cells(1, CS), cells(2, CS), cells(3, CS), smooth(4, CS), writes(5, HDR), writes(6, HDR)});
        divergeLayout = make({constant(0, CS), cells(1, CS), cells(2, CS), cells(3, CS, false), writes(4, PRESSURE)});
        pressureLayout = make({constant(0, CS), cells(1, CS, false), writes(2, PRESSURE)});
        projectLayout = make({constant(0, CS), cells(1, CS, false), cells(2, CS), writes(3, HDR)});
        flyLayout = make({constant(0, CS), cells(1, CS), cells(2, CS), cells(3, CS), smooth(4, CS), data(5, CS, true)});
        measureLayout = make({constant(13, CS), cells(14, CS), smooth(15, CS), data(16, CS, true)});
        settleLayout = make({constant(13, CS), data(14, CS, true), data(15, CS, true)});
        followLayout = make({constant(13, CS), data(14, CS), data(15, CS, true)});
        if (pages) {
            const BindGroupLayoutEntry atlas{.binding = 8, .visibility = CS,
                                             .texture = {.sampleType = TextureSampleType::Depth, .viewDimension = TextureViewDimension::e2DArray}};
            const BindGroupLayoutEntry compare{.binding = 9, .visibility = CS, .sampler = {.type = SamplerBindingType::Comparison}};
            lightLayout = make({constant(0, CS, false), picture(3, CS, false), data(5, CS), data(7, CS), atlas, compare, constant(13, CS),
                                cells(14, CS), smooth(15, CS), data(16, CS), writes(17, HDR), writes(18, HDR), data(19, CS)});
        } else {
            lightLayout = make({constant(0, CS, false), picture(3, CS, false), data(5, CS), constant(13, CS), cells(14, CS), smooth(15, CS),
                                data(16, CS), writes(17, HDR), writes(18, HDR), data(19, CS)});
        }
        layerLayout = make({constant(13, FS), picture(14, FS, false, many)});
        sceneLayout = make({picture(14, FS, false, many)});
        marchLayout = make({constant(0, FS, false), data(12, FS), constant(13, FS), picture(14, FS, false), smooth(15, FS), cells(16, FS),
                            cells(17, FS), cells(18, FS), cells(19, FS)});
        joinLayout = make({constant(13, FS), picture(14, FS, false, many), smooth(15, FS), picture(16, FS, false), picture(17, FS, true),
                           picture(18, FS, true), picture(19, FS, true)});
        sparkLayout = make({constant(0, FS, false), data(12, FS), constant(13, FS | ShaderStage::Vertex), picture(14, FS, false, many), picture(17, FS, true), data(20, ShaderStage::Vertex)});
        voxels = compute(voxelLayout, "volume-voxels", "voxelMain");
        advect = compute(advectLayout, "volume-advect", "advectMain");
        diverge = compute(divergeLayout, "volume-diverge", "divergeMain");
        press = compute(pressureLayout, "volume-pressure", "pressureMain");
        project = compute(projectLayout, "volume-project", "projectMain");
        fly = compute(flyLayout, "volume-sparks", "sparkMain");
        measure = compute(measureLayout, "volume-measure", "measureMain");
        settle = compute(settleLayout, "volume-settle", "settleMain");
        followLamps = compute(followLayout, "volume-follow", "followMain");
        light = compute(lightLayout, pages ? "volume-light-pages" : "volume-light", "lightMain");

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
        const SamplerDescriptor wrap{.addressModeU = AddressMode::Repeat, .addressModeV = AddressMode::Repeat, .addressModeW = AddressMode::Repeat,
                                     .magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear};
        repeating = gpu.CreateSampler(&wrap);
        slots.resize(count);
        const BufferDescriptor frames{.label = "Volume constants", .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                      .size = count * (VIEW + 4 * STEP)};
        constants = gpu.CreateBuffer(&frames);
        const BufferDescriptor off{.label = "No fog", .usage = BufferUsage::Storage, .size = 64};
        noFog = gpu.CreateBuffer(&off);
    }
    [[nodiscard]] bool ready() const { return bool(advect); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = layerBytes;
        for (const auto& s : slots)
            all += s.velocity[0].texture ? engine::gpu::detail::volumeBytes(s.cells) : 0;
        return all;
    }

    // Makes what the jobs need. False when the browser had no memory for what an earlier frame asked for. Then
    // nothing is kept and the plan has to shrink.
    bool reserve(const wgpu::Queue& queue, const engine::gpu::detail::VolumeFrame& frame, const engine::gpu::detail::VolumePlan& plan) {
        if (std::exchange(*full, false)) {
            for (auto& s : slots)
                drop(s);
            return false;
        }
        for (const auto& job : frame.jobs) {
            auto& s = slots[job.slot];
            if (job.renew && s.cells != job.cells) {
                drop(s);
                // The answer comes later. Until then the volume draws nothing, or not all.
                gpu.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
                allocate(s, job.cells);
                gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                                  [flag = full](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView) {
                                      if (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::OutOfMemory)
                                          *flag = true;
                                  });
            }
            if (job.voxels && !job.steps.empty())
                paint(queue, s, job.slot, plan);
        }
        return true;
    }

    struct Inputs {
        wgpu::Buffer frame, lights, pageTable;
        wgpu::Buffer clouds; // What clouds leave of the sun, or empty.
        wgpu::TextureView sunMap, pageAtlas;
        wgpu::Sampler pageCompare;
    };
    // The steps of the gas and the lamps that follow it. Before anything reads the lights.
    void step(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const engine::gpu::detail::VolumeFrame& frame, const Inputs& in) {
        upload(queue, frame);
        const bool steps = std::ranges::any_of(frame.jobs, [](const auto& j) { return !j.steps.empty(); });
        if (!steps && !frame.follows)
            return;
        const wgpu::ComputePassDescriptor label{.label = "Fire and smoke"};
        auto pass = beginPass(encoder, label);
        const auto over = [&](std::size_t turn, const wgpu::ComputePipeline& program, auto&& group, auto&& when) {
            bool any = false;
            for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
                const auto& job = frame.jobs[j];
                if (turn >= job.steps.size() || !when(job))
                    continue;
                if (!any)
                    pass.SetPipeline(program);
                any = true;
                const auto offset = std::uint32_t(offsets[j] + VIEW + turn * STEP);
                pass.SetBindGroup(0, group(slots[job.slot]), 1, &offset);
                pass.DispatchWorkgroups(job.cells.x / 4, job.cells.y / 4, job.cells.z / 4);
            }
        };
        const auto always = [](const engine::gpu::detail::VolumeJob&) { return true; };
        for (std::size_t turn = 0; turn < 4; ++turn) {
            if (!turn)
                over(0, voxels, [](Slot& s) { return s.groups.voxels; }, [](const auto& j) { return j.voxels; });
            over(turn, advect, [](Slot& s) { return s.groups.advect[s.now]; }, always);
            over(turn, diverge, [](Slot& s) { return s.groups.diverge[s.now]; }, always);
            for (int i = 0; i < SWEEPS; ++i) // Odd, so the last one leaves its result in pressure[0].
                over(turn, press, [to = i % 2](Slot& s) { return s.groups.pressure[to]; }, always);
            over(turn, project, [](Slot& s) { return s.groups.project; }, always);
            for (const auto& job : frame.jobs)
                if (turn < job.steps.size())
                    slots[job.slot].now ^= 1;
        }
        for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
            const auto& job = frame.jobs[j];
            if (job.steps.empty() || job.view.sparks.x <= 0)
                continue;
            const auto offset = std::uint32_t(offsets[j] + VIEW + (job.steps.size() - 1) * STEP);
            pass.SetPipeline(fly);
            pass.SetBindGroup(0, slots[job.slot].groups.fly[slots[job.slot].now], 1, &offset);
            pass.DispatchWorkgroups((unsigned(job.view.sparks.x) + 63) / 64);
        }
        for (const bool settles : {false, true})
            for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
                const auto& job = frame.jobs[j];
                if (job.steps.empty())
                    continue;
                auto& s = slots[job.slot];
                const auto offset = std::uint32_t(offsets[j]);
                pass.SetPipeline(settles ? settle : measure);
                pass.SetBindGroup(0, settles ? s.groups.settle : s.groups.measure[s.now], 1, &offset);
                const auto n = (job.cells + 7u) / 8u;
                settles ? pass.DispatchWorkgroups(1) : pass.DispatchWorkgroups(n.x, n.y, n.z);
            }
        for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
            if (frame.jobs[j].view.follow.x <= 0)
                continue;
            auto& s = slots[frame.jobs[j].slot];
            const auto offset = std::uint32_t(offsets[j]);
            pass.SetPipeline(followLamps);
            pass.SetBindGroup(0, group(followLayout, {view(13), {.binding = 14, .buffer = s.flames}, {.binding = 15, .buffer = in.lights}}), 1, &offset);
            pass.DispatchWorkgroups(1);
        }
        pass.End();
    }

    // Takes the light from everywhere from 12 bytes of a buffer. After step() and before shine().
    void around(const wgpu::CommandEncoder& encoder, const engine::gpu::detail::VolumeFrame& frame, const wgpu::Buffer& light,
                std::uint64_t at) const {
        for (std::size_t j = 0; j < frame.jobs.size(); ++j)
            encoder.CopyBufferToBuffer(light, at, constants, offsets[j] + offsetof(engine::gpu::detail::VolumeView, ambient), 12);
    }
    // Light on the smoke that is in sight. After the shadows and before the scene pass.
    void shine(const wgpu::CommandEncoder& encoder, const engine::gpu::detail::VolumeFrame& frame, const Inputs& in) {
        if (!frame.any())
            return;
        const wgpu::ComputePassDescriptor label{.label = "Light on smoke"};
        auto pass = beginPass(encoder, label);
        pass.SetPipeline(light);
        for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
            const auto& job = frame.jobs[j];
            if (!job.visible)
                continue;
            auto& s = slots[job.slot];
            std::vector<wgpu::BindGroupEntry> entries{{.binding = 0, .buffer = in.frame}, {.binding = 3, .textureView = in.sunMap},
                                                      {.binding = 5, .buffer = in.lights}, view(13),
                                                      {.binding = 14, .textureView = s.gas[s.now].view}, {.binding = 15, .sampler = linear},
                                                      {.binding = 16, .buffer = s.flames}, {.binding = 17, .textureView = s.light[0].view},
                                                      {.binding = 18, .textureView = s.light[1].view},
                                                      {.binding = 19, .buffer = in.clouds ? in.clouds : noFog}};
            if (paged) {
                entries.push_back({.binding = 7, .buffer = in.pageTable});
                entries.push_back({.binding = 8, .textureView = in.pageAtlas});
                entries.push_back({.binding = 9, .sampler = in.pageCompare});
            }
            const wgpu::BindGroupDescriptor desc{.layout = lightLayout, .entryCount = entries.size(), .entries = entries.data()};
            const auto offset = std::uint32_t(offsets[j]);
            pass.SetBindGroup(0, gpu.CreateBindGroup(&desc), 1, &offset);
            const auto n = (job.cells + 7u) / 8u;
            pass.DispatchWorkgroups(n.x, n.y, n.z);
        }
        pass.End();
    }

    struct Scene {
        wgpu::TextureView colour, depth;
        wgpu::Buffer fog;    // Empty without volumetric fog.
        glm::uvec2 size{0};  // Scene pixels.
    };
    // Before the first draw() of a view.
    void open(const engine::gpu::detail::VolumeFrame& frame, const Scene& scene) {
        const glm::uvec2 layer = (scene.size + frame.layerScale - 1u) / frame.layerScale;
        if (layer.x > layerSize.x || layer.y > layerSize.y || scene.size.x > copySize.x || scene.size.y > copySize.y)
            resize(glm::max(layer, layerSize), glm::max(scene.size, copySize));
        layered = false;
    }
    // Puts jobs [begin, end) of the frame over the scene, between two render passes.
    void draw(const wgpu::CommandEncoder& encoder, const engine::gpu::detail::VolumeFrame& frame, std::size_t begin, std::size_t end, const Inputs& in,
              const Scene& scene) {
        std::vector<engine::gpu::detail::VolumeRect> all, here;
        for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
            all.push_back(frame.jobs[j].rect);
            if (j >= begin && j < end)
                here.push_back(frame.jobs[j].rect);
        }
        engine::gpu::detail::joinRects(all);
        engine::gpu::detail::joinRects(here);
        if (here.empty())
            return;
        const int across = int(frame.layerScale);
        const glm::uvec2 layer = (scene.size + frame.layerScale - 1u) / frame.layerScale;
        const auto offsetOf = [&](std::size_t j) { return std::uint32_t(offsets[j]); };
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
        if (!layered) { // One depth for the whole view. Nothing that blends changes it.
            auto pass = targets("Depth of the smoke layer", {fresh(images[0].view)}, layer);
            const auto offset = offsetOf(begin);
            pass.SetPipeline(layerState);
            pass.SetBindGroup(0, group(layerLayout, {view(13), {.binding = 14, .textureView = scene.depth}}), 1, &offset);
            for (const auto& r : all)
                fill(pass, r.over(across));
            pass.End();
            layered = true;
        }
        bool haze = false;
        {
            auto pass = targets("Smoke layer", {fresh(images[1].view, {0, 0, 0, 1}), fresh(images[2].view)}, layer);
            pass.SetPipeline(marchState);
            for (std::size_t j = begin; j < end; ++j) {
                const auto& job = frame.jobs[j];
                if (!job.visible)
                    continue;
                haze |= job.view.up.w > 0;
                auto& s = slots[job.slot];
                const auto offset = offsetOf(j);
                pass.SetBindGroup(0, group(marchLayout, {{.binding = 0, .buffer = in.frame}, {.binding = 12, .buffer = scene.fog ? scene.fog : noFog},
                                                         view(13), {.binding = 14, .textureView = images[0].view}, {.binding = 15, .sampler = linear},
                                                         {.binding = 16, .textureView = s.gas[s.now].view}, {.binding = 17, .textureView = s.velocity[0].view},
                                                         {.binding = 18, .textureView = s.light[0].view}, {.binding = 19, .textureView = s.light[1].view}}),
                                  1, &offset);
                fill(pass, job.rect.over(across));
            }
            pass.End();
        }
        if (haze) {
            auto pass = targets("Scene behind the heat", {fresh(images[3].view)}, scene.size);
            pass.SetPipeline(sceneState);
            pass.SetBindGroup(0, group(sceneLayout, {{.binding = 14, .textureView = scene.colour}}));
            for (auto r : here) { // A margin for what the heat pulls in.
                r = {glm::max(r.low - 26, glm::ivec2(0)), glm::min(r.high + 26, glm::ivec2(scene.size))};
                fill(pass, r);
            }
            pass.End();
        }
        // Any job of the group says how large the layer is. The one with haze says that it is there.
        std::size_t speaks = begin;
        for (std::size_t j = begin; j < end; ++j)
            if (frame.jobs[j].visible && (!haze || frame.jobs[j].view.up.w > 0))
                speaks = j;
        const wgpu::RenderPassColorAttachment onto{.view = scene.colour, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        auto pass = targets("Smoke over the scene", {onto}, scene.size);
        const auto offset = offsetOf(speaks);
        pass.SetPipeline(joinState);
        pass.SetBindGroup(0, group(joinLayout, {view(13), {.binding = 14, .textureView = scene.depth}, {.binding = 15, .sampler = linear},
                                                {.binding = 16, .textureView = images[0].view}, {.binding = 17, .textureView = images[1].view},
                                                {.binding = 18, .textureView = images[2].view}, {.binding = 19, .textureView = images[3].view}}),
                          1, &offset);
        for (const auto& r : here)
            fill(pass, r);
        for (std::size_t j = begin; j < end; ++j) {
            const auto& job = frame.jobs[j];
            if (!job.visible || job.view.sparks.x <= 0)
                continue;
            const auto own = offsetOf(j);
            pass.SetScissorRect(0, 0, scene.size.x, scene.size.y); // Sparks leave the box.
            pass.SetPipeline(sparkState);
            pass.SetBindGroup(0, group(sparkLayout, {{.binding = 0, .buffer = in.frame}, {.binding = 12, .buffer = scene.fog ? scene.fog : noFog}, view(13), {.binding = 14, .textureView = scene.depth}, {.binding = 17, .textureView = images[1].view},
                                                     {.binding = 20, .buffer = slots[job.slot].sparks}}),
                              1, &own);
            pass.Draw(6, unsigned(job.view.sparks.x));
        }
        pass.End();
    }

  private:
    static constexpr auto PRESSURE = wgpu::TextureFormat::RG32Float, LAYER_DEPTH = wgpu::TextureFormat::R32Float;
    static constexpr std::uint64_t STEP = (sizeof(engine::gpu::detail::VolumeStep) + 255) / 256 * 256, VIEW = (sizeof(engine::gpu::detail::VolumeView) + 255) / 256 * 256;
    static constexpr int SWEEPS = 9;
    struct Groups {
        wgpu::BindGroup voxels, project, settle;
        std::array<wgpu::BindGroup, 2> advect, diverge, pressure, measure, fly;
    };
    struct Slot {
        glm::uvec3 cells{0};
        std::array<Image, 2> velocity, gas, pressure, light;
        Image solids, pattern;
        glm::uvec2 patternSize{0};
        wgpu::Buffer sums, flames, sparks;
        Groups groups;
        std::uint64_t painted = ~std::uint64_t(0);
        unsigned now = 0; // Which gas is the latest.
    };

    [[nodiscard]] wgpu::BindGroupEntry view(unsigned id) const { return {.binding = id, .buffer = constants, .size = sizeof(engine::gpu::detail::VolumeView)}; }
    [[nodiscard]] wgpu::BindGroup group(const wgpu::BindGroupLayout& layout, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }
    [[nodiscard]] Image image(glm::uvec3 n, wgpu::TextureFormat format, wgpu::TextureUsage usage, wgpu::TextureDimension dimension, const char* label) const {
        const wgpu::TextureDescriptor desc{.label = label, .usage = usage, .dimension = dimension, .size = {n.x, n.y, n.z}, .format = format};
        Image out;
        out.texture = gpu.CreateTexture(&desc);
        out.view = out.texture.CreateView();
        return out;
    }
    void drop(Slot& s) const {
        for (auto* each : {&s.velocity[0], &s.velocity[1], &s.gas[0], &s.gas[1], &s.pressure[0], &s.pressure[1], &s.light[0], &s.light[1], &s.solids, &s.pattern})
            if (each->texture)
                each->texture.Destroy();
        for (auto* each : {&s.sums, &s.flames, &s.sparks})
            if (*each)
                each->Destroy();
        s = {};
    }
    void allocate(Slot& s, glm::uvec3 n) const {
        using namespace wgpu;
        const auto cells = [&](glm::uvec3 size, TextureFormat format, const char* label) {
            return image(size, format, TextureUsage::StorageBinding | TextureUsage::TextureBinding, TextureDimension::e3D, label);
        };
        for (int i = 0; i < 2; ++i) {
            s.velocity[i] = cells(n, HDR, "Gas flow");
            s.gas[i] = cells(n, HDR, "Gas");
            s.pressure[i] = cells(n, PRESSURE, "Gas pressure");
            s.light[i] = cells((n + 1u) / 2u, HDR, "Light on smoke");
        }
        s.solids = cells(n, HDR, "Solids in gas");
        const BufferDescriptor sums{.label = "Flame sums", .usage = BufferUsage::Storage, .size = 5 * 8 * 4};
        const BufferDescriptor flames{.label = "Flame light", .usage = BufferUsage::Storage, .size = 10 * 16};
        s.sums = gpu.CreateBuffer(&sums);
        s.flames = gpu.CreateBuffer(&flames);
        const BufferDescriptor sparks{.label = "Sparks", .usage = BufferUsage::Storage, .size = engine::gpu::detail::volumeSparkBytes};
        s.sparks = gpu.CreateBuffer(&sparks);
        s.cells = n;
        const auto stepped = BindGroupEntry{.binding = 0, .buffer = constants, .size = sizeof(engine::gpu::detail::VolumeStep)};
        const auto at = [](unsigned id, const Image& i) { return BindGroupEntry{.binding = id, .textureView = i.view}; };
        const BindGroupEntry smooth{.binding = 15, .sampler = linear};
        for (unsigned g = 0; g < 2; ++g) {
            s.groups.advect[g] = group(advectLayout, {stepped, at(1, s.velocity[0]), at(2, s.gas[g]), at(3, s.solids), {.binding = 4, .sampler = linear},
                                                      at(5, s.velocity[1]), at(6, s.gas[1 - g])});
            s.groups.diverge[g] = group(divergeLayout, {stepped, at(1, s.velocity[1]), at(2, s.gas[1 - g]), at(3, s.pressure[0]), at(4, s.pressure[1])});
            s.groups.pressure[g] = group(pressureLayout, {stepped, at(1, s.pressure[1 - g]), at(2, s.pressure[g])});
            s.groups.fly[g] = group(flyLayout, {stepped, at(1, s.velocity[0]), at(2, s.gas[g]), at(3, s.solids), {.binding = 4, .sampler = linear},
                                                {.binding = 5, .buffer = s.sparks}});
            s.groups.measure[g] = group(measureLayout, {view(13), at(14, s.gas[g]), smooth, {.binding = 16, .buffer = s.sums}});
        }
        s.groups.project = group(projectLayout, {stepped, at(1, s.pressure[0]), at(2, s.velocity[1]), at(3, s.velocity[0])});
        s.groups.settle = group(settleLayout, {view(13), {.binding = 14, .buffer = s.sums}, {.binding = 15, .buffer = s.flames}});
    }
    // The picture of where solids let gas out. White without one, and then no shader reads it.
    void paint(const wgpu::Queue& queue, Slot& s, unsigned slot, const engine::gpu::detail::VolumePlan& plan) const {
        if (s.pattern.texture && s.painted == plan.patternVersion(slot))
            return;
        const auto size = glm::max(plan.patternSize(slot), glm::uvec2(1));
        if (!s.pattern.texture || s.patternSize != size) {
            if (s.pattern.texture)
                s.pattern.texture.Destroy();
            s.pattern = image({size, 1}, wgpu::TextureFormat::R8Unorm, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                              wgpu::TextureDimension::e2D, "Vents of a solid");
            s.patternSize = size;
            s.groups.voxels = group(voxelLayout, {{.binding = 0, .buffer = constants, .size = sizeof(engine::gpu::detail::VolumeStep)},
                                                  {.binding = 1, .textureView = s.pattern.view}, {.binding = 2, .sampler = repeating},
                                                  {.binding = 3, .textureView = s.solids.view}});
        }
        const std::uint8_t white = 255;
        const auto& texels = plan.pattern(slot);
        const wgpu::TexelCopyTextureInfo to{.texture = s.pattern.texture};
        const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = size.x, .rowsPerImage = size.y};
        const wgpu::Extent3D extent{size.x, size.y, 1};
        queue.WriteTexture(&to, texels.empty() ? &white : texels.data(), std::max<std::size_t>(1, texels.size()), &layout, &extent);
        s.painted = plan.patternVersion(slot);
    }
    void upload(const wgpu::Queue& queue, const engine::gpu::detail::VolumeFrame& frame) {
        std::uint64_t at = 0;
        offsets.clear();
        for (const auto& job : frame.jobs) {
            offsets.push_back(at);
            queue.WriteBuffer(constants, at, &job.view, sizeof(job.view));
            at += VIEW;
            for (const auto& each : job.steps) {
                queue.WriteBuffer(constants, at, &each, sizeof(each));
                at += STEP;
            }
        }
    }
    void resize(glm::uvec2 layer, glm::uvec2 scene) {
        constexpr std::array formats{LAYER_DEPTH, HDR, VELOCITY, HDR};
        constexpr std::array<unsigned, 4> width{4, 8, 4, 8};
        layerBytes = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (images[i].texture)
                images[i].texture.Destroy();
            const auto size = i == 3 ? scene : layer;
            images[i] = image({size, 1}, formats[i], ATTACH, wgpu::TextureDimension::e2D, "Layer of smoke");
            layerBytes += std::uint64_t(size.x) * size.y * width[i];
        }
        layerSize = layer;
        copySize = scene;
    }

    Device gpu;
    wgpu::BindGroupLayout voxelLayout, advectLayout, divergeLayout, pressureLayout, projectLayout, flyLayout, measureLayout, settleLayout, followLayout, lightLayout,
        layerLayout, sceneLayout, marchLayout, joinLayout, sparkLayout;
    wgpu::ComputePipeline voxels, advect, diverge, press, project, fly, measure, settle, followLamps, light;
    wgpu::RenderPipeline layerState, sceneState, marchState, joinState, sparkState;
    wgpu::Sampler linear, repeating;
    wgpu::Buffer constants, noFog;
    std::vector<Slot> slots;
    std::array<Image, 4> images; // Depth, light and bend of the layer, and the scene behind it.
    glm::uvec2 layerSize{0}, copySize{0};
    std::uint64_t layerBytes = 0;
    std::vector<std::uint64_t> offsets; // Of the constants of each job of the frame being recorded.
    std::shared_ptr<bool> full = std::make_shared<bool>(false);
    unsigned samples = 1;
    bool paged = false, layered = false; // The view being drawn has its layer depth.
};

} // namespace engine::webgpu
