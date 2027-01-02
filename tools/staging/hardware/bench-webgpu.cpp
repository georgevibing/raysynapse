// SPDX-License-Identifier: MIT
#include "bench.hpp"
#include <cstring>
#include <emscripten/em_js.h>
#include <webgpu/webgpu_cpp.h>

EM_JS(void, bench_canvas, (int width, int height), {
    const canvas = document.querySelector('#surface');
    canvas.width = width;
    canvas.height = height;
});
// There is no call to present. The browser shows the canvas after this turn. Look at what it will show.
EM_JS(void, bench_present, (), { Module.witness.present(document.querySelector('#surface')); });

namespace hardware {
namespace {
constexpr auto color = wgpu::TextureFormat::RGBA8Unorm;
constexpr auto spontaneous = wgpu::CallbackMode::AllowSpontaneous;

struct NativeWords final : Words {
    wgpu::Buffer buffer;
    // Shared with the callback, which can arrive after the buffer is gone.
    enum class Map { idle, pending, mapped, failed };
    std::shared_ptr<Map> map = std::make_shared<Map>(Map::idle);
};
struct NativePicture final : Picture {
    wgpu::Texture texture;
    wgpu::TextureView view;
};
struct NativeKernel final : Kernel {
    wgpu::BindGroupLayout set;
    wgpu::ComputePipeline pipeline;
};
struct NativeRaster final : Raster {
    wgpu::BindGroupLayout set;
    wgpu::RenderPipeline pipeline;
};
struct NativeSurface final : Surface { wgpu::Surface surface; };

struct Machine {
    wgpu::Device device = wgpu::Device::Acquire(emscripten_webgpu_get_device());
    wgpu::QuerySet clock;
};

// WebGPU derives every barrier from the use of a resource. The state that the caller names has no call here.
class NativeCommands final : public Commands {
  public:
    explicit NativeCommands(Machine& m) : gpu(m), encoder(m.device.CreateCommandEncoder()) {}
    void transition(Object&, std::span<const State>, std::span<const State>) override {}
    void alias(Picture&, std::span<const State>, Picture&, std::span<const State>) override {
        throw Unsupported("WebGPU pictures cannot share memory");
    }
    void dispatch(Kernel& kernel, std::span<const Bound> bound, rhi::Groups groups) override {
        const auto pass = set(kernel, bound);
        pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        pass.End();
    }
    void dispatchIndirect(Kernel& kernel, std::span<const Bound> bound, Words& arguments, std::uint64_t offset) override {
        const auto pass = set(kernel, bound);
        pass.DispatchWorkgroupsIndirect(dynamic_cast<NativeWords&>(arguments).buffer, offset);
        pass.End();
    }
    void begin(Picture& picture, Load load, Store store, std::span<const float, 4> clear, const Clock* clock) override {
        const wgpu::RenderPassColorAttachment attachment{
            .view = dynamic_cast<NativePicture&>(picture).view,
            .loadOp = load == Load::load ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear, // A discard starts at zero.
            .storeOp = store == Store::store ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard,
            .clearValue = {clear[0], clear[1], clear[2], clear[3]}};
        wgpu::RenderPassDescriptor info{.colorAttachmentCount = 1, .colorAttachments = &attachment};
        wgpu::PassTimestampWrites stamps{};
        if (clock) {
            stamps.querySet = gpu.clock;
            stamps.beginningOfPassWriteIndex = clock->first;
            stamps.endOfPassWriteIndex = clock->last;
            info.timestampWrites = &stamps;
        }
        pass = encoder.BeginRenderPass(&info);
    }
    void end() override {
        pass.End();
        pass = nullptr;
    }
    void draw(Raster& raster, std::span<const Bound> bound) override {
        auto& program = dynamic_cast<NativeRaster&>(raster);
        pass.SetPipeline(program.pipeline);
        if (!bound.empty()) pass.SetBindGroup(0, group(program.set, bound));
        pass.Draw(3);
    }
    void bind(Raster& raster, Words& vertices, unsigned, Words& indices) override {
        pass.SetPipeline(dynamic_cast<NativeRaster&>(raster).pipeline);
        pass.SetVertexBuffer(0, dynamic_cast<NativeWords&>(vertices).buffer);
        pass.SetIndexBuffer(dynamic_cast<NativeWords&>(indices).buffer, wgpu::IndexFormat::Uint16);
    }
    void drawIndexed(unsigned count) override { pass.DrawIndexed(count); }
    void drawIndirect(Words& arguments, std::uint64_t offset) override {
        pass.DrawIndexedIndirect(dynamic_cast<NativeWords&>(arguments).buffer, offset);
    }
    void copy(Words& from, Words& to, std::uint64_t bytes) override {
        encoder.CopyBufferToBuffer(dynamic_cast<NativeWords&>(from).buffer, 0, dynamic_cast<NativeWords&>(to).buffer, 0, bytes);
    }
    void copy(Picture& from, Words& to) override {
        const wgpu::TexelCopyTextureInfo source{.texture = dynamic_cast<NativePicture&>(from).texture};
        const wgpu::TexelCopyBufferInfo target{
            .layout = {.bytesPerRow = Bench::footprint(from.extent).rowPitch, .rowsPerImage = from.extent.height},
            .buffer = dynamic_cast<NativeWords&>(to).buffer};
        const wgpu::Extent3D size{from.extent.width, from.extent.height, 1};
        encoder.CopyTextureToBuffer(&source, &target, &size);
    }
    void resolve(Clock clock, Words& to) override {
        encoder.ResolveQuerySet(gpu.clock, clock.first, clock.last - clock.first + 1, dynamic_cast<NativeWords&>(to).buffer, 0);
    }
    wgpu::CommandBuffer finish() { return encoder.Finish(); }

