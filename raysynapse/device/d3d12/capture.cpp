#include "context.hpp"
#include "../picture-file.hpp"
#include <cstring>
#include <stdexcept>

namespace raysynapse::gpu::d3d12 {

void Capture::record(Context& device, List& list, ID3D12Resource& surface) {
    const auto desc = surface.GetDesc();
    UINT64 size{};
    device.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &size);
    staging =
        device.buffer(size, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Display capture");
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = staging.Get();
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = layout;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = &surface;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list.CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
}

void Capture::save(const std::filesystem::path& path, float paperWhite) const {
    const auto& texture = layout.Footprint;
    const auto bytes = staging->GetDesc().Width;
    const bool hdr = texture.Format == HDR_FORMAT;
    if (bytes > UINT32_MAX || (texture.Format != OUTPUT_FORMAT && !hdr))
        throw std::runtime_error("Unsupported screenshot layout");
    const Mapping data(*staging.Get(), {0, bytes});
    detail::savePicture(path, {.width = texture.Width, .height = texture.Height, .linear = hdr, .paperWhite = paperWhite,
                               .read = [&](UINT y, std::span<std::byte> row) { std::memcpy(row.data(), data.data() + size_t(y) * texture.RowPitch, row.size()); }});
}

} // namespace raysynapse::gpu::d3d12
