// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <utility>
#include <vector>

namespace engine::webgpu {

[[nodiscard]] inline wgpu::Sampler sampler(const wgpu::Device& device, gpu::rhi::Edge edge, gpu::rhi::Filter filter) {
    const auto blend = filter == gpu::rhi::Filter::linear ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
    const auto address = edge == gpu::rhi::Edge::mirror ? wgpu::AddressMode::MirrorRepeat : wgpu::AddressMode::ClampToEdge;
    const wgpu::SamplerDescriptor desc{.addressModeU = address,
                                       .addressModeV = address,
                                       .magFilter = blend,
                                       .minFilter = blend};
    return device.CreateSampler(&desc);
}

// Effects that are written once, in a browser. The browser orders the work and keeps what submitted work reads.
class EffectContext {
    static constexpr unsigned STRIDE = 256; // The largest offset alignment that a device may ask for.

  public:
    static constexpr unsigned flights = 1; // The browser orders writes and submissions.
    using Modules = std::function<wgpu::ShaderModule(const char* file)>;
    struct Kernel {
        wgpu::BindGroupLayout bindings;
        wgpu::ComputePipeline program;
        wgpu::Sampler sampler, compare;
        std::vector<gpu::rhi::Slot> slots;
        unsigned constantBytes = 0;
    };
    // Both free their memory at once and not when the browser collects them.
    struct Image {
        wgpu::Texture texture;
        wgpu::TextureView view;
        Image() = default;
        Image(Image&& other) noexcept { swap(other); }
        Image& operator=(Image&& other) noexcept {
            Image(std::move(other)).swap(*this);
            return *this;
        }
        ~Image() {
            if (texture)
                texture.Destroy();
        }

      private:
        void swap(Image& other) noexcept {
            std::swap(texture, other.texture);
            std::swap(view, other.view);
        }
    };
    struct Buffer {
        wgpu::Buffer buffer;
        Buffer() = default;
        explicit Buffer(wgpu::Buffer made) : buffer(std::move(made)) {}
        Buffer(Buffer&& other) noexcept { std::swap(buffer, other.buffer); }
        Buffer& operator=(Buffer&& other) noexcept {
            Buffer old(std::move(other));
            std::swap(buffer, old.buffer);
            return *this;
        }
        ~Buffer() {
            if (buffer)
                buffer.Destroy();
        }
    };
    struct Block {
        Buffer buffer;
        std::vector<std::byte> sent; // What it holds, unless the graphics card wrote a part.
    };
    struct Source {
        wgpu::TextureView view;
        wgpu::Buffer buffer;
        bool operator==(const Source& other) const {
            return view.Get() == other.view.Get() && buffer.Get() == other.buffer.Get();
        }
    };
    struct Lent {
        Source source;
    };
    // What the programs of the scene are made for.
    struct SceneLayout {
        wgpu::BindGroupLayout bindings;
        unsigned samples = 1;
    };
    struct Backdrop {
        wgpu::BindGroup beside;
        wgpu::RenderPipeline program;
    };
    // The open pass of the scene, with its first group bound. Later draws bind their own maps again.
    struct Scene {
        const wgpu::RenderPassEncoder& pass;

        // The program takes the direction of depth from the first vertex.
        void draw(const Backdrop& backdrop, bool reversed) const {
            pass.SetPipeline(backdrop.program);
            if (backdrop.beside)
                pass.SetBindGroup(1, backdrop.beside);
            pass.Draw(3, 1, reversed ? 3 : 0);
        }
    };
    class Tables {
        friend class EffectContext;
        Buffer constants;
        std::vector<std::byte> sent; // The constants that the buffer holds.
        std::vector<bool> known;     // Whether it holds any.
        std::vector<wgpu::BindGroup> groups;
    };