  private:
    wgpu::ComputePassEncoder set(Kernel& kernel, std::span<const Bound> bound) {
        auto& program = dynamic_cast<NativeKernel&>(kernel);
        auto compute = encoder.BeginComputePass();
        compute.SetPipeline(program.pipeline);
        compute.SetBindGroup(0, group(program.set, bound));
        return compute;
    }
    wgpu::BindGroup group(const wgpu::BindGroupLayout& layout, std::span<const Bound> bound) const {
        std::vector<wgpu::BindGroupEntry> entries;
        for (const auto& b : bound) {
            wgpu::BindGroupEntry entry{.binding = b.slot};
            if (b.slot >= firstWords) entry.buffer = dynamic_cast<NativeWords&>(*b.object).buffer;
            else entry.textureView = dynamic_cast<NativePicture&>(*b.object).view;
            entries.push_back(entry);
        }
        const wgpu::BindGroupDescriptor info{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return gpu.device.CreateBindGroup(&info);
    }
    Machine& gpu;
    wgpu::CommandEncoder encoder;
    wgpu::RenderPassEncoder pass;
};

class NativeBench final : public Bench {
  public:
    explicit NativeBench(Options options) {
        if (!gpu.device) throw std::runtime_error("Missing preinitialized WebGPU device");
        if (!options.clock) return;
        if (!gpu.device.HasFeature(wgpu::FeatureName::TimestampQuery)) throw Unsupported("This WebGPU device has no timestamps");
        const wgpu::QuerySetDescriptor info{.type = wgpu::QueryType::Timestamp, .count = 16};
        gpu.clock = gpu.device.CreateQuerySet(&info);
    }
    std::string name() const override {
        wgpu::AdapterInfo info;
        if (gpu.device.GetAdapterInfo(&info) != wgpu::Status::Success) throw std::runtime_error("WebGPU adapter information unavailable");
        std::string result;
        for (std::string_view field : {info.vendor, info.architecture, info.device, info.description}) {
            if (field.empty()) continue;
            if (!result.empty()) result += ' ';
            result += field;
        }
        return result;
    }
    bool shares() const override { return false; }
    double tick() const override { return 1; }
    // The specification fixes this table. No sRGB format takes storage.
    bool supports(Format format, Access access) const override { return format == Format::rgba8 || access != Access::storageWrite; }

