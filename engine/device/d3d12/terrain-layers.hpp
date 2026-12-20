#pragma once
// D3D12 resources of the terrain_layers program. Each slot holds three texture arrays of four
// layers, the RGBA8 weight map and the factor buffer. Their five views sit in the reserved
// prefix of every shader-visible heap, and a terrain draw points the MAPS table (t10 to t14,
// unused by raster programs) at its slot. Slot 0 holds one-texel defaults.
#include "../terrain-layers.hpp"
#include "../transcode.hpp"
#include "context.hpp"
#include "map-cost.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <vector>

namespace engine::gpu::d3d12 {

class TerrainLayerSet {
  public:
    static constexpr UINT VIEWS = 5;
    static constexpr UINT DESCRIPTORS = VIEWS * (1 + detail::maxTerrainMaterials);
    UINT base = 0; // First descriptor of the block in the reserved prefix.

    explicit operator bool() const { return created; }

    void create(Context& context, render::CompressionSupport support, UINT first) {
        compression = support;
        base = first;
        Slot fallback;
        Batch batch(context);
        for (int kind = 0; kind < 3; ++kind) {
            const auto texel = detail::terrainDefault(kind);
            const std::vector<const render::Texture*> maps(4, &texel);
            fallback.arrays[std::size_t(kind)] = array(context, batch, maps, nullptr);
        }
        const std::uint8_t first4[4] = {255, 0, 0, 0};
        fallback.weights = weightMap(context, batch, 1, 1, first4);
        fallback.placement = placementBuffer(context, batch, detail::terrainDefaultPlacement());
        batch.finish(context);
        slots.push_back(std::move(fallback));
        created = true;
    }

    // Upload a material's layers into `slot` (0 to 3), waiting for the copy. The caller then
    // rewrites the views of every heap. Returns the bytes sent.
    std::uint64_t place(Context& context, unsigned material, unsigned slot, const detail::TerrainPack& pack) {
        // Refuse a format this device cannot take before any texture is made.
        for (const auto& maps : pack.maps)
            for (const auto* map : maps)
                (void)detail::plannedTextureFormat(*map, compression, "D3D12 setTerrainLayers");
        Slot next;
        std::uint64_t bytes = 0;
        Batch batch(context);
        for (int kind = 0; kind < 3; ++kind) {
            const auto& maps = pack.maps[std::size_t(kind)];
            next.arrays[std::size_t(kind)] =
                maps.empty() ? slots[0].arrays[std::size_t(kind)] : array(context, batch, maps, &bytes);
        }
        next.weights = weightMap(context, batch, pack.columns, pack.rows, pack.weights.data());
        bytes += pack.weights.size();
        next.placement = placementBuffer(context, batch, pack.placement);
        bytes += sizeof(pack.placement);
        batch.finish(context); // Waits, so no frame still reads what this slot held.
        if (slots.size() <= slot + 1)
            slots.resize(slot + 2);
        slots[slot + 1] = std::move(next);
        if (bySlot.size() <= material)
            bySlot.resize(material + 1, -1);
        bySlot[material] = int(slot + 1);
        return bytes;
    }

    // Write a rectangle of a slot's weight map. Queued before the next frame; the staging
    // buffer is freed once the GPU has passed it.
    std::uint64_t paint(Context& context, unsigned slot, std::uint32_t column, std::uint32_t row,
                        std::uint32_t columns, std::uint32_t rows, std::span<const std::uint8_t> rgba) {
        std::erase_if(pending, [&](const Pending& p) { return context.finished(p.serial); });
        auto& target = *slots.at(slot + 1).weights.Get();
        const UINT pitch = (columns * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                           ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        Pending item{0, context.allocator(), {}, {}};
        item.list = context.commandList(*item.allocator.Get());
        item.staging = context.buffer(UINT64(pitch) * rows, D3D12_RESOURCE_STATE_GENERIC_READ,
                                      D3D12_HEAP_TYPE_UPLOAD, L"Terrain weight paint");
        {
            const Mapping mapped(*item.staging.Get());
            for (std::uint32_t r = 0; r < rows; ++r)
                std::memcpy(mapped.data() + std::size_t(r) * pitch, rgba.data() + std::size_t(r) * columns * 4,
                            std::size_t(columns) * 4);
        }
        transition(*item.list.Get(), target, READ, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION out{};
        out.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        out.pResource = &target;
        D3D12_TEXTURE_COPY_LOCATION in{};
        in.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        in.pResource = item.staging.Get();
        in.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, columns, rows, 1, pitch}};
        item.list->CopyTextureRegion(&out, column, row, 0, &in, nullptr);
        transition(*item.list.Get(), target, D3D12_RESOURCE_STATE_COPY_DEST, READ);
        item.serial = context.submit(*item.list.Get());
        pending.push_back(std::move(item));
        return rgba.size();
    }

