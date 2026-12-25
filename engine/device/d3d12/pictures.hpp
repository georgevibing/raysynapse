#pragma once
// D3D12 textures of Quality::hostPictures. Pipeline::paint writes to a copy in memory and the next
// frame records what changed into its own command list, so painting allocates nothing and waits for
// nothing once the frames have their staging. The views sit in the reserved prefix of every
// shader-visible heap, and host surface programs read them through one root table (t0 and t1 in space 4).
#include "../pictures.hpp"
#include "context.hpp"
#include "targets.hpp"

#include <array>
#include <bit>
#include <cstring>
#include <vector>

namespace engine::gpu::d3d12 {

class PictureSet {
  public:
    static constexpr UINT VIEWS = maxHostPictures;
    UINT base = 0; // First descriptor in the reserved prefix.

    void create(Context& context, std::span<const HostPicture> pictures) {
        for (const auto& shape : pictures) {
            Entry next{shape, {}, {}, {}};
            next.image = context.create(imageDesc(shape.width, shape.height, format(shape.format), D3D12_RESOURCE_FLAG_NONE, 1, 1),
                                        READ, D3D12_HEAP_TYPE_DEFAULT, L"Host picture");
            next.texels.resize(std::size_t(shape.width) * shape.height * detail::texelBytes(shape.format));
            next.changed.add({0, 0, shape.width, shape.height}); // Zeros until the game paints.
            entries.push_back(std::move(next));
        }
    }
    explicit operator bool() const { return !entries.empty(); }

    void paint(unsigned picture, const PictureRect& r, std::span<const std::uint8_t> pixels, unsigned stride) {
        auto& entry = entries.at(picture);
        const std::size_t texel = detail::texelBytes(entry.shape.format);
        for (unsigned row = 0; row < r.height; ++row)
            std::memcpy(entry.texels.data() + (std::size_t(r.y + row) * entry.shape.width + r.x) * texel,
                        pixels.data() + std::size_t(row) * stride * texel, r.width * texel);
        entry.changed.add(r);
    }

    // Copy what changed, before the first pass of the frame. `staging` belongs to the frame's slot, whose last
    // use is over.
    void record(Context& context, List& list, Resource& staging) const {
        UINT64 bytes = 0;
        each([&](const Entry& entry, const PictureRect& r) { bytes += size(entry, r); });
        if (!bytes)
            return;
        if (!staging || staging->GetDesc().Width < bytes)
            staging = context.buffer(std::bit_ceil(bytes), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                     L"Host picture staging");
        const Mapping mapped(*staging.Get());
        for (const auto& entry : entries)
            if (!entry.changed.parts().empty())
                transition(list, *entry.image.Get(), READ, D3D12_RESOURCE_STATE_COPY_DEST);
        UINT64 offset = 0;
        each([&](const Entry& entry, const PictureRect& r) {
            const std::size_t texel = detail::texelBytes(entry.shape.format);
            for (unsigned row = 0; row < r.height; ++row)
                std::memcpy(static_cast<std::byte*>(mapped.data()) + offset + std::size_t(row) * pitch(entry, r),
                            entry.texels.data() + (std::size_t(r.y + row) * entry.shape.width + r.x) * texel, r.width * texel);
            D3D12_TEXTURE_COPY_LOCATION to{}, from{};
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = entry.image.Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.pResource = staging.Get();
            from.PlacedFootprint = {offset, {format(entry.shape.format), r.width, r.height, 1, pitch(entry, r)}};
            list.CopyTextureRegion(&to, r.x, r.y, 0, &from, nullptr);
            offset += size(entry, r);
        });
        for (const auto& entry : entries)
            if (!entry.changed.parts().empty())
                transition(list, *entry.image.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READ);
    }
    // The frame with the copies is on its way.
    void submitted() {
        for (auto& entry : entries)
            entry.changed.clear();
    }

    void views(ID3D12Device& gpu, const Descriptors& table) const {
        for (UINT i = 0; i < VIEWS; ++i) {
            if (i < entries.size()) {
                gpu.CreateShaderResourceView(entries[i].image.Get(), nullptr, table.cpu(base + i));
                continue;
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Texture2D.MipLevels = 1;
            gpu.CreateShaderResourceView(nullptr, &none, table.cpu(base + i));
        }
    }

  private:
    static constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct Entry {
        HostPicture shape;
        Resource image;
        std::vector<std::uint8_t> texels;
        detail::PaintedParts changed;
    };
    std::vector<Entry> entries;

    static DXGI_FORMAT format(Picture p) { return p == Picture::r8 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM; }
    static UINT pitch(const Entry& entry, const PictureRect& r) {
        return (r.width * detail::texelBytes(entry.shape.format) + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
               ~UINT(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
    }
    static UINT64 size(const Entry& entry, const PictureRect& r) {
        return (UINT64(pitch(entry, r)) * r.height + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) &
               ~UINT64(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
    }
    template <class Visit> void each(Visit&& visit) const {
        for (const auto& entry : entries)
            for (const auto& r : entry.changed.parts())
                visit(entry, r);
    }
};
} // namespace engine::gpu::d3d12