    std::shared_ptr<Words> words(Memory kind, std::uint64_t bytes, std::span<const std::byte> initial) override {
        auto words = std::make_shared<NativeWords>();
        using enum wgpu::BufferUsage;
        const wgpu::BufferDescriptor info{
            .usage = kind == Memory::readback ? MapRead | CopyDst : CopySrc | CopyDst | Storage | Indirect | Vertex | Index | QueryResolve,
            .size = bytes, .mappedAtCreation = !initial.empty()};
        words->buffer = gpu.device.CreateBuffer(&info);
        if (!initial.empty()) {
            std::memcpy(words->buffer.GetMappedRange(), initial.data(), initial.size());
            words->buffer.Unmap();
        }
        words->bytes = bytes;
        words->handle = words->memory = std::uint64_t(words->buffer.Get());
        return words;
    }
    // WebGPU does not report allocation sizes. This is the size of the pixels.
    std::uint64_t need(rhi::Extent extent) const override { return std::uint64_t(extent.width) * extent.height * 4; }
    std::shared_ptr<Block> block(std::uint64_t) override { throw Unsupported("WebGPU has no memory blocks"); }
    std::shared_ptr<Picture> picture(rhi::Extent, std::shared_ptr<Block>, std::uint64_t) override { throw Unsupported("WebGPU has no memory blocks"); }
    std::shared_ptr<Picture> picture(rhi::Extent extent, Format format) override {
        if (!supports(format, Access::storageWrite)) throw Unsupported("This device cannot store to the picture format");
        using enum wgpu::TextureUsage;
        const wgpu::TextureDescriptor info{
            .usage = StorageBinding | TextureBinding | RenderAttachment | CopySrc, .size = {extent.width, extent.height, 1},
            .format = format == Format::rgba8 ? color : wgpu::TextureFormat::RGBA8UnormSrgb};
        return finish(gpu.device.CreateTexture(&info), extent);
    }
    std::shared_ptr<Kernel> kernel(std::span<const std::byte> code, std::span<const rhi::BindingSlot> slots) override {
        auto kernel = std::make_shared<NativeKernel>();
        kernel->set = layout(slots, wgpu::ShaderStage::Compute);
        const wgpu::ComputePipelineDescriptor info{.layout = layout(kernel->set), .compute = {.module = module(code)}};
        kernel->pipeline = gpu.device.CreateComputePipeline(&info);
        kernel->handle = std::uint64_t(kernel->pipeline.Get());
        return kernel;
    }
    std::shared_ptr<Raster> raster(std::span<const std::byte> vertex, std::span<const std::byte> fragment,
                                   std::span<const rhi::BindingSlot> slots, bool vertices) override {
        auto raster = std::make_shared<NativeRaster>();
        raster->set = layout(slots, wgpu::ShaderStage::Fragment);
        const wgpu::VertexAttribute attributes[]{{.format = wgpu::VertexFormat::Float32x2, .offset = 0, .shaderLocation = 0},
                                                 {.format = wgpu::VertexFormat::Float32x3, .offset = 8, .shaderLocation = 1}};
        const wgpu::VertexBufferLayout input{.stepMode = wgpu::VertexStepMode::Vertex, .arrayStride = 20, .attributeCount = 2, .attributes = attributes};
        const wgpu::ColorTargetState target{.format = color};
        const wgpu::FragmentState shade{.module = module(fragment), .targetCount = 1, .targets = &target};
        const wgpu::RenderPipelineDescriptor info{
            .layout = layout(raster->set), .vertex = {.module = module(vertex), .bufferCount = vertices ? 1u : 0u, .buffers = &input},
            .primitive = {.topology = wgpu::PrimitiveTopology::TriangleList}, .fragment = &shade};
        raster->pipeline = gpu.device.CreateRenderPipeline(&info);
        raster->handle = std::uint64_t(raster->pipeline.Get());
        return raster;
    }

    std::shared_ptr<Surface> surface(rhi::Extent extent) override {
        auto surface = std::make_shared<NativeSurface>();
        wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector canvas;
        canvas.selector = "#surface";
        const wgpu::SurfaceDescriptor info{.nextInChain = &canvas};
        surface->surface = wgpu::CreateInstance().CreateSurface(&info);
        resize(*surface, extent);
        return surface;
    }
    void resize(Surface& surface, rhi::Extent extent) override {
        surface.extent = extent;
        bench_canvas(int(extent.width), int(extent.height));
        if (!extent.width || !extent.height) return;
        const wgpu::SurfaceConfiguration info{
            .device = gpu.device, .format = color, .usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc,
            .width = extent.width, .height = extent.height, .alphaMode = wgpu::CompositeAlphaMode::Opaque};
        dynamic_cast<NativeSurface&>(surface).surface.Configure(&info);
    }
    std::shared_ptr<Picture> acquire(Surface& surface) override {
        if (!surface.extent.width || !surface.extent.height) return {};
        wgpu::SurfaceTexture current;
        dynamic_cast<NativeSurface&>(surface).surface.GetCurrentTexture(&current);
        if (current.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal) throw std::runtime_error("The canvas has no picture");
        return finish(current.texture, surface.extent);
    }