    // Write the views of every slot into the reserved block of `table`.
    void views(ID3D12Device& gpu, const Descriptors& table) const {
        for (UINT s = 0; s <= detail::maxTerrainMaterials; ++s) {
            const auto& slot = s < slots.size() && slots[s].weights ? slots[s] : slots[0];
            for (UINT kind = 0; kind < 3; ++kind) {
                const auto desc = slot.arrays[kind]->GetDesc();
                D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                view.Format = desc.Format;
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                view.Texture2DArray = {0, desc.MipLevels, 0, desc.DepthOrArraySize, 0, 0};
                gpu.CreateShaderResourceView(slot.arrays[kind].Get(), &view, table.cpu(base + s * VIEWS + kind));
            }
            gpu.CreateShaderResourceView(slot.weights.Get(), nullptr, table.cpu(base + s * VIEWS + 3));
            D3D12_SHADER_RESOURCE_VIEW_DESC buffer{};
            buffer.Format = DXGI_FORMAT_UNKNOWN;
            buffer.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            buffer.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            buffer.Buffer = {0, 1, sizeof(detail::TerrainPlacementData), D3D12_BUFFER_SRV_FLAG_NONE};
            gpu.CreateShaderResourceView(slot.placement.Get(), &buffer, table.cpu(base + s * VIEWS + 4));
        }
    }
    // The first of the five views a material's terrain draws read.
    [[nodiscard]] UINT first(unsigned material) const {
        const int s = material < bySlot.size() ? bySlot[material] : -1;
        return base + UINT(s < 0 ? 0 : s) * VIEWS;
    }

  private:
    static constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct Slot {
        std::array<Resource, 3> arrays;
        Resource weights, placement;
    };
    struct Pending {
        UINT64 serial;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        Resource staging;
    };
    // One command list and its staging buffers, submitted and waited on together.
    struct Batch {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        std::vector<Resource> staging;
        explicit Batch(Context& context)
            : allocator(context.allocator()), list(context.commandList(*allocator.Get())) {}
        void finish(Context& context) { context.wait(context.submit(*list.Get())); }
    };
    render::CompressionSupport compression{.bc = true};
    std::vector<Slot> slots;
    std::vector<int> bySlot; // By material: its slot, or -1 for the defaults.
    std::vector<Pending> pending;
    bool created = false;

    // Copy `layers` subresources of one source each into `target`, from layer 0 in order.
    static void copy(Context& context, Batch& batch, ID3D12Resource& target,
                     std::span<const render::Texture* const> sources) {
        const auto desc = target.GetDesc();
        const UINT levels = desc.MipLevels;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(levels);
        std::vector<UINT> rows(levels);
        std::vector<UINT64> rowSizes(levels);
        UINT64 bytes = 0;
        context.gpu->GetCopyableFootprints(&desc, 0, levels, 0, layouts.data(), rows.data(), rowSizes.data(), &bytes);
        for (UINT layer = 0; layer < desc.DepthOrArraySize; ++layer) {
            const auto& source = *sources[std::min<std::size_t>(layer, sources.size() - 1)];
            auto host = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                       L"Terrain layer staging");
            const Mapping mapped(*host.Get());
            std::size_t used = 0;
            for (UINT mip = 0; mip < levels; ++mip) {
                const auto& layout = layouts[mip];
                if (rowSizes[mip] * rows[mip] > source.bytes.size() - used)
                    throw std::runtime_error("Truncated mip in terrain layer map " + source.name);
                for (UINT r = 0; r < rows[mip]; ++r) {
                    std::memcpy(mapped.data() + layout.Offset + std::size_t(r) * layout.Footprint.RowPitch,
                                source.bytes.data() + used, rowSizes[mip]);
                    used += rowSizes[mip];
                }
                D3D12_TEXTURE_COPY_LOCATION out{};
                out.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                out.pResource = &target;
                out.SubresourceIndex = mip + layer * levels;
                D3D12_TEXTURE_COPY_LOCATION in{};
                in.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                in.pResource = host.Get();
                in.PlacedFootprint = layout;
                batch.list->CopyTextureRegion(&out, 0, 0, 0, &in, nullptr);
            }
            batch.staging.push_back(std::move(host));
        }
        transition(*batch.list.Get(), target, D3D12_RESOURCE_STATE_COPY_DEST, READ);
    }
    Resource array(Context& context, Batch& batch, const std::vector<const render::Texture*>& maps,
                   std::uint64_t* bytes) const {
        std::vector<detail::ResolvedTexture> ready;
        ready.reserve(maps.size());
        for (const auto* map : maps)
            ready.push_back(detail::resolveTexture(*map, compression, "D3D12 setTerrainLayers"));
        std::vector<const render::Texture*> sources;
        for (const auto& r : ready)
            sources.push_back(&r.texture());
        const auto& first = *sources.front();
        const auto desc = imageDesc(first.width, first.height, mapFormat(first.format), D3D12_RESOURCE_FLAG_NONE,
                                    UINT16(first.levels), 4);
        auto target = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Terrain layer array");
        copy(context, batch, *target.Get(), sources);
        if (bytes)
            for (const auto* source : sources)
                *bytes += source->bytes.size();
        return target;
    }
    static Resource weightMap(Context& context, Batch& batch, std::uint32_t columns, std::uint32_t rows,
                              const std::uint8_t* rgba) {
        const render::Texture source{"Terrain weights", columns, rows, 1, render::Format::rgba8,
                                     std::vector<std::uint8_t>(rgba, rgba + std::size_t(columns) * rows * 4)};
        const auto desc = imageDesc(columns, rows, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, 1);
        auto target = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Terrain weight map");
        const render::Texture* one[] = {&source};
        copy(context, batch, *target.Get(), one);
        return target;
    }
    static Resource placementBuffer(Context& context, Batch& batch, const detail::TerrainPlacementData& data) {
        auto target = context.buffer(sizeof(data), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Terrain layer factors");
        auto host = context.buffer(sizeof(data), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                   L"Terrain layer factor staging");
        {
            const Mapping mapped(*host.Get());
            std::memcpy(mapped.data(), &data, sizeof(data));
        }
        batch.list->CopyBufferRegion(target.Get(), 0, host.Get(), 0, sizeof(data));
        transition(*batch.list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READ);
        batch.staging.push_back(std::move(host));
        return target;
    }
};
} // namespace engine::gpu::d3d12