    class Recorder {
      public:
        explicit Recorder(const wgpu::CommandEncoder& commands) : encoder(commands) {}
        void patch(const Block& block, std::uint64_t at, const Lent& from, std::uint64_t offset, std::uint64_t bytes) {
            encoder.CopyBufferToBuffer(from.source.buffer, offset, block.buffer.buffer, at, bytes);
        }
        void begin(const char* label) {
            pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = label});
            program = nullptr;
        }
        // Dispatches see the writes of those before them.
        void order(std::span<const gpu::rhi::Change<EffectContext>>) {}
        void borrow(std::span<const Lent* const>) {}
        void again(const Lent&) {}
        void give(std::span<const Lent* const>) {}
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, gpu::rhi::Groups groups) {
            if (std::exchange(program, kernel.program.Get()) != kernel.program.Get())
                pass.SetPipeline(kernel.program);
            pass.SetBindGroup(0, tables.groups[index]);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        }
        void end() {
            pass.End();
            pass = nullptr;
        }

      private:
        const wgpu::CommandEncoder& encoder;
        wgpu::ComputePassEncoder pass;
        WGPUComputePipeline program = nullptr;
    };

    EffectContext(const wgpu::Device& owner, Modules source) : device(owner), modules(std::move(source)) {}
    [[nodiscard]] unsigned flight() const { return 0; }

    [[nodiscard]] Kernel kernel(const gpu::rhi::KernelDesc& desc) {
        using namespace wgpu;
        using enum gpu::rhi::BindingAccess;
        constexpr auto compute = ShaderStage::Compute;
        Kernel made;
        made.slots.assign(desc.slots.begin(), desc.slots.end());
        made.constantBytes = desc.constantBytes;
        std::vector<BindGroupLayoutEntry> entries;
        for (const auto& slot : desc.slots) {
            BindGroupLayoutEntry entry{.binding = slot.number, .visibility = compute};
            if (slot.access == uniform)
                entry.buffer = {.type = BufferBindingType::Uniform};
            else if (slot.access == sample)
                entry.texture = {.sampleType = slot.texel == gpu::rhi::Texel::exact   ? TextureSampleType::UnfilterableFloat
                                               : slot.texel == gpu::rhi::Texel::depth ? TextureSampleType::Depth
                                                                                      : TextureSampleType::Float,
                                 .viewDimension = slot.shape == gpu::rhi::Shape::layers ? TextureViewDimension::e2DArray
                                                                                        : TextureViewDimension::e2D,
                                 .multisampled = slot.multisampled};
            else if (slot.access == store)
                entry.storageTexture = {.access = StorageTextureAccess::WriteOnly,
                                        .format = native(slot.format)};
            else if (slot.compare) {
                entry.sampler = {.type = SamplerBindingType::Comparison};
                const SamplerDescriptor depth{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear,
                                              .compare = CompareFunction::GreaterEqual};
                made.compare = device.CreateSampler(&depth);
            } else if (slot.access == gpu::rhi::BindingAccess::sampler) {
                entry.sampler = {.type = desc.filter == gpu::rhi::Filter::linear ? SamplerBindingType::Filtering
                                                                                 : SamplerBindingType::NonFiltering};
                made.sampler = webgpu::sampler(device, desc.edge, desc.filter);
            } else
                entry.buffer = {.type = slot.access == storageRead ? BufferBindingType::ReadOnlyStorage : BufferBindingType::Storage};
            entries.push_back(entry);
        }
        const BindGroupLayoutDescriptor shape{.label = desc.label, .entryCount = entries.size(), .entries = entries.data()};
        made.bindings = device.CreateBindGroupLayout(&shape);
        const PipelineLayoutDescriptor layoutDesc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &made.bindings};
        const auto layout = device.CreatePipelineLayout(&layoutDesc);
        const ComputePipelineDescriptor program{.label = desc.label, .layout = layout,
                                                .compute = {.module = modules(desc.file), .entryPoint = desc.entry}};
        made.program = device.CreateComputePipeline(&program);
        return made;
    }
    [[nodiscard]] Image image(const gpu::rhi::ImageDesc& wanted) {
        const wgpu::TextureDescriptor desc{.label = wanted.label,
                                           .usage = wgpu::TextureUsage::StorageBinding | wgpu::TextureUsage::TextureBinding,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = {wanted.size.width, wanted.size.height, 1},
                                           .format = native(wanted.format)};
        Image made;
        made.texture = device.CreateTexture(&desc);
        made.view = made.texture.CreateView();
        return made;
    }
    [[nodiscard]] Image picture(const gpu::rhi::ImageDesc& wanted, std::span<const std::byte> texels) {
        const wgpu::TextureDescriptor desc{.label = wanted.label,
                                           .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                                           .size = {wanted.size.width, wanted.size.height, 1},
                                           .format = native(wanted.format),
                                           .mipLevelCount = wanted.levels};
        Image made;
        made.texture = device.CreateTexture(&desc);
        made.view = made.texture.CreateView();
        for (unsigned level = 0; level < wanted.levels; ++level) {
            const wgpu::Extent3D size{std::max(1u, wanted.size.width >> level), std::max(1u, wanted.size.height >> level), 1};
            const wgpu::TexelCopyTextureInfo out{.texture = made.texture, .mipLevel = level};
            const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = size.width * gpu::rhi::texelBytes(wanted.format), .rowsPerImage = size.height};
            const auto bytes = std::size_t(rows.bytesPerRow) * size.height;
            device.GetQueue().WriteTexture(&out, texels.first(bytes).data(), bytes, &rows, &size);
            texels = texels.subspan(bytes);
        }
        return made;
    }
    [[nodiscard]] Backdrop backdrop(const SceneLayout& scene, const gpu::rhi::BackdropDesc& wanted, const Image* beside) {
        using namespace wgpu;
        Backdrop made;
        std::array groups{scene.bindings, BindGroupLayout()};
        if (beside) {
            const BindGroupLayoutEntry sampled{.binding = 0, .visibility = ShaderStage::Fragment,
                                               .texture = {.sampleType = TextureSampleType::Float}};
            const BindGroupLayoutDescriptor schema{.label = wanted.label, .entryCount = 1, .entries = &sampled};
            groups[1] = device.CreateBindGroupLayout(&schema);
            const auto entry = bind(0, beside->view);
            const BindGroupDescriptor bound{.label = wanted.label, .layout = groups[1], .entryCount = 1, .entries = &entry};
            made.beside = device.CreateBindGroup(&bound);
        }
        const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = beside ? 2u : 1u, .bindGroupLayouts = groups.data()};
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        const BlendComponent over{.operation = BlendOperation::Add, .srcFactor = BlendFactor::One, .dstFactor = BlendFactor::OneMinusSrcAlpha};
        const BlendState blend{.color = over, .alpha = over};
        if (wanted.over) {
            colors[0].blend = &blend;
            colors[1].writeMask = ColorWriteMask::None;
        }
        const FragmentState fragment{.module = modules(wanted.pixel), .entryPoint = wanted.pixelEntry, .targetCount = colors.size(),
                                     .targets = colors.data()};
        const DepthStencilState equal{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = CompareFunction::Equal};
        const RenderPipelineDescriptor desc{.label = wanted.label,
                                            .layout = device.CreatePipelineLayout(&layout),
                                            .vertex = {.module = modules(wanted.vertex), .entryPoint = wanted.vertexEntry},
                                            .primitive = {.topology = PrimitiveTopology::TriangleList},
                                            .depthStencil = &equal,
                                            .multisample = {.count = scene.samples},
                                            .fragment = &fragment};
        made.program = device.CreateRenderPipeline(&desc);
        return made;
    }
    [[nodiscard]] Buffer buffer(const gpu::rhi::BufferDesc& desc) {
        return make(desc.label, wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, desc.bytes);
    }
    [[nodiscard]] Block block(const gpu::rhi::BufferDesc& desc) {
        return {make(desc.label, wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst, desc.bytes), {}};
    }
    [[nodiscard]] Source write(Block& block, std::span<const std::byte> bytes, bool patched) {
        if (bytes.size() > block.buffer.buffer.GetSize())
            throw std::invalid_argument("The constants do not fit their block");
        if (!std::ranges::equal(block.sent, bytes)) {
            device.GetQueue().WriteBuffer(block.buffer.buffer, 0, bytes.data(), bytes.size());
            block.sent.assign(bytes.begin(), bytes.end());
        }
        if (patched)
            block.sent.clear();
        return {.buffer = block.buffer.buffer};
    }
    [[nodiscard]] Source source(const Image& image) const { return {.view = image.view}; }
    [[nodiscard]] Source source(const Buffer& buffer) const { return {.buffer = buffer.buffer}; }
    [[nodiscard]] Tables tables(const gpu::rhi::TableBudget& budget) {
        if (budget.constantBytes > STRIDE)
            throw std::invalid_argument("The constants of an effect exceed 256 bytes");
        Tables made;
        made.groups.resize(budget.tables);
        if (budget.constantBytes) {
            made.constants = make("Constants of an effect", wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
                                  std::uint64_t(budget.tables) * STRIDE);
            made.sent.resize(std::size_t(budget.tables) * STRIDE);
            made.known.resize(budget.tables);
        }
        return made;
    }
    void fill(Tables& tables, unsigned index, const Kernel& kernel, std::span<const Source> sources) {
        using enum gpu::rhi::BindingAccess;
        if (index >= tables.groups.size() || sources.size() != gpu::rhi::resources(kernel.slots) ||
            (kernel.constantBytes && !tables.constants.buffer))
            throw std::invalid_argument("A binding table does not match its kernel");
        std::vector<wgpu::BindGroupEntry> entries;
        auto source = sources.begin();
        for (const auto& slot : kernel.slots) {
            if (slot.block)
                entries.push_back(bind(slot.number, (source++)->buffer));
            else if (slot.access == uniform) {
                auto slice = bind(slot.number, tables.constants.buffer);
                slice.offset = std::uint64_t(index) * STRIDE;
                slice.size = kernel.constantBytes;
                entries.push_back(slice);
            } else if (slot.access == gpu::rhi::BindingAccess::sampler)
                entries.push_back(bind(slot.number, slot.compare ? kernel.compare : kernel.sampler));
            else if (slot.access == sample || slot.access == store)
                entries.push_back(bind(slot.number, (source++)->view));
            else
                entries.push_back(bind(slot.number, (source++)->buffer));
        }
        const wgpu::BindGroupDescriptor desc{.layout = kernel.bindings, .entryCount = entries.size(), .entries = entries.data()};
        tables.groups[index] = device.CreateBindGroup(&desc);
    }
    // Each write is a call out of the module, so equal constants are not sent again.
    void constants(Tables& tables, unsigned index, std::span<const std::byte> bytes) {
        if (index >= tables.groups.size() || bytes.size() > STRIDE || (!bytes.empty() && tables.known.empty()))
            throw std::invalid_argument("A binding table does not match its constants");
        if (bytes.empty())
            return;
        const auto held = std::span(tables.sent).subspan(std::size_t(index) * STRIDE, bytes.size());
        if (tables.known[index] && std::ranges::equal(held, bytes))
            return;
        device.GetQueue().WriteBuffer(tables.constants.buffer, std::uint64_t(index) * STRIDE, bytes.data(), bytes.size());
        std::ranges::copy(bytes, held.begin());
        tables.known[index] = true;
    }
    void idle() {}

  private:
    [[nodiscard]] Buffer make(const char* label, wgpu::BufferUsage usage, std::uint64_t bytes) const {
        const wgpu::BufferDescriptor desc{.label = label, .usage = usage, .size = bytes};
        return Buffer(device.CreateBuffer(&desc));
    }
    [[nodiscard]] static wgpu::TextureFormat native(gpu::rhi::Format format) {
        switch (format) {
        case gpu::rhi::Format::rgba16f: return HDR;
        case gpu::rhi::Format::rgb9e5: return wgpu::TextureFormat::RGB9E5Ufloat;
        case gpu::rhi::Format::none: break;
        }
        throw std::invalid_argument("Unknown image format of an effect");
    }
    wgpu::Device device;
    Modules modules;
};

} // namespace engine::webgpu
