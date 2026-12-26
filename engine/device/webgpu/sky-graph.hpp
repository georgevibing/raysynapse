#pragma once
// Runs the passes of a list on WebGPU: see ../sky-graph.hpp. Mirrors d3d12/sky-graph.hpp. The programs compile in the
// background. Each view is one submission, so queue writes stay ordered with the passes that read them.

#include "compute.hpp"
#include "timing.hpp"
#include "../sky-graph.hpp"
#include <vector>

namespace engine::webgpu {

class SkyGraph {
  public:
    using Load = ComputePrograms::Load;
    // `given`: the first items, which give() sets. It keeps `from` until something wants the programs.
    void create(const Device& device, Load from, std::span<const gpu::detail::SkyProgram> list, std::uint32_t given) {
        gpu = device;
        load = std::move(from);
        why.clear();
        programs = list;
        count = given;
        wanted = false;
        kinds.clear();
        runs.assign(list.size(), {});
        images.clear();
        bytes = 0;
        ready_ = false;
        wgpu::SamplerDescriptor desc{.magFilter = wgpu::FilterMode::Linear, .minFilter = wgpu::FilterMode::Linear, .mipmapFilter = wgpu::MipmapFilterMode::Linear};
        smooth = gpu.CreateSampler(&desc);
        desc.addressModeU = desc.addressModeV = desc.addressModeW = wgpu::AddressMode::Repeat;
        wrap = gpu.CreateSampler(&desc);
    }
    // Loads the programs and has them compiled in the background, the first time that something needs them. Whether they
    // are there. `more` adds what else must be there with them.
    template <class More>
    [[nodiscard]] bool want(const More& more) {
        if (!wanted) {
            wanted = true;
            builder.begin(gpu, true);
            try {
                for (std::size_t i = 0; i < programs.size(); ++i) {
                    kinds.push_back(kind(programs[i]));
                    builder.add(runs[i], programs[i].name, load(programs[i].name), kinds[i], programs[i].entry);
                }
                more(builder, load);
            } catch (const std::exception& e) { // The sky goes on without them and says why.
                why = e.what();
            }
            load = nullptr;
        }
        return ready_ = ready_ || (why.empty() && builder.arrived());
    }
    // Why they will never be ready. Empty while there is hope.
    [[nodiscard]] std::string fault() const { return why.empty() ? builder.fault() : why; }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }
    [[nodiscard]] const wgpu::Buffer& buffer(std::uint32_t id) const { return images.at(id).buffer; }
    [[nodiscard]] const wgpu::TextureView& view(std::uint32_t id) const { return images.at(id).all; }
    // Goes up when any image is a new one.
    [[nodiscard]] unsigned generation() const { return changes; }
    void give(std::uint32_t id, const wgpu::TextureView& texture) {
        if (images.size() <= id)
            images.resize(id + 1);
        images[id].all = texture;
    }

