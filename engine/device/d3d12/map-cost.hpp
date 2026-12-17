#pragma once

#include "context.hpp"
#include "../map-budget.hpp"
#include "../map-set.hpp"

namespace engine::gpu::d3d12 {

inline DXGI_FORMAT mapFormat(render::Format pixel) {
    using render::Format;
    switch (pixel) {
    case Format::rgba8:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case Format::srgb8:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case Format::rgba16f:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case Format::bc7:
        return DXGI_FORMAT_BC7_UNORM;
    case Format::bc7srgb:
        return DXGI_FORMAT_BC7_UNORM_SRGB;
    }
    throw std::invalid_argument("Unsupported texture format");
}

// Query each committed resource independently. The upload buffer's logical
// length comes from its copy footprint. Its allocation can be much larger.
template <class Device> detail::MapCharge measureMaps(Device& gpu, const detail::MapSet& plan, UINT prefix) {
    static_assert(detail::MapSet::limit == detail::MapCharge::generation);
    constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    if (prefix > limit || plan.table.size() > limit - prefix)
        throw std::invalid_argument("Invalid replacement descriptor count");
    auto charge = detail::MapCharge::table(
        prefix + plan.table.size(),
        gpu.GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));
    for (const auto* image : plan.images) {
        const auto texture = imageDesc(image->width, image->height, mapFormat(image->format),
                                       D3D12_RESOURCE_FLAG_NONE, static_cast<UINT16>(image->levels));
        UINT64 bytes{};
        gpu.GetCopyableFootprints(&texture, 0, image->levels, 0, nullptr, nullptr, nullptr, &bytes);
        if (!bytes || bytes > detail::MapSet::limit)
            throw std::invalid_argument("Invalid replacement footprint");
        const auto buffer = bufferDesc(bytes, D3D12_RESOURCE_FLAG_NONE);
        const auto local = gpu.GetResourceAllocationInfo(0, 1, &texture);
        const auto upload = gpu.GetResourceAllocationInfo(0, 1, &buffer);
        charge.image(local.SizeInBytes, upload.SizeInBytes);
    }
    return charge;
}
} // namespace engine::gpu::d3d12
