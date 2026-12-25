#pragma once
// WebGPU resources of the terrain_layers program: for each terrain material, three texture
// arrays of four layers, the RGBA8 weight map and the factor buffer, bound as group 2.
#include "../terrain-layers.hpp"
#include "../transcode.hpp"
#include "scene-pass.hpp"

#include <array>
#include <optional>
#include <vector>

namespace engine::webgpu {

class TerrainLayerSet {
  public:
    wgpu::BindGroupLayout layout;

    void create(const wgpu::Device& device, const wgpu::Queue& queue, render::CompressionSupport support) {
        gpu = device;
        writer = queue;
        compression = support;
        const std::array entries{sampled(0, false, true), sampled(1, false, true), sampled(2, false, true),
                                 sampled(3), storage(4, FRAGMENT)};
        const wgpu::BindGroupLayoutDescriptor d{.entryCount = entries.size(), .entries = entries.data()};
        layout = gpu.CreateBindGroupLayout(&d);
        // Materials without layers draw white with layer 0 of one-texel defaults.
        Layers fallback;
        for (int kind = 0; kind < 3; ++kind) {
            const auto texel = gpu::detail::terrainDefault(kind);
            std::vector<const render::Texture*> maps(4, &texel);
            fallback.arrays[std::size_t(kind)] = array(maps);
        }
        const std::uint8_t first[4] = {255, 0, 0, 0};
        fallback.weights = weightMap(1, 1, first);
        fallback.placement = placementBuffer(gpu::detail::terrainDefaultPlacement());
        fallback.group = bindings(fallback);
        defaults = std::move(fallback);
    }
    explicit operator bool() const { return bool(layout); }

    // Upload a material's layers into `slot`, replacing what it held. Returns the bytes sent.
    std::uint64_t place(unsigned material, unsigned slot, const gpu::detail::TerrainPack& pack) {
        // Refuse a format this device cannot take before any texture is made.
        for (const auto& maps : pack.maps)
            for (const auto* map : maps)
                (void)gpu::detail::plannedTextureFormat(*map, compression, "WebGPU setTerrainLayers");
        Layers next;
        std::uint64_t bytes = 0;
        for (int kind = 0; kind < 3; ++kind) {
            const auto& maps = pack.maps[std::size_t(kind)];
            if (maps.empty()) {
                next.arrays[std::size_t(kind)] = defaults->arrays[std::size_t(kind)];
                continue;
            }
            next.arrays[std::size_t(kind)] = array(maps, &bytes);
        }
        next.weights = weightMap(pack.columns, pack.rows, pack.weights.data());
        bytes += pack.weights.size();
        next.placement = placementBuffer(pack.placement);
        bytes += sizeof(pack.placement);
        next.group = bindings(next);
        next.columns = pack.columns;
        if (slots.size() <= slot)
            slots.resize(slot + 1);
        slots[slot] = std::move(next);
        if (bySlot.size() <= material)
            bySlot.resize(material + 1, -1);
        bySlot[material] = int(slot);
        return bytes;
    }
    // Write a rectangle of the weight map of `slot`. Queue order puts it after the frames
    // already submitted and before the next.
    std::uint64_t paint(unsigned slot, std::uint32_t column, std::uint32_t row, std::uint32_t columns,
                        std::uint32_t rows, std::span<const std::uint8_t> rgba) const {
        const auto& set = slots.at(slot);
        const wgpu::TexelCopyTextureInfo out{.texture = set.weights.texture, .origin = {column, row, 0}};
        const wgpu::TexelCopyBufferLayout data{.bytesPerRow = columns * 4, .rowsPerImage = rows};
        const wgpu::Extent3D extent{columns, rows, 1};
        writer.WriteTexture(&out, rgba.data(), rgba.size(), &data, &extent);
        return rgba.size();
    }
    // The bind group for a material's draws: its layers, or the white defaults.
    [[nodiscard]] const wgpu::BindGroup& group(unsigned material) const {
        if (material < bySlot.size() && bySlot[material] >= 0)
            return slots[std::size_t(bySlot[material])].group;
        return defaults->group;
    }

  private:
    struct Layers {
        std::array<Image, 3> arrays;
        Image weights;
        wgpu::Buffer placement;
        wgpu::BindGroup group;
        std::uint32_t columns = 0;
    };
    wgpu::Device gpu;
    wgpu::Queue writer;
    render::CompressionSupport compression{};
    std::optional<Layers> defaults;
    std::vector<Layers> slots;
    std::vector<int> bySlot; // By material.