    // Makes and drops what the items say, and sends the constants. Before the first run() of a view.
    void begin(const wgpu::Queue& queue, std::span<const gpu::detail::SkyItem> items, const gpu::detail::SkyList& list) {
        images.resize(std::max(images.size(), items.size()));
        for (std::uint32_t i = count; i < items.size(); ++i)
            if (!images[i].made.same(items[i]))
                make(images[i], items[i]);
        if (list.constants.empty())
            return;
        if (!constants || constants.GetSize() < list.constants.size() + gpu::detail::SkyList::BLOCK) { // The last block is bound as a whole one.
            const wgpu::BufferDescriptor desc{.label = "Sky pass constants", .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::CopySrc,
                                              .size = std::max<std::uint64_t>(4096, 2 * list.constants.size())};
            gpu.replace(constants, gpu.CreateBuffer(&desc));
        }
        queue.WriteBuffer(constants, 0, list.constants.data(), list.constants.size());
    }
    void run(const wgpu::CommandEncoder& encoder, std::span<const gpu::detail::SkyPass> passes, const char* label) {
        using namespace gpu::detail;
        wgpu::ComputePassEncoder pass;
        for (const auto& p : passes) {
            if (p.program == gpu::detail::SkyPass::COPY) {
                if (pass)
                    pass.End();
                pass = nullptr;
                const wgpu::TexelCopyTextureInfo from{.texture = images[p.uses[0].id].texture},
                    to{.texture = images[p.uses[1].id].texture, .origin = {p.origin.x, p.origin.y, p.origin.z}};
                const wgpu::Extent3D size{p.groups.x, p.groups.y, p.groups.z};
                encoder.CopyTextureToTexture(&from, &to, &size);
                continue;
            }
            if (p.program == gpu::detail::SkyPass::FILL) {
                if (pass)
                    pass.End();
                pass = nullptr;
                const auto& to = images[p.uses[1].id];
                const wgpu::TexelCopyBufferInfo from{.layout = {.offset = p.uses[0].id, .bytesPerRow = SkyList::row(to.made.size.x, to.made.format), .rowsPerImage = to.made.size.y},
                                                     .buffer = constants};
                const wgpu::TexelCopyTextureInfo into{.texture = to.texture};
                const wgpu::Extent3D size{to.made.size.x, to.made.size.y, 1};
                encoder.CopyBufferToTexture(&from, &into, &size);
                continue;
            }
            if (p.program == gpu::detail::SkyPass::PLACE) {
                if (pass)
                    pass.End();
                pass = nullptr;
                const auto& to = images[p.uses[1].id];
                const wgpu::TexelCopyBufferInfo from{.layout = {.bytesPerRow = SkyList::row(p.groups.x, to.made.format), .rowsPerImage = p.groups.y},
                                                     .buffer = images[p.uses[0].id].buffer};
                const wgpu::TexelCopyTextureInfo into{.texture = to.texture, .mipLevel = p.uses[1].level, .origin = {p.origin.x, p.origin.y, p.origin.z}};
                const wgpu::Extent3D size{p.groups.x, p.groups.y, p.groups.z};
                encoder.CopyBufferToTexture(&from, &into, &size);
                continue;
            }
            if (!pass)
                pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = label});
            std::vector<wgpu::BindGroupEntry> entries;
            const auto& program = programs[p.program];
            for (const auto& b : program.binds)
                if (b.kind == SkyBind::smooth || b.kind == SkyBind::wrap)
                    entries.push_back({.binding = b.at, .sampler = b.kind == SkyBind::smooth ? smooth : wrap});
            skyUses(program, p, [&](const SkyBinding& b, const SkyUse& use) {
                if (b.kind == SkyBind::constants)
                    entries.push_back({.binding = b.at, .buffer = constants, .offset = use.id, .size = gpu::detail::SkyList::BLOCK});
                else if (b.shape == SkyShape::numbers)
                    entries.push_back({.binding = b.at, .buffer = images[use.id].buffer});
                else
                    entries.push_back({.binding = b.at, .textureView = use.level == SkyUse::ALL ? images[use.id].all : images[use.id].levels[use.level]});
            });
            const wgpu::BindGroupDescriptor desc{.layout = kinds[p.program].layout, .entryCount = entries.size(), .entries = entries.data()};
            pass.SetPipeline(runs[p.program]);
            pass.SetBindGroup(0, gpu.CreateBindGroup(&desc));
            pass.DispatchWorkgroups(p.groups.x, p.groups.y, p.groups.z);
        }
        if (pass)
            pass.End();
    }

  private:
    [[nodiscard]] ComputeKind kind(const gpu::detail::SkyProgram& program) const {
        std::vector<wgpu::BindGroupLayoutEntry> entries;
        for (const auto& b : program.binds)
            entries.push_back(entry(b));
        const wgpu::BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.data()};
        ComputeKind made;
        made.layout = gpu.CreateBindGroupLayout(&shape);
        const wgpu::PipelineLayoutDescriptor desc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &made.layout};
        made.pipeline = gpu.CreatePipelineLayout(&desc);
        return made;
    }
    struct Image {
        gpu::detail::SkyItem made;
        wgpu::Texture texture;
        wgpu::TextureView all;
        std::vector<wgpu::TextureView> levels;
        wgpu::Buffer buffer;
    };
    static wgpu::TextureFormat format(gpu::detail::SkyFormat f) {
        return f == gpu::detail::SkyFormat::half4   ? wgpu::TextureFormat::RGBA16Float
               : f == gpu::detail::SkyFormat::byte4 ? wgpu::TextureFormat::RGBA8Unorm
               : f == gpu::detail::SkyFormat::byte2 ? wgpu::TextureFormat::RG8Unorm
               : f == gpu::detail::SkyFormat::bits2 ? wgpu::TextureFormat::RG32Uint
               : f == gpu::detail::SkyFormat::bits4 ? wgpu::TextureFormat::RGBA32Uint
                                                    : wgpu::TextureFormat::R32Float;
    }
    static wgpu::TextureViewDimension dimension(gpu::detail::SkyShape s) {
        return s == gpu::detail::SkyShape::volume   ? wgpu::TextureViewDimension::e3D
               : s == gpu::detail::SkyShape::layers ? wgpu::TextureViewDimension::e2DArray
                                                    : wgpu::TextureViewDimension::e2D;
    }
    static wgpu::BindGroupLayoutEntry entry(const gpu::detail::SkyBinding& b) {
        using enum gpu::detail::SkyBind;
        wgpu::BindGroupLayoutEntry e{.binding = b.at, .visibility = wgpu::ShaderStage::Compute};
        if (b.kind == constants)
            e.buffer.type = wgpu::BufferBindingType::Uniform;
        else if (b.kind == gpu::detail::SkyBind::smooth || b.kind == gpu::detail::SkyBind::wrap)
            e.sampler.type = wgpu::SamplerBindingType::Filtering;
        else if (b.shape == gpu::detail::SkyShape::numbers)
            e.buffer.type = b.kind == writes ? wgpu::BufferBindingType::Storage : wgpu::BufferBindingType::ReadOnlyStorage;
        else if (b.kind == writes)
            e.storageTexture = {.access = wgpu::StorageTextureAccess::WriteOnly, .format = format(b.format), .viewDimension = dimension(b.shape)};
        else
            e.texture = {.sampleType = b.kind == reads  ? wgpu::TextureSampleType::Float
                                       : b.kind == bits ? wgpu::TextureSampleType::Uint
                                                        : wgpu::TextureSampleType::UnfilterableFloat,
                         .viewDimension = dimension(b.shape),
                         .multisampled = b.kind == many};
        return e;
    }
    void make(Image& image, const gpu::detail::SkyItem& item) {
        using namespace gpu::detail;
        bytes -= image.made.bytes();
        if (image.texture)
            image.texture.Destroy();
        if (image.buffer)
            image.buffer.Destroy();
        image = {.made = item};
        ++changes;
        if (!item.wanted())
            return;
        bytes += item.bytes();
        if (item.shape == SkyShape::numbers) {
            const wgpu::BufferDescriptor desc{.label = item.name, .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst,
                                              .size = item.size.x};
            image.buffer = gpu.CreateBuffer(&desc);
            return;
        }
        const auto usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst;
        const wgpu::TextureDescriptor desc{.label = item.name,
                                           .usage = item.format == SkyFormat::byte2 ? usage : usage | wgpu::TextureUsage::StorageBinding,
                                           .dimension = item.shape == SkyShape::volume ? wgpu::TextureDimension::e3D : wgpu::TextureDimension::e2D,
                                           .size = {item.size.x, item.size.y, item.size.z},
                                           .format = format(item.format),
                                           .mipLevelCount = item.levels};
        image.texture = gpu.CreateTexture(&desc);
        const wgpu::TextureViewDescriptor whole{.dimension = dimension(item.shape)};
        image.all = image.texture.CreateView(&whole);
        for (unsigned i = 0; i < item.levels; ++i) {
            const wgpu::TextureViewDescriptor one{.dimension = dimension(item.shape), .baseMipLevel = i, .mipLevelCount = 1};
            image.levels.push_back(image.texture.CreateView(&one));
        }
    }

    Device gpu;
    ComputePrograms builder;
    std::span<const gpu::detail::SkyProgram> programs;
    std::vector<ComputeKind> kinds;
    std::vector<wgpu::ComputePipeline> runs;
    Load load; // Until they are wanted.
    std::string why;
    bool wanted = false;
    std::vector<Image> images;
    wgpu::Buffer constants;
    wgpu::Sampler smooth, wrap;
    std::uint64_t bytes = 0;
    std::uint32_t count = 0;
    unsigned changes = 0;
    bool ready_ = false;
};

} // namespace engine::webgpu
