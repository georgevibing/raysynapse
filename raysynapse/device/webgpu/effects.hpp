// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <emscripten.h>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::webgpu {

[[nodiscard]] inline wgpu::Sampler sampler(const wgpu::Device& device, gpu::rhi::Edge edge, gpu::rhi::Filter filter, bool repeats = false,
                                           bool across = false, unsigned anisotropy = 16) {
    const bool nearest = filter == gpu::rhi::Filter::nearest;
    const auto blend = nearest ? wgpu::FilterMode::Nearest : wgpu::FilterMode::Linear;
    const auto address = repeats                             ? wgpu::AddressMode::Repeat
                         : edge == gpu::rhi::Edge::mirror ? wgpu::AddressMode::MirrorRepeat
                                                           : wgpu::AddressMode::ClampToEdge;
    const auto other = across ? wgpu::AddressMode::ClampToEdge : address;
    const wgpu::SamplerDescriptor desc{.addressModeU = address,
                                       .addressModeV = other,
                                       .addressModeW = other,
                                       .magFilter = blend,
                                       .minFilter = blend,
                                       .mipmapFilter = nearest ? wgpu::MipmapFilterMode::Nearest : wgpu::MipmapFilterMode::Linear,
                                       .maxAnisotropy = std::uint16_t(filter == gpu::rhi::Filter::anisotropic ? anisotropy : 1)};
    return device.CreateSampler(&desc);
}

// WebGPU implementation of the effect context used by the shared effects. WebGPU orders submitted work and keeps the
// resources it uses alive.
class EffectContext {
    static constexpr unsigned STRIDE = 256; // Largest minUniformBufferOffsetAlignment a device can require.

  public:
    // Queue writes and submissions are ordered by WebGPU. Two sets of constants are still alternated, because writing
    // a buffer used by the previous frame would stall the next one.
    static constexpr unsigned flights = 2;
    using Modules = std::function<wgpu::ShaderModule(const char* file)>;
    // `later` compiles the program in the background, otherwise it is compiled when first drawn. Program::behind
    // controls its priority.
    using Screens = std::function<Prepared(const Program&, bool later)>;
    struct Kernel {
        // Filled asynchronously, possibly after the kernel was destroyed.
        struct Program {
            wgpu::ComputePipeline made;
            wgpu::RenderPipeline draws; // For a kernel that draws in the scene.
            std::string fault;

