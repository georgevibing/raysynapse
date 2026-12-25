#pragma once
// Output pass of the WebGPU Pipeline: automatic exposure and the extended-range
// canvas. Mirrors d3d12/output.hpp. The resolve writes exposed linear colour and
// its luminance into a view-sized RGBA16F image, or its history alone where that is
// the same picture (detail::showsHistory). This pass meters the image, adapts the
// view's exposure on the GPU and maps it to the canvas or target. Readings come
// back through mapAsync and never block the page.

#include "bloom.hpp"
#include "scene-pass.hpp"
#include "../hud.hpp"
#include "../output.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

namespace engine::webgpu {

class OutputPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets);
    static constexpr unsigned SPARE = 8;    // Readback buffers that may be in flight.
    static constexpr unsigned STRIDE = 256; // Bytes of state per view slot, as output.slang lays them out.

    void create(const wgpu::Device& device, const wgpu::ShaderModule& meterModule,
                const wgpu::ShaderModule& adaptModule, const wgpu::ShaderModule& vs, const wgpu::ShaderModule& ps) {
        using namespace wgpu;
        gpu = device;
        const auto make = [&](std::initializer_list<BindGroupLayoutEntry> entries) {
            const BindGroupLayoutDescriptor desc{.entryCount = entries.size(), .entries = entries.begin()};
            return gpu.CreateBindGroupLayout(&desc);
        };
        const auto compute = ShaderStage::Compute;
        const auto texture = [](unsigned id, ShaderStage stage) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage,
                                        .texture = {.sampleType = TextureSampleType::UnfilterableFloat}};
        };
        const auto writable = [](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .buffer = {.type = BufferBindingType::Storage}};
        };
        meterLayout = make({uniform(0, compute), texture(1, compute), writable(2)});
        adaptLayout = make({uniform(0, compute), writable(2), writable(3)});
        showLayout = make({uniform(0, FRAGMENT), texture(1, FRAGMENT), storage(4, FRAGMENT), sampled(5), sampler(6)});
        const auto pipelineLayout = [&](const BindGroupLayout& one) {
            const PipelineLayoutDescriptor desc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &one};
            return gpu.CreatePipelineLayout(&desc);
        };
        const ComputePipelineDescriptor meterDesc{.layout = pipelineLayout(meterLayout),
                                                  .compute = {.module = meterModule, .entryPoint = "meterScene"}};
        meter = gpu.CreateComputePipeline(&meterDesc);
        const ComputePipelineDescriptor adaptDesc{.layout = pipelineLayout(adaptLayout),
                                                  .compute = {.module = adaptModule, .entryPoint = "adaptExposure"}};
        adapt = gpu.CreateComputePipeline(&adaptDesc);
        vertexModule = vs;
        pixelModule = ps;
        showPipelineLayout = pipelineLayout(showLayout);
        sdr = show(OUTPUT);
        constexpr size_t frameBytes = 256; // Uniform offsets align to 256 bytes.
        const BufferDescriptor frames{.label = "Output and exposure", .usage = BufferUsage::Uniform | BufferUsage::CopyDst,
                                      .size = frameBytes * SLOTS};
        for (auto& set : constants)
            set = gpu.CreateBuffer(&frames);
        const BufferDescriptor histogram{.label = "Output and exposure", .usage = BufferUsage::Storage, .size = gpu::detail::outputBins * 8};
        bins = gpu.CreateBuffer(&histogram); // WebGPU zeroes new buffers.
        const BufferDescriptor state{.label = "Output and exposure", .usage = BufferUsage::Storage | BufferUsage::CopySrc, .size = SLOTS * STRIDE};
        states = gpu.CreateBuffer(&state);
        // The linear resolve reads its view's state as bind group 1.
        const BindGroupLayoutEntry viewState{.binding = 0, .visibility = FRAGMENT,
                                             .buffer = {.type = BufferBindingType::ReadOnlyStorage}};
        const BindGroupLayoutDescriptor stateShape{.entryCount = 1, .entries = &viewState};
        stateLayout = gpu.CreateBindGroupLayout(&stateShape);
        views.resize(SLOTS);
        adaptGroups.resize(SLOTS);
        stateGroups.resize(SLOTS);
        for (unsigned i = 0; i < SLOTS; ++i) {
            for (unsigned turn = 0; turn < TURNS; ++turn)
                adaptGroups[i][turn] = group(adaptLayout, {slice(i, turn), bind(2, bins), bind(3, states)});
            auto entry = bind(0, states);
            entry.offset = i * STRIDE;
            entry.size = 32;
            stateGroups[i] = group(stateLayout, {entry});
        }
        inbox = std::make_shared<Inbox>();
        // Views without the bloom pyramid bind a black texel the display pass never reads.
        const wgpu::TextureDescriptor black{.label = "No bloom", .usage = wgpu::TextureUsage::TextureBinding,
                                            .dimension = wgpu::TextureDimension::e2D, .size = {1, 1, 1},
                                            .format = HDR};
        noGlow = gpu.CreateTexture(&black).CreateView();
        edges = BloomPyramid::mirrored(gpu);
    }
    // Quality::bloomPyramid: the pyramid's two programs from engine_stage_bloom.
    void createBloom(const wgpu::ShaderModule& downModule, const wgpu::ShaderModule& upModule) {
        bloom.create(gpu, downModule, upModule, SLOTS);
    }
    [[nodiscard]] bool ready() const { return bool(meter); }
    [[nodiscard]] const wgpu::BindGroupLayout& viewStateLayout() const { return stateLayout; }
    [[nodiscard]] const wgpu::BindGroup& viewState(unsigned slot) const { return stateGroups.at(slot); }
    void enableHdr() {
        if (!hdr)
            hdr = show(HDR);
    }

    // The resolve target for a view, made on first use and again when its size changes.
    const wgpu::TextureView& prepare(unsigned slot, unsigned width, unsigned height) {
        auto& view = views.at(slot);
        if (view.texture && view.texture.GetWidth() == width && view.texture.GetHeight() == height)
            return view.view;
        const wgpu::TextureDescriptor desc{.label = "Linear display",
                                           .usage = ATTACH,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = {width, height, 1},
                                           .format = HDR};
        if (view.texture)
            release(slot); // The groups read the image being replaced.
        view.texture = gpu.CreateTexture(&desc);
        view.view = view.texture.CreateView();
        return view.view;
    }
    // The image encode() reads this frame: the view's resolve target, or the resolved history when
    // that already is the picture. levels makes the bloom pyramid's images for it on first use.
    // Throws if Quality::bloomPyramid was not reserved.
    void read(const wgpu::Queue& queue, unsigned slot, const wgpu::TextureView& image, unsigned width, unsigned height,
              bool levels) {
        if (levels && !bloom.ready())
            throw std::logic_error("The bloom pyramid was not created");
        auto& view = views.at(slot);
        const auto& glow = levels ? bloom.prepare(queue, slot, image, width, height) : noGlow;
        if (view.glow.Get() != glow.Get() || view.width != width || view.height != height) {
            view.glow = glow;
            view.width = width;
            view.height = height;
            view.sources.clear(); // Never keep the images of another size alive.
        }
        auto known = std::ranges::find(view.sources, image.Get(), [](const auto& s) { return s.view.Get(); });
        if (known == view.sources.end()) {
            if (view.sources.size() == BloomPyramid::SOURCES)
                view.sources.erase(view.sources.begin());
            Source next{.view = image};
            for (unsigned turn = 0; turn < TURNS; ++turn) {
                next.meter[turn] = group(meterLayout, {slice(slot, turn), bind(1, image), bind(2, bins)});
                next.show[turn] = group(showLayout, {slice(slot, turn), bind(1, image), bind(4, states), bind(5, glow),
                                                     bind(6, edges)});
            }
            view.sources.push_back(std::move(next));
            known = view.sources.end() - 1;
        }
        view.source = unsigned(known - view.sources.begin());
    }
    void release(unsigned slot) {
        auto& view = views.at(slot);
        if (view.texture)
            view.texture.Destroy();
        view = {};
        if (bloom.ready())
            bloom.release(slot);
    }
    // After the resolve pass. Writes the view's constants, meters and adapts when
    // automatic, then maps the linear image into output.
    // generation stamps the reading so a slot given to another view drops it.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const gpu::detail::OutputFrame& frame,
                const wgpu::TextureView& output, bool hdrOutput, std::uint32_t generation) {
        const unsigned slot = frame.view.x;
        auto& view = views.at(slot);
        // This is the last pass of a frame. A write to constants it still reads would hold the whole next
        // frame back until it ends, so write only changes, and those to the set the last frame did not read.
        auto next = frame;
        if (next.exposure.y <= 0)
            next.frame.x = 0; // Only an adapting view uses the frame number.
        if (!view.written || std::memcmp(&view.shown, &next, sizeof(next)) != 0) {
            view.turn = (view.turn + 1) % TURNS;
            queue.WriteBuffer(constants[view.turn], slot * 256, &next, sizeof(next));
            view.shown = next;
            view.written = true;
        }
        const auto& source = view.sources.at(view.source);
        if (frame.exposure.y > 0) {
            auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Exposure"});
            pass.SetPipeline(meter);
            pass.SetBindGroup(0, source.meter[view.turn]);
            pass.DispatchWorkgroups((frame.view.y / 2 + 16) / 16, (frame.view.z / 2 + 16) / 16, 1);
            pass.SetPipeline(adapt);
            pass.SetBindGroup(0, adaptGroups[slot][view.turn]);
            pass.DispatchWorkgroups(1, 1, 1);
            pass.End();
            pending = take();
            if (pending.buffer) {
                encoder.CopyBufferToBuffer(states, slot * STRIDE, pending.buffer, 0, 32);
                pending.slot = slot;
                pending.generation = generation;
            }
        }
        if (hdrOutput && !hdr)
            throw std::logic_error("Enable the HDR output before drawing it");
        if (frame.view.w > 0)
            bloom.encode(encoder, slot);
        auto color = attachment(output);
        const wgpu::RenderPassDescriptor desc{.label = "Output", .colorAttachmentCount = 1,
                                              .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(hdrOutput ? hdr : sdr);
        pass.SetBindGroup(0, source.show[view.turn]);
        pass.Draw(3);
        pass.End();
    }

    // Call after the submission that holds the last encode. Starts its readback.
    void submitted() {
        if (!pending.buffer)
            return;
        auto box = inbox;
        auto buffer = pending.buffer;
        const unsigned slot = pending.slot;
        const auto generation = pending.generation;
        pending = {};
        buffer.MapAsync(wgpu::MapMode::Read, 0, 32, wgpu::CallbackMode::AllowSpontaneous,
                        [box, buffer, slot, generation](wgpu::MapAsyncStatus status, wgpu::StringView) {
                            if (status == wgpu::MapAsyncStatus::Success) {
                                float values[8];
                                std::memcpy(values, buffer.GetConstMappedRange(0, 32), sizeof(values));
                                box->readings.push_back({slot, generation, gpu::detail::parseReading(values)});
                            }
                            // A failed map keeps the buffer usable: unmapping an unmapped buffer is allowed.
                            if (buffer.GetMapState() == wgpu::BufferMapState::Mapped)
                                buffer.Unmap();
                            box->idle.push_back(buffer);
                        });
    }
    // Readings that arrived since the last call.
    template <class Read> void poll(Read&& read) {
        if (!inbox)
            return;
        for (const auto& [slot, generation, reading] : inbox->readings)
            read(slot, generation, reading);
        inbox->readings.clear();
    }

  private:
    static constexpr unsigned TURNS = 2; // Sets of constants, so a frame never writes what the last one reads.
    using Groups = std::array<wgpu::BindGroup, TURNS>;
    struct Source {
        wgpu::TextureView view;
        Groups meter, show;
    };
    struct View {
        wgpu::Texture texture;
        wgpu::TextureView view, glow;
        unsigned width = 0, height = 0;
        std::vector<Source> sources; // Groups for each image the view has read.
        unsigned source = 0;         // The one read this frame.
        unsigned turn = 0;           // The set of constants that holds shown.
        gpu::detail::OutputFrame shown{};
        bool written = false;
    };
    struct Inbox {
        struct Arrived {
            unsigned slot;
            std::uint32_t generation;
            gpu::ExposureReading reading;
        };
        std::vector<Arrived> readings;
        std::vector<wgpu::Buffer> idle;
    };
    struct Pending {
        wgpu::Buffer buffer;
        unsigned slot = 0;
        std::uint32_t generation = 0;
    };
    wgpu::Device gpu;
    wgpu::ComputePipeline meter, adapt;
    wgpu::RenderPipeline sdr, hdr;
    wgpu::BindGroupLayout meterLayout, adaptLayout, showLayout, stateLayout;
    wgpu::PipelineLayout showPipelineLayout;
    wgpu::ShaderModule vertexModule, pixelModule;
    std::array<wgpu::Buffer, TURNS> constants;
    wgpu::Buffer bins, states;
    std::vector<View> views;
    BloomPyramid bloom;
    wgpu::TextureView noGlow;
    wgpu::Sampler edges;
    std::vector<Groups> adaptGroups;
    std::vector<wgpu::BindGroup> stateGroups;
    std::shared_ptr<Inbox> inbox;
    Pending pending;
    unsigned created = 0;

    wgpu::BindGroupEntry slice(unsigned slot, unsigned turn) const {
        auto entry = bind(0, constants[turn]);
        entry.offset = slot * 256;
        entry.size = sizeof(gpu::detail::OutputFrame);
        return entry;
    }
    wgpu::BindGroup group(const wgpu::BindGroupLayout& schema, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = schema, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }
    // A free readback buffer, or none when all are still on their way.
    Pending take() {
        if (!inbox->idle.empty()) {
            Pending next{inbox->idle.back()};
            inbox->idle.pop_back();
            return next;
        }
        if (created == SPARE)
            return {};
        ++created;
        const wgpu::BufferDescriptor desc{.label = "Output and exposure", .usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst, .size = 32};
        return {gpu.CreateBuffer(&desc)};
    }
    wgpu::RenderPipeline show(wgpu::TextureFormat format) const {
        using namespace wgpu;
        const ColorTargetState target{.format = format};
        const FragmentState fragment{.module = pixelModule, .entryPoint = "psOutput", .targetCount = 1,
                                     .targets = &target};
        const RenderPipelineDescriptor desc{
            .label = "Output",
            .layout = showPipelineLayout,
            .vertex = {.module = vertexModule, .entryPoint = "vsOutput"},
            .primitive = {.topology = PrimitiveTopology::TriangleList, .cullMode = CullMode::None},
            .fragment = &fragment};
        return gpu.CreateRenderPipeline(&desc);
    }
};

} // namespace engine::webgpu