    std::shared_ptr<Commands> record() override { return std::make_shared<NativeCommands>(gpu); }
    std::uint64_t submit(std::shared_ptr<Commands> commands, Surface*) override {
        const auto list = dynamic_cast<NativeCommands&>(*commands).finish();
        const auto queue = gpu.device.GetQueue();
        queue.Submit(1, &list);
        queue.OnSubmittedWorkDone(spontaneous, [state = done, serial = ++serial](wgpu::QueueWorkDoneStatus status, wgpu::StringView) {
            if (status == wgpu::QueueWorkDoneStatus::Success) *state = std::max(*state, serial);
        });
        return serial;
    }
    void present(Surface&) override { bench_present(); }
    std::uint64_t completed() override { return *done; }
    bool read(Words& words, std::span<std::byte> out) override {
        using Map = NativeWords::Map;
        auto& source = dynamic_cast<NativeWords&>(words);
        if (*source.map == Map::failed) throw std::runtime_error("The browser could not map the readback");
        if (*source.map == Map::idle) {
            *source.map = Map::pending;
            source.buffer.MapAsync(wgpu::MapMode::Read, 0, std::size_t(source.bytes), spontaneous, [state = source.map](wgpu::MapAsyncStatus status, wgpu::StringView) {
                *state = status == wgpu::MapAsyncStatus::Success ? Map::mapped : Map::failed;
            });
        }
        if (*source.map != Map::mapped) return false;
        std::memcpy(out.data(), source.buffer.GetConstMappedRange(0, std::size_t(source.bytes)), out.size());
        source.buffer.Unmap();
        *source.map = Map::idle;
        return true;
    }

  private:
    wgpu::ShaderModule module(std::span<const std::byte> code) const {
        wgpu::ShaderSourceWGSL source;
        source.code = std::string_view(reinterpret_cast<const char*>(code.data()), code.size());
        const wgpu::ShaderModuleDescriptor info{.nextInChain = &source};
        return gpu.device.CreateShaderModule(&info);
    }
    wgpu::BindGroupLayout layout(std::span<const rhi::BindingSlot> slots, wgpu::ShaderStage stage) const {
        std::vector<wgpu::BindGroupLayoutEntry> entries;
        for (const auto& slot : slots) {
            wgpu::BindGroupLayoutEntry entry{.binding = slot.slot, .visibility = stage};
            if (slot.slot >= firstWords) entry.buffer.type = wgpu::BufferBindingType::Storage;
            else if (slot.slot >= firstStore) entry.storageTexture = {.access = wgpu::StorageTextureAccess::WriteOnly, .format = color};
            else entry.texture.sampleType = wgpu::TextureSampleType::Float;
            entries.push_back(entry);
        }
        const wgpu::BindGroupLayoutDescriptor info{.entryCount = entries.size(), .entries = entries.data()};
        return gpu.device.CreateBindGroupLayout(&info);
    }
    wgpu::PipelineLayout layout(const wgpu::BindGroupLayout& set) const {
        const wgpu::PipelineLayoutDescriptor info{.bindGroupLayoutCount = 1, .bindGroupLayouts = &set};
        return gpu.device.CreatePipelineLayout(&info);
    }
    static std::shared_ptr<Picture> finish(wgpu::Texture texture, rhi::Extent extent) {
        auto picture = std::make_shared<NativePicture>();
        picture->texture = std::move(texture);
        picture->view = picture->texture.CreateView();
        picture->extent = extent;
        picture->bytes = std::uint64_t(extent.width) * extent.height * 4;
        picture->handle = picture->memory = std::uint64_t(picture->texture.Get());
        return picture;
    }
    Machine gpu;
    std::shared_ptr<std::uint64_t> done = std::make_shared<std::uint64_t>(0);
    std::uint64_t serial = 0;
};
} // namespace

std::unique_ptr<Bench> Bench::open(Options options) { return std::make_unique<NativeBench>(options); }
} // namespace hardware