            // Returns the callback for asynchronous pipeline creation, which stores the pipeline or its error.
            template<class Pipeline>
            [[nodiscard]] static auto arrives(std::shared_ptr<Program> to, const char* label, Pipeline Program::* place) {
                return [to = std::move(to), name = std::string(label), place](wgpu::CreatePipelineAsyncStatus, Pipeline done, wgpu::StringView why) {
                    (*to).*place = std::move(done);
                    if (!((*to).*place))
                        to->fault = name + ": " + std::string(std::string_view(why));
                };
            }
        };
        wgpu::BindGroupLayout bindings;
        std::shared_ptr<Program> program;
        Prepared drawn; // Used instead of `program` by full-screen passes.
        bool later = false;
        std::vector<wgpu::Sampler> samplers; // For the sampler slots, in slot order.
        std::vector<gpu::rhi::Slot> slots;
        unsigned constantBytes = 0;
    };
    // Image and Buffer release their GPU memory in the destructor instead of waiting for garbage collection.
    struct Image {
        wgpu::Texture texture;
        wgpu::TextureView view;
        std::array<wgpu::TextureView, 2> planes; // Depth and stencil views.
        std::vector<wgpu::TextureView> levels;   // Per level, for images with several levels and for cubes.
        float alpha = 0;                         // Initial alpha of a cleared target.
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
            std::swap(planes, other.planes);
            std::swap(levels, other.levels);
            std::swap(alpha, other.alpha);
        }
    };
    // Pending readback. Shared, because the callback can run after the buffer was destroyed.
    struct Return {
        enum { free, recorded, sent, here } state = free;
        wgpu::Buffer buffer;
    };
    struct Buffer {
        wgpu::Buffer buffer;
        std::shared_ptr<Return> back; // Readback state of a CPU-readable buffer.
        Buffer() = default;
        explicit Buffer(wgpu::Buffer made) : buffer(std::move(made)) {}
        Buffer(Buffer&& other) noexcept { std::swap(buffer, other.buffer), std::swap(back, other.back); }
        Buffer& operator=(Buffer&& other) noexcept {
            Buffer old(std::move(other));
            std::swap(buffer, old.buffer), std::swap(back, old.back);
            return *this;
        }
        ~Buffer() {
            if (buffer)
                buffer.Destroy();
        }
    };
    struct Request {
        Buffer buffer;
        std::shared_ptr<gpu::rhi::Fit> answer; // Shared with the callback, which can outlive this object.
        [[nodiscard]] gpu::rhi::Fit state() const { return *answer; }
    };
    struct Set {
        std::vector<Image> images;
        std::vector<Buffer> buffers;
        std::vector<std::pair<const char*, std::shared_ptr<gpu::rhi::Fit>>> answers; // One result per resource, likewise shared.
        [[nodiscard]] gpu::rhi::Fit state() const {
            auto all = gpu::rhi::Fit::yes;
            for (const auto& [label, fit] : answers)
                all = std::max(all, *fit);
            return all;
        }
        [[nodiscard]] const char* missing() const {
            const auto at = std::ranges::find_if(answers, [](const auto& each) { return *each.second == gpu::rhi::Fit::no; });
            return at == answers.end() ? nullptr : at->first;
        }
    };
    struct Block {
        struct Turn {
            Buffer buffer;
            std::vector<std::byte> sent; // Last uploaded contents, without regions written by the GPU.
        };
        std::array<Turn, flights> turns;
        unsigned last = 0; // Index of the last written buffer.
    };
    struct Source {
        wgpu::TextureView view;
        wgpu::Buffer buffer;
        std::uint64_t offset = 0, bytes = wgpu::kWholeSize; // Range within the buffer.
        bool operator==(const Source& other) const {
            return view.Get() == other.view.Get() && buffer.Get() == other.buffer.Get() && offset == other.offset && bytes == other.bytes;
        }
    };
    struct Lent {
        Source source;
    };
    struct Target {
        wgpu::TextureView view;
        bool keeps = true; // Load the existing contents.
        wgpu::TextureView second{};
        wgpu::Color background{}; // Clear value when `keeps` is false.
    };
    struct Marks {
        wgpu::RenderPassEncoder pass;
        void number(unsigned stencil) const { pass.SetStencilReference(stencil); }
    };
    // Pass layout for which scene programs are created.
    struct SceneLayout {
        wgpu::BindGroupLayout bindings;
        unsigned samples = 1;
        bool reversed = false;
    };
    struct Backdrop {
        wgpu::BindGroup beside;
        wgpu::RenderPipeline program;
    };
    class Tables {
        friend class EffectContext;
        Buffer constants;
        std::vector<std::byte> sent; // Uploaded constants of all tables.
        std::vector<bool> known;     // Per table: constants were uploaded.
        std::vector<wgpu::BindGroup> groups;
    };
    // The open scene pass with group 0 bound. Later draws rebind their material maps.
    struct Scene {
        const wgpu::RenderPassEncoder& pass;

        // The backdrop's first vertex selects the far-plane depth.
        void draw(const Backdrop& backdrop, bool reversed) const {
            pass.SetPipeline(backdrop.program);
            if (backdrop.beside)
                pass.SetBindGroup(1, backdrop.beside);
            pass.Draw(3, 1, reversed ? 3 : 0);
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, gpu::rhi::Vertices vertices, bool reversed) const {
            pass.SetPipeline(kernel.program->draws);
            pass.SetBindGroup(1, tables.groups[index]);
            pass.Draw(vertices.each, vertices.many, reversed ? 3 : 0);
        }
    };

    class Recorder {
      public:
        explicit Recorder(const wgpu::CommandEncoder& commands) : encoder(commands) {}
        void patch(const Block& block, std::uint64_t at, const Lent& from, std::uint64_t offset, std::uint64_t bytes) {
            encoder.CopyBufferToBuffer(from.source.buffer, offset, block.turns[block.last].buffer.buffer, at, bytes);
        }
        void zero(const Image&) {} // WebGPU zero-initializes new resources.
        void zero(const Buffer&) {}
        // Queue writes are executed before this encoder's commands.
        void load(EffectContext& gpu, const Buffer& to, std::span<const gpu::rhi::Piece<EffectContext>> pieces) {
            gpu::rhi::queued(pieces, [&](const auto& piece, bool late) {
                if (piece.from)
                    encoder.CopyBufferToBuffer(piece.from->buffer, piece.from->offset, to.buffer, piece.at, piece.length());
                else if (!late)
                    gpu.send(to, piece);
                else
                    portions(piece, [&](const auto& part, std::uint64_t size) {
                        const wgpu::BufferDescriptor desc{.label = "What a frame loads", .usage = wgpu::BufferUsage::CopySrc, .size = size, .mappedAtCreation = true};
                        const auto memory = gpu.device.CreateBuffer(&desc); // The browser frees it after the copy.
                        part.put({static_cast<std::byte*>(memory.GetMappedRange()), std::size_t(size)});
                        memory.Unmap();
                        encoder.CopyBufferToBuffer(memory, 0, to.buffer, part.at, size);
                    });
            });
        }
        void load(EffectContext& gpu, const Image& to, std::span<const gpu::rhi::Stroke> strokes) { gpu.load(to, strokes); }
        // Ends the compute pass. The next dispatch opens a new one.
        void copy(const Image& from, const Image& to, const gpu::rhi::Copy& box) {
            end();
            const wgpu::TexelCopyTextureInfo in{.texture = from.texture, .origin = {box.from.x, box.from.y, box.from.z}},
                out{.texture = to.texture, .mipLevel = box.level, .origin = {box.to.x, box.to.y, box.to.z}};
            const wgpu::Extent3D size{box.size.width, box.size.height, box.depth};
            encoder.CopyTextureToTexture(&in, &out, &size);
        }
        void copy(const Source& from, const Image& to, const gpu::rhi::Copy& box) {
            end();
            const wgpu::TexelCopyBufferInfo in{.layout = {.offset = from.offset,
                                                          .bytesPerRow = std::uint32_t(gpu::rhi::Copy::row(box.size.width, box.texel)),
                                                          .rowsPerImage = box.size.height},
                                               .buffer = from.buffer};
            const wgpu::TexelCopyTextureInfo out{.texture = to.texture, .mipLevel = box.level, .origin = {box.to.x, box.to.y, box.to.z}};
            const wgpu::Extent3D size{box.size.width, box.size.height, box.depth};
            encoder.CopyBufferToTexture(&in, &out, &size);
        }
        void copy(const Source& from, const Buffer& to, std::uint64_t bytes) {
            end();
            encoder.CopyBufferToBuffer(from.buffer, from.offset, to.buffer, 0, bytes);
            if (to.back)
                to.back->state = Return::recorded;
        }
        void copy(const Source& from, const Lent& to, std::span<const gpu::rhi::CopyRegion> regions) {
            end();
            for (const auto& region : regions)
                encoder.CopyBufferToBuffer(from.buffer, from.offset + region.source, to.source.buffer, to.source.offset + region.destination, region.bytes);
        }
        void copy(const Source& from, const Buffer& to, std::span<const gpu::rhi::CopyRegion> regions) {
            end();
            for (const auto& region : regions)
                encoder.CopyBufferToBuffer(from.buffer, from.offset + region.source, to.buffer, region.destination, region.bytes);
            if (to.back)
                to.back->state = Return::recorded;
        }
        void begin(const char* name) { label = name; }
        void part(const char*) {} // WebGPU does not report the progress of a lost device.
        // WebGPU synchronizes dispatches within a pass.
        void order(std::span<const gpu::rhi::Change<EffectContext>>) {}
        void borrow(std::span<const Lent* const>) {}
        void again(const Lent&) {}
        void give(std::span<const Lent* const>) {}
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, gpu::rhi::Groups groups) {
            bind(kernel, tables, index);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        }
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, const Source& counts, std::uint64_t offset) {
            bind(kernel, tables, index);
            pass.DispatchWorkgroupsIndirect(counts.buffer, counts.offset + offset);
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, const Target& target, const gpu::rhi::Area& area) {
            open(target, area);
            draw(kernel, tables, index, gpu::rhi::Vertices{}, area);
            close(target);
        }
        void open(const Target& target, gpu::rhi::Extent size) { open(target, {0, 0, size.width, size.height}); }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, gpu::rhi::Vertices vertices, const gpu::rhi::Area& part) {
            const wgpu::RenderPipeline& made = kernel.drawn;
            if (std::exchange(shown, made.Get()) != made.Get())
                drawing.SetPipeline(made);
            if (std::exchange(inside, part) != part)
                drawing.SetScissorRect(part.left, part.top, part.width, part.height);
            drawing.SetBindGroup(0, tables.groups[index]);
            drawing.Draw(vertices.each, vertices.many, 0, vertices.first);
        }
        void close(const Target&) {
            drawing.End();
            drawing = nullptr;
        }
        Marks mark(const Image& image, gpu::rhi::Extent size) {
            using enum wgpu::LoadOp;
            end();
            const wgpu::RenderPassDepthStencilAttachment target{.view = image.view,
                                                                .depthLoadOp = Clear,
                                                                .depthStoreOp = wgpu::StoreOp::Store,
                                                                .depthClearValue = 0,
                                                                .stencilLoadOp = image.planes[1] ? Clear : Undefined,
                                                                .stencilStoreOp = image.planes[1] ? wgpu::StoreOp::Store : wgpu::StoreOp::Undefined};
            const wgpu::RenderPassDescriptor desc{.label = label, .depthStencilAttachment = &target};
            drawing = beginPass(encoder, desc);
            drawing.SetViewport(0, 0, float(size.width), float(size.height), 0, 1);
            drawing.SetScissorRect(0, 0, size.width, size.height);
            return {drawing};
        }
        void marked(const Image&) {
            drawing.End();
            drawing = nullptr;
        }
        void end() {
            if (pass)
                pass.End();
            pass = nullptr;
            program = nullptr;
        }

      private:
        void bind(const Kernel& kernel, const Tables& tables, unsigned index) {
            if (!pass)
                pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = label});
            const auto& made = kernel.program->made;
            if (std::exchange(program, made.Get()) != made.Get())
                pass.SetPipeline(made);
            pass.SetBindGroup(0, tables.groups[index]);
        }
        void open(const Target& target, const gpu::rhi::Area& area) {
            end();
            std::array colors{attachment(target.view, target.keeps), wgpu::RenderPassColorAttachment{}};
            colors[0].clearValue = target.background;
            if (target.second)
                colors[1] = attachment(target.second);
            const wgpu::RenderPassDescriptor desc{.label = label, .colorAttachmentCount = target.second ? 2u : 1u,
                                                  .colorAttachments = colors.data()};
            drawing = beginPass(encoder, desc);
            drawing.SetViewport(float(area.left), float(area.top), float(area.width), float(area.height), 0, 1);
            shown = nullptr, inside = {};
        }
        const wgpu::CommandEncoder& encoder;
        const char* label = nullptr;
        wgpu::ComputePassEncoder pass; // Open from the first dispatch to the next draw.
        wgpu::RenderPassEncoder drawing;
        WGPUComputePipeline program = nullptr;
        WGPURenderPipeline shown = nullptr;
        gpu::rhi::Area inside{}; // Scissor rectangle.
    };

    EffectContext(const Device& owner, Modules source, Screens drawn)
        : device(owner), anisotropy(owner.anisotropy), turns(owner.programQueue()), modules(std::move(source)), screens(std::move(drawn)) {}
    void begin(unsigned turn) {
        current = turn;
        retired.clear(), recording = false;
        returning([](const auto& back) { back->state = Return::free; }); // The frame was abandoned.
    }
    // Call when the frame's encoder is created.
    void open() { recording = true; }
    // Call after the frame was submitted.
    void submitted() {
        retired.clear(), recording = false;
        returning([](const auto& back) {
            back->state = Return::sent;
            back->buffer.MapAsync(wgpu::MapMode::Read, 0, wgpu::kWholeMapSize, wgpu::CallbackMode::AllowSpontaneous,
                                  [back](wgpu::MapAsyncStatus status, wgpu::StringView) {
                                      back->state = status == wgpu::MapAsyncStatus::Success ? Return::here : Return::free;
                                  });
        });
    }
    [[nodiscard]] unsigned flight() const { return current; }

    [[nodiscard]] Kernel kernel(const gpu::rhi::KernelDesc& desc) {
        auto [made, shape] = layout(desc, wgpu::ShaderStage::Compute);
        const wgpu::ComputePipelineDescriptor program{.label = desc.label, .layout = shape,
                                                      .compute = {.module = modules(desc.file), .entryPoint = desc.entry}};
        made.program = std::make_shared<Kernel::Program>();
        if (!desc.later) { // Compilation is asynchronous in the browser process in either case.
            made.program->made = device.CreateComputePipeline(&program);
            return std::move(made);
        }
        // The scene occupies the queue until the programs of its first image are ready. The job holds only a weak
        // reference to the queue that owns it.
        auto start = [device = device, shape, code = program.compute.module, entry = std::string(desc.entry), label = std::string(desc.label),
                      arrives = Kernel::Program::arrives(made.program, desc.label, &Kernel::Program::made),
                      queue = std::weak_ptr<ProgramQueue>(desc.behind ? turns : nullptr)] {
            const wgpu::ComputePipelineDescriptor program{.label = label.c_str(), .layout = shape, .compute = {.module = code, .entryPoint = entry.c_str()}};
            device.CreateComputePipelineAsync(&program, wgpu::CallbackMode::AllowSpontaneous,
                                              [arrives, queue](wgpu::CreatePipelineAsyncStatus status, wgpu::ComputePipeline done, wgpu::StringView why) {
                                                  arrives(status, std::move(done), why);
                                                  if (const auto next = queue.lock())
                                                      next->done();
                                              });
        };
        if (desc.behind && turns)
            turns->add(std::move(start), true);
        else
            start();
        return std::move(made);
    }
    [[nodiscard]] static gpu::rhi::Compiled state(const Kernel& kernel) {
        using enum gpu::rhi::Compiled;
        if (!kernel.program)
            return !kernel.later || kernel.drawn.ready() ? ready : kernel.drawn.refused() ? refused : coming;
        return kernel.program->made || kernel.program->draws ? ready : kernel.program->fault.empty() ? coming : refused;
    }
    [[nodiscard]] static std::string fault(const Kernel& kernel) { return kernel.program ? kernel.program->fault : kernel.drawn.fault(); }
    [[nodiscard]] Kernel screen(const gpu::rhi::ScreenDesc& desc) {
        auto [made, shape] = layout(desc, desc.corners ? BOTH : FRAGMENT);
        const bool two = desc.second != gpu::rhi::Format::none;
        const auto vs = modules(desc.vertex), ps = modules(desc.pixel);
        using enum gpu::rhi::Blend;
        using enum wgpu::ColorWriteMask;
        Program::Target first{.format = desc.target == gpu::rhi::Format::none ? wgpu::TextureFormat::Undefined : native(desc.target)};
        if (desc.blend != none && desc.blend != light)
            first.mix = desc.blend == layer || desc.blend == stack ? mixes::covered : desc.blend == most ? mixes::most
                        : desc.blend == through ? mixes::through : mixes::over;
        if (desc.blend == layer || desc.blend == light)
            first.writes = Red | Green | Blue;
        std::vector targets{first};
        if (two) // Only `through` and programs without blending write all channels of the second target.
            targets.push_back({native(desc.second), desc.blend == through ? std::optional(mixes::sum) : std::nullopt,
                               desc.blend == none || desc.blend == through ? All : desc.blend == light ? Red | Green | Blue : None});
        Program program{shape, vs, ps, std::move(targets), desc.vertexEntry, desc.pixelEntry, std::nullopt};
        program.strip = desc.strip, program.behind = desc.behind;
        program.samples = desc.samples; // The render target selects its load operation, so `clears` and `keeps` are not used here.
        made.drawn = screens(program, desc.later);
        made.later = desc.later;
        return std::move(made);
    }
    [[nodiscard]] Image image(const gpu::rhi::ImageDesc& wanted) {
        const bool marks = wanted.format == gpu::rhi::Format::depthStencil;
        const auto written = gpu::rhi::deep(wanted.format) || wanted.drawn ? wgpu::TextureUsage::RenderAttachment
                             : wanted.either ? wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::StorageBinding
                             : wanted.stored ? wgpu::TextureUsage::StorageBinding
                                             : wgpu::TextureUsage::None;
        constexpr auto copies = wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst;
        const wgpu::TextureDescriptor desc{.label = wanted.label,
                                           .usage = written | wgpu::TextureUsage::TextureBinding | (wanted.copied ? copies : wgpu::TextureUsage::None),
                                           .dimension = wanted.shape == gpu::rhi::Shape::volume ? wgpu::TextureDimension::e3D
                                                                                                : wgpu::TextureDimension::e2D,
                                           .size = {wanted.size.width, wanted.size.height, wanted.depth},
                                           .format = native(wanted.format),
                                           .mipLevelCount = wanted.levels,
                                           .sampleCount = wanted.samples};
        const wgpu::TextureViewDescriptor whole{.dimension = dimension(wanted.shape)};
        const auto each = wanted.shape == gpu::rhi::Shape::cube ? wgpu::TextureViewDimension::e2DArray : whole.dimension;
        Image made;
        made.alpha = wanted.alpha;
        made.texture = device.CreateTexture(&desc);
        made.view = made.texture.CreateView(&whole);
        for (unsigned level = 0; (wanted.levels > 1 || each != whole.dimension) && level < wanted.levels; ++level) {
            const wgpu::TextureViewDescriptor one{.dimension = each, .baseMipLevel = level, .mipLevelCount = 1};
            made.levels.push_back(made.texture.CreateView(&one));
        }
        for (const auto aspect : {wgpu::TextureAspect::DepthOnly, wgpu::TextureAspect::StencilOnly})
            if (const wgpu::TextureViewDescriptor plane{.aspect = aspect}; marks)
                made.planes[aspect == wgpu::TextureAspect::StencilOnly] = made.texture.CreateView(&plane);
        return made;
    }
    [[nodiscard]] Image picture(const gpu::rhi::ImageDesc& wanted, std::span<const std::span<const std::byte>> texels) {
        if (texels.empty() || texels.size() > wanted.depth)
            throw std::invalid_argument("Bad layers of a picture");
        const wgpu::TextureDescriptor desc{.label = wanted.label,
                                           .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                                           .size = {wanted.size.width, wanted.size.height, wanted.depth},
                                           .format = native(wanted.format),
                                           .mipLevelCount = wanted.levels};
        const wgpu::TextureViewDescriptor whole{.dimension = dimension(wanted.shape)};
        Image made;
        made.texture = device.CreateTexture(&desc);
        made.view = made.texture.CreateView(&whole);
        const auto edge = gpu::rhi::blockEdge(wanted.format);
        for (unsigned layer = 0; layer < wanted.depth; ++layer) {
            auto rest = texels[std::min<std::size_t>(layer, texels.size() - 1)];
            for (unsigned level = 0; level < wanted.levels; ++level) {
                const auto rows = gpu::rhi::rows(wanted.format, wanted.size, level);
                const auto bytes = std::size_t(rows.all());
                if (bytes > rest.size())
                    throw std::invalid_argument("An image has fewer bytes than its size and format require");
                // Copy extents cover whole blocks, also for levels smaller than one block.
                const auto width = unsigned(rows.bytes / gpu::rhi::texelBytes(wanted.format)) * edge;
                const wgpu::Extent3D size{width, rows.count * edge, 1};
                const wgpu::TexelCopyTextureInfo out{.texture = made.texture, .mipLevel = level, .origin = {0, 0, layer}};
                const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = std::uint32_t(rows.bytes), .rowsPerImage = rows.count};
                device.GetQueue().WriteTexture(&out, rest.data(), bytes, &layout, &size);
                rest = rest.subspan(bytes);
            }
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
    [[nodiscard]] Kernel cover(const SceneLayout& scene, const gpu::rhi::CoverDesc& desc) {
        using namespace wgpu;
        using gpu::rhi::Blend, gpu::rhi::Where;
        auto [made, shape] = layout(gpu::rhi::KernelDesc{desc.vertex, desc.vertexEntry, desc.label, desc.slots},
                                    ShaderStage::Vertex | ShaderStage::Fragment, scene.bindings);
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        // Additive light. The destination is kept or scaled by the source alpha.
        const BlendState blend{.color = {.srcFactor = BlendFactor::One, .dstFactor = desc.blend == Blend::add ? BlendFactor::One : BlendFactor::SrcAlpha},
                               .alpha = {.srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}};
        if (desc.blend != Blend::none) {
            colors[0].blend = &blend;
            if (!desc.moves)
                colors[1].writeMask = ColorWriteMask::None;
        }
        const FragmentState fragment{.module = modules(desc.pixel), .entryPoint = desc.pixelEntry, .targetCount = colors.size(),
                                     .targets = colors.data()};
        const DepthStencilState depth{.format = DEPTH,
                                      .depthWriteEnabled = false,
                                      .depthCompare = desc.where == Where::empty     ? CompareFunction::Equal
                                                      : desc.where == Where::covered ? CompareFunction::NotEqual
                                                      : scene.reversed               ? CompareFunction::GreaterEqual
                                                                                     : CompareFunction::LessEqual};
        const RenderPipelineDescriptor program{.label = desc.label,
                                               .layout = shape,
                                               .vertex = {.module = modules(desc.vertex), .entryPoint = desc.vertexEntry},
                                               .primitive = {.topology = PrimitiveTopology::TriangleList},
                                               .depthStencil = &depth,
                                               .multisample = {.count = scene.samples},
                                               .fragment = &fragment};
        made.program = std::make_shared<Kernel::Program>();
        if (desc.later)
            device.CreateRenderPipelineAsync(&program, CallbackMode::AllowSpontaneous, Kernel::Program::arrives(made.program, desc.label, &Kernel::Program::draws));
        else
            made.program->draws = device.CreateRenderPipeline(&program);
        return std::move(made);
    }
    [[nodiscard]] Buffer buffer(const gpu::rhi::BufferDesc& desc) {
        if (desc.returned) {
            auto made = make(desc.label, wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst, desc.bytes);
            made.back = returns.emplace_back(std::make_shared<Return>());
            made.back->buffer = made.buffer;
            return made;
        }
        const auto more = (desc.indirect ? wgpu::BufferUsage::Indirect : wgpu::BufferUsage::None) |
                          (desc.numbers ? wgpu::BufferUsage::Vertex : wgpu::BufferUsage::None) |
                          (desc.indices ? wgpu::BufferUsage::Index : wgpu::BufferUsage::None) |
                          (desc.constants ? wgpu::BufferUsage::Uniform : wgpu::BufferUsage::None);
        return make(desc.label, wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst | more, desc.bytes);
    }
    [[nodiscard]] Request request(const gpu::rhi::BufferDesc& desc) {
        Request made;
        made.answer = asks([&] { made.buffer = buffer(desc); });
        return made;
    }
    [[nodiscard]] Set request(std::span<const gpu::rhi::ImageDesc> images, std::span<const gpu::rhi::BufferDesc> buffers) {
        Set made;
        for (const auto& desc : images)
            made.answers.emplace_back(desc.label, asks([&] { made.images.push_back(image(desc)); }));
        for (const auto& desc : buffers)
            made.answers.emplace_back(desc.label, asks([&] { made.buffers.push_back(buffer(desc)); }));
        return made;
    }
    // Queue writes take effect before the next submission, so frames in flight can share the buffer.
    void write(Buffer& buffer, std::uint64_t at, std::span<const std::byte> bytes) {
        device.GetQueue().WriteBuffer(buffer.buffer, at, bytes.data(), bytes.size());
    }
    // Also valid outside a frame, because queue writes are ordered.
    void load(const Image& to, std::span<const gpu::rhi::Stroke> strokes) {
        for (const auto& stroke : strokes) {
            const auto& [left, top, width, height] = stroke.where;
            const wgpu::TexelCopyTextureInfo out{.texture = to.texture, .origin = {left, top, 0}};
            const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = std::uint32_t(stroke.step()), .rowsPerImage = height};
            const wgpu::Extent3D size{width, height, 1};
            device.GetQueue().WriteTexture(&out, stroke.texels.data(), stroke.texels.size(), &rows, &size);
        }
    }
    void load(Buffer& to, std::span<const gpu::rhi::Piece<EffectContext>> pieces, const char*) {
        for (const auto& piece : pieces)
            send(to, piece);
    }
    [[nodiscard]] static bool free(const Buffer& buffer) { return buffer.back->state == Return::free; }
    [[nodiscard]] static bool take(Buffer& buffer, std::span<std::byte> to, bool = false) {
        if (buffer.back->state != Return::here)
            return false;
        const auto read = buffer.buffer.ReadMappedRange(0, to.data(), to.size());
        buffer.buffer.Unmap();
        buffer.back->state = Return::free;
        return read == wgpu::Status::Success;
    }
    // Submitted work may use destroyed resources, but a submission must not reference them, so they are kept until
    // the recorded frame is submitted.
    void retire(Buffer&& old) { retire(Retired{.buffer = std::move(old)}); }
    void retire(Image&& old) { retire(Retired{.image = std::move(old)}); }
    void retire(Block&& old) {
        for (auto& turn : old.turns)
            retire(std::move(turn.buffer));
    }
    [[nodiscard]] Block block(const gpu::rhi::BufferDesc& desc) {
        Block made;
        for (auto& turn : made.turns)
            turn.buffer = make(desc.label, wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst, desc.bytes);
        return made;
    }
    [[nodiscard]] Source write(Block& block, std::span<const std::byte> bytes, bool patched) {
        auto& turn = block.turns[block.last = current];
        if (bytes.size() > turn.buffer.buffer.GetSize())
            throw std::invalid_argument("The constants do not fit their block");
        if (!std::ranges::equal(turn.sent, bytes)) {
            device.GetQueue().WriteBuffer(turn.buffer.buffer, 0, bytes.data(), bytes.size());
            turn.sent.assign(bytes.begin(), bytes.end());
        }
        if (patched)
            turn.sent.clear();
        return {.buffer = turn.buffer.buffer};
    }
    [[nodiscard]] static Source part(Source whole, std::uint64_t at, std::uint64_t bytes) {
        whole.offset += at, whole.bytes = bytes;
        return whole;
    }
    [[nodiscard]] Source source(const Image& image) const { return {.view = image.view}; }
    [[nodiscard]] Source source(const Buffer& buffer) const { return {.buffer = buffer.buffer}; }
    [[nodiscard]] Source source(const Image& image, unsigned level) const {
        return image.levels.empty() ? source(image) : Source{.view = image.levels.at(level)};
    }
    [[nodiscard]] Source source(const Image& image, gpu::rhi::Plane plane) const { return {.view = image.planes[unsigned(plane)]}; }
    [[nodiscard]] Target target(const Image& image, unsigned level = 0) const { return target(image, level, Target()); }
    [[nodiscard]] Target target(const Image& image, unsigned level, const Target& second) const {
        return {image.levels.empty() ? image.view : image.levels.at(level), false, second.view, {0, 0, 0, image.alpha}};
    }
    [[nodiscard]] Target target(const Image& image, const Image& other) const { return target(image, 0, {.view = other.view}); }
    [[nodiscard]] static constexpr unsigned texelBytes(gpu::rhi::Format format, unsigned) {
        return format == gpu::rhi::Format::rg16fStored ? 8 : gpu::rhi::texelBytes(format);
    }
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
        const auto stretch = [](unsigned number, const Source& of) {
            return wgpu::BindGroupEntry{.binding = number, .buffer = of.buffer, .offset = of.offset, .size = of.bytes};
        };
        std::vector<wgpu::BindGroupEntry> entries;
        auto source = sources.begin();
        auto next = kernel.samplers.begin();
        for (const auto& slot : kernel.slots) {
            if (slot.block)
                entries.push_back(stretch(slot.number, *source++));
            else if (slot.access == uniform) {
                auto slice = bind(slot.number, tables.constants.buffer);
                slice.offset = std::uint64_t(index) * STRIDE;
                slice.size = kernel.constantBytes;
                entries.push_back(slice);
            } else if (slot.access == gpu::rhi::BindingAccess::sampler)
                entries.push_back(bind(slot.number, *next++));
            else if (slot.access == sample || slot.access == store)
                entries.push_back(bind(slot.number, (source++)->view));
            else
                entries.push_back(stretch(slot.number, *source++));
        }
        const wgpu::BindGroupDescriptor desc{.layout = kernel.bindings, .entryCount = entries.size(), .entries = entries.data()};
        tables.groups[index] = device.CreateBindGroup(&desc);
    }
    // Each write is a call from WebAssembly to JavaScript, so unchanged constants are skipped.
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

    // Bind group layout entry of a slot. `filter` is the filter of the program.
    [[nodiscard]] static wgpu::BindGroupLayoutEntry entry(const gpu::rhi::Slot& slot, wgpu::ShaderStage stage,
                                                          gpu::rhi::Filter filter = gpu::rhi::Filter::linear) {
        using namespace wgpu;
        using enum gpu::rhi::BindingAccess;
        BindGroupLayoutEntry entry{.binding = slot.number, .visibility = stage};
        if (slot.access == uniform)
            entry.buffer = {.type = BufferBindingType::Uniform};
        else if (slot.access == sample)
            entry.texture = {.sampleType = slot.texel == gpu::rhi::Texel::exact     ? TextureSampleType::UnfilterableFloat
                                           : slot.texel == gpu::rhi::Texel::depth   ? TextureSampleType::Depth
                                           : slot.texel == gpu::rhi::Texel::integer ? TextureSampleType::Uint
                                                                                    : TextureSampleType::Float,
                             .viewDimension = dimension(slot.shape),
                             .multisampled = slot.multisampled};
        else if (slot.access == store)
            entry.storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = native(slot.format), .viewDimension = dimension(slot.shape)};
        else if (slot.access == gpu::rhi::BindingAccess::sampler)
            entry.sampler = {.type = slot.compare ? SamplerBindingType::Comparison
                                     : slot.filter.value_or(filter) == gpu::rhi::Filter::nearest ? SamplerBindingType::NonFiltering
                                                                                                 : SamplerBindingType::Filtering};
        else
            entry.buffer = {.type = slot.access == storageRead ? BufferBindingType::ReadOnlyStorage : BufferBindingType::Storage};
        return entry;
    }

  private:
    // Data generated by a callback is uploaded in portions of 1 MB.
    static void portions(const gpu::rhi::Piece<EffectContext>& piece, auto&& each) {
        if (!piece.pack.call)
            return each(piece, piece.length());
        gpu::rhi::turns(std::span(&piece, 1), 1u << 20, [&](auto part, std::uint64_t size) { each(part[0], size); });
    }
    void send(const Buffer& to, const gpu::rhi::Piece<EffectContext>& piece) {
        std::vector<std::byte> packed;
        portions(piece, [&](const auto& part, std::uint64_t size) {
            if (part.pack.call)
                packed.resize(std::size_t(size)), part.put(packed);
            device.GetQueue().WriteBuffer(to.buffer, part.at, part.pack.call ? packed.data() : part.bytes.data(), std::size_t(size));
        });
    }
    struct Retired {
        Buffer buffer{};
        Image image{};
    };
    void retire(Retired&& old) {
        if (recording)
            retired.push_back(std::move(old));
    }
    // Visits the readbacks recorded in this frame.
    void returning(auto&& visit) {
        std::erase_if(returns, [](const auto& back) { return back.use_count() == 1; });
        for (const auto& back : returns)
            if (back->state == Return::recorded)
                visit(back);
    }
    std::vector<std::shared_ptr<Return>> returns;
    // With `scene` the bindings become group 1, after the group of the scene.
    [[nodiscard]] std::pair<Kernel, wgpu::PipelineLayout> layout(const auto& desc, wgpu::ShaderStage stage,
                                                                 const wgpu::BindGroupLayout& scene = {}) const {
        using namespace wgpu;
        using enum gpu::rhi::BindingAccess;
        Kernel made;
        made.slots.assign(desc.slots.begin(), desc.slots.end());
        made.constantBytes = desc.constantBytes;
        std::vector<BindGroupLayoutEntry> entries;
        for (const auto& slot : desc.slots) {
            const auto filter = slot.filter.value_or(desc.filter);
            if (slot.compare) {
                const SamplerDescriptor depth{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear,
                                              .compare = CompareFunction::GreaterEqual};
                made.samplers.push_back(device.CreateSampler(&depth));
            } else if (slot.access == gpu::rhi::BindingAccess::sampler)
                made.samplers.push_back(webgpu::sampler(device, desc.edge, filter, slot.repeats, slot.across, anisotropy));
            entries.push_back(entry(slot, stage, filter));
        }
        const BindGroupLayoutDescriptor shape{.label = desc.label, .entryCount = entries.size(), .entries = entries.data()};
        made.bindings = device.CreateBindGroupLayout(&shape);
        const std::array groups{scene, made.bindings};
        const PipelineLayoutDescriptor whole{.bindGroupLayoutCount = scene ? 2u : 1u, .bindGroupLayouts = scene ? groups.data() : &groups[1]};
        auto pipeline = device.CreatePipelineLayout(&whole);
        return {std::move(made), std::move(pipeline)};
    }
    // Checks whether the allocations of `make` succeed. The result arrives asynchronously, also for a lost device.
    // The validation scope catches the errors that views of a failed image cause.
    [[nodiscard]] std::shared_ptr<gpu::rhi::Fit> asks(auto make) const {
        struct Reply {
            gpu::rhi::Fit fit = gpu::rhi::Fit::later;
            bool refused = false, wrong = false, half = false;
            void add(wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                refused |= status != wgpu::PopErrorScopeStatus::Success || type == wgpu::ErrorType::OutOfMemory;
                if (type != wgpu::ErrorType::NoError && type != wgpu::ErrorType::OutOfMemory)
                    wrong = true, text = std::string_view(why).substr(0, 500);
                if (!std::exchange(half, true))
                    return;
                if (wrong && !refused) // A validation error without an out-of-memory error.
                    emscripten_log(EM_LOG_CONSOLE | EM_LOG_WARN, "The browser could not create an image or a buffer: %s", text.c_str());
                fit = refused || wrong ? gpu::rhi::Fit::no : gpu::rhi::Fit::yes;
            }

          private:
            std::string text;
        };
        // The scopes are popped even when `make` throws. Otherwise they would capture all later errors.
        struct Scope {
            const wgpu::Device& device;
            std::shared_ptr<Reply> reply = std::make_shared<Reply>();
            explicit Scope(const wgpu::Device& of) : device(of) {
                device.PushErrorScope(wgpu::ErrorFilter::Validation);
                device.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
            }
            Scope(const Scope&) = delete;
            ~Scope() {
                for (int i = 0; i < 2; ++i)
                    device.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                                         [to = reply](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) { to->add(status, type, why); });
            }
        } const scope(device);
        make();
        return {scope.reply, &scope.reply->fit};
    }
    [[nodiscard]] Buffer make(const char* label, wgpu::BufferUsage usage, std::uint64_t bytes) const {
        const wgpu::BufferDescriptor desc{.label = label, .usage = usage, .size = bytes};
        return Buffer(device.CreateBuffer(&desc));
    }
    [[nodiscard]] static wgpu::TextureViewDimension dimension(gpu::rhi::Shape shape) {
        return shape == gpu::rhi::Shape::volume   ? wgpu::TextureViewDimension::e3D
               : shape == gpu::rhi::Shape::layers ? wgpu::TextureViewDimension::e2DArray
               : shape == gpu::rhi::Shape::cube   ? wgpu::TextureViewDimension::Cube
                                                  : wgpu::TextureViewDimension::e2D;
    }
    [[nodiscard]] static wgpu::TextureFormat native(gpu::rhi::Format format) {
        switch (format) {
        case gpu::rhi::Format::rg16fStored: // rg16float storage textures are not supported by every browser.
        case gpu::rhi::Format::rgba16f: return HDR;
        case gpu::rhi::Format::rg16f: return VELOCITY;
        case gpu::rhi::Format::rgb9e5: return wgpu::TextureFormat::RGB9E5Ufloat;
        case gpu::rhi::Format::r8: return wgpu::TextureFormat::R8Unorm;
        case gpu::rhi::Format::r16f: return wgpu::TextureFormat::R16Float;
        case gpu::rhi::Format::rg8: return wgpu::TextureFormat::RG8Unorm;
        case gpu::rhi::Format::rgba8: return wgpu::TextureFormat::RGBA8Unorm;
        case gpu::rhi::Format::r32f: return wgpu::TextureFormat::R32Float;
        case gpu::rhi::Format::rg32f: return wgpu::TextureFormat::RG32Float;
        case gpu::rhi::Format::rg32u: return wgpu::TextureFormat::RG32Uint;
        case gpu::rhi::Format::rgba32u: return wgpu::TextureFormat::RGBA32Uint;
        case gpu::rhi::Format::rgba16u: return wgpu::TextureFormat::RGBA16Uint;
        case gpu::rhi::Format::depthStencil: return wgpu::TextureFormat::Depth24PlusStencil8;
        case gpu::rhi::Format::depth: return DEPTH;
        case gpu::rhi::Format::display: return OUTPUT;
        case gpu::rhi::Format::srgb8: return wgpu::TextureFormat::RGBA8UnormSrgb;
        case gpu::rhi::Format::bc7: return wgpu::TextureFormat::BC7RGBAUnorm;
        case gpu::rhi::Format::bc7srgb: return wgpu::TextureFormat::BC7RGBAUnormSrgb;
        case gpu::rhi::Format::astc4x4: return wgpu::TextureFormat::ASTC4x4Unorm;
        case gpu::rhi::Format::astc4x4srgb: return wgpu::TextureFormat::ASTC4x4UnormSrgb;
        case gpu::rhi::Format::etc2: return wgpu::TextureFormat::ETC2RGBA8Unorm;
        case gpu::rhi::Format::etc2srgb: return wgpu::TextureFormat::ETC2RGBA8UnormSrgb;
        case gpu::rhi::Format::none: break;
        }
        throw std::invalid_argument("Unknown image format of an effect");
    }
    wgpu::Device device;
    unsigned anisotropy;
    std::shared_ptr<ProgramQueue> turns; // Queue for programs with a lower compile priority.
    Modules modules;
    Screens screens;
    unsigned current = 0;
    std::vector<Retired> retired; // Released after the frame being recorded.
    bool recording = true;        // The first frame may have begun before construction.
};

} // namespace raysynapse::webgpu