    static wgpu::TextureFormat format(render::Format f) {
        using render::Format;
        switch (f) {
        case Format::rgba8: return wgpu::TextureFormat::RGBA8Unorm;
        case Format::srgb8: return wgpu::TextureFormat::RGBA8UnormSrgb;
        case Format::bc7: return wgpu::TextureFormat::BC7RGBAUnorm;
        case Format::bc7srgb: return wgpu::TextureFormat::BC7RGBAUnormSrgb;
        case Format::astc4x4: return wgpu::TextureFormat::ASTC4x4Unorm;
        case Format::astc4x4srgb: return wgpu::TextureFormat::ASTC4x4UnormSrgb;
        case Format::etc2: return wgpu::TextureFormat::ETC2RGBA8Unorm;
        case Format::etc2srgb: return wgpu::TextureFormat::ETC2RGBA8UnormSrgb;
        default: break;
        }
        throw std::invalid_argument("Terrain layers cannot use texture format " + render::formatName(f) + " on WebGPU");
    }
    Image texture(std::uint32_t width, std::uint32_t height, std::uint32_t layers, wgpu::TextureFormat fmt,
                  std::uint32_t levels, bool array) const {
        const wgpu::TextureDescriptor desc{.label = "Terrain layers", .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = {width, height, layers},
                                           .format = fmt,
                                           .mipLevelCount = levels};
        auto made = gpu.CreateTexture(&desc);
        const wgpu::TextureViewDescriptor view{.dimension = array ? wgpu::TextureViewDimension::e2DArray
                                                                  : wgpu::TextureViewDimension::e2D};
        return {made, made.CreateView(&view)};
    }
    // Four layers: the maps in order, the last repeated for unused layers.
    Image array(const std::vector<const render::Texture*>& maps, std::uint64_t* bytes = nullptr) const {
        std::vector<gpu::detail::ResolvedTexture> ready;
        ready.reserve(maps.size());
        for (const auto* map : maps)
            ready.push_back(gpu::detail::resolveTexture(*map, compression, "WebGPU setTerrainLayers"));
        const auto& first = ready.front().texture();
        auto target = texture(first.width, first.height, 4, format(first.format), first.levels, true);
        for (std::uint32_t layer = 0; layer < 4; ++layer) {
            const auto& source = ready[std::min<std::size_t>(layer, ready.size() - 1)].texture();
            write(target.texture, source, layer);
            if (bytes && layer < ready.size())
                *bytes += source.bytes.size();
        }
        return target;
    }
    void write(const wgpu::Texture& dest, const render::Texture& src, std::uint32_t layer) const {
        const auto block = render::blockEdge(src.format), size = render::blockBytes(src.format);
        std::size_t used = 0;
        for (std::uint32_t mip = 0; mip < src.levels; ++mip) {
            const auto columns = (std::max(1u, src.width >> mip) + block - 1) / block;
            const auto rows = (std::max(1u, src.height >> mip) + block - 1) / block;
            const std::uint64_t length = std::uint64_t(columns) * size * rows;
            if (length > src.bytes.size() - used)
                throw std::runtime_error("Truncated mip in terrain layer map " + src.name);
            const wgpu::TexelCopyTextureInfo out{.texture = dest, .mipLevel = mip, .origin = {0, 0, layer}};
            const wgpu::TexelCopyBufferLayout data{.bytesPerRow = columns * size, .rowsPerImage = rows};
            const wgpu::Extent3D extent{columns * block, rows * block, 1};
            writer.WriteTexture(&out, src.bytes.data() + used, length, &data, &extent);
            used += length;
        }
    }
    Image weightMap(std::uint32_t columns, std::uint32_t rows, const std::uint8_t* rgba) const {
        auto target = texture(columns, rows, 1, wgpu::TextureFormat::RGBA8Unorm, 1, false);
        const wgpu::TexelCopyTextureInfo out{.texture = target.texture};
        const wgpu::TexelCopyBufferLayout data{.bytesPerRow = columns * 4, .rowsPerImage = rows};
        const wgpu::Extent3D extent{columns, rows, 1};
        writer.WriteTexture(&out, rgba, std::size_t(columns) * rows * 4, &data, &extent);
        return target;
    }
    wgpu::Buffer placementBuffer(const gpu::detail::TerrainPlacementData& data) const {
        const wgpu::BufferDescriptor desc{.label = "Terrain layers", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst,
                                          .size = sizeof(data)};
        auto made = gpu.CreateBuffer(&desc);
        writer.WriteBuffer(made, 0, &data, sizeof(data));
        return made;
    }
    wgpu::BindGroup bindings(const Layers& l) const {
        const std::array entries{bind(0, l.arrays[0].view), bind(1, l.arrays[1].view), bind(2, l.arrays[2].view),
                                 bind(3, l.weights.view), bind(4, l.placement)};
        const wgpu::BindGroupDescriptor d{.layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        return gpu.CreateBindGroup(&d);
    }
};
} // namespace engine::webgpu
