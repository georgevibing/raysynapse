#pragma once

// Upload memory of the forward views and debug shapes, and the view for sampling a render target.

#include "display.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <bit>
#include <utility>
#include <vector>

namespace raysynapse::gpu::d3d12 {

// Persistently mapped upload chunks for one frame slot. Reset only after that
// slot's fence completed. Chunks are kept for later frames.
class UploadRing {
  public:
    struct Range {
        std::byte* cpu;
        GpuAddress gpu;
        ID3D12Resource* buffer;
        UINT64 offset;
    };
    void reset() noexcept {
        current = 0;
        used = 0;
    }
    Range allocate(Context& context, UINT64 bytes) {
        bytes = (bytes + 255) & ~UINT64(255);
        while (current < chunks.size() && chunks[current].size - used < bytes) {
            ++current;
            used = 0;
        }
        if (current == chunks.size()) {
            Chunk next;
            next.size = std::max<UINT64>(std::bit_ceil(bytes), D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
            next.buffer = context.buffer(next.size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Display uploads");
            const D3D12_RANGE none{};
            void* data = nullptr;
            check(next.buffer->Map(0, &none, &data), "Map display uploads");
            next.data = static_cast<std::byte*>(data);
            chunks.push_back(std::move(next));
            used = 0;
        }
        auto& chunk = chunks[current];
        const auto offset = used;
        used += bytes;
        return {chunk.data + offset, chunk.buffer->GetGPUVirtualAddress() + offset, chunk.buffer.Get(), offset};
    }

  private:
    struct Chunk {
        Resource buffer;
        std::byte* data = nullptr;
        UINT64 size = 0;
    };
    std::vector<Chunk> chunks;
    size_t current = 0;
    UINT64 used = 0;
};

// R8G8B8A8 view of a typeless render target with alpha forced to one.
inline D3D12_SHADER_RESOURCE_VIEW_DESC feedView(bool srgb) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping =
        D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    view.Texture2D.MipLevels = 1;
    return view;
}

} // namespace raysynapse::gpu::d3d12
