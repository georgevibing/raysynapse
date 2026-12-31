#pragma once
// The one buffer that every camera program reads the air from: froxels of Quality::fogTile, then the parts of
// Quality::openSky, behind a header that says what is there. Shared by all views and written again for each. Without
// either, programs read a header of zeros. See AirTable in fog.hpp and webgpu/air.hpp.

#include "../fog.hpp"
#include "context.hpp"
#include <cstring>
#include <unordered_map>
#include <utility>

namespace engine::gpu::d3d12 {

class AirVolume {
  public:
    void create(Context& context) {
        off = context.buffer(detail::fogHeaderWords * 4, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"No air");
        const Mapping mapped(*off.Get());
        std::memset(mapped.data(), 0, detail::fogHeaderWords * 4);
    }
    // Whether the view being recorded has anything in it.
    [[nodiscard]] bool lit() const { return shows; }
    [[nodiscard]] ID3D12Resource& buffer() const { return *volume.Get(); }
    // What the programs of the camera read.
    [[nodiscard]] GpuAddress address() const { return (shows ? volume : off)->GetGPUVirtualAddress(); }
    // A header of zeros.
    [[nodiscard]] ID3D12Resource* none() const { return off.Get(); }
    [[nodiscard]] UINT64 bytes() const { return volume ? volume->GetDesc().Width : 0; }
    // Counts how often the parts moved. While it stays, a part that nobody writes keeps what it holds.
    [[nodiscard]] unsigned moves() const { return moved; }

    // Before the passes that write a view, unless nothing is on. The volume then takes copies. `owner`: the command
    // slot, whose upload is free again.
    bool begin(Context& context, List& list, const detail::AirTable& table, bool froxels, const void* owner) {
        shows = froxels || table.bits;
        if (!shows)
            return false;
        auto& own = turns[owner];
        own.outgrown.Reset(); // The last list of this slot has finished.
        const bool replaced = !volume || volume->GetDesc().Width < table.bytes;
        if (replaced) {
            if (volume)
                context.drain();
            auto larger = context.buffer(table.bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Air",
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            own.outgrown = std::exchange(volume, std::move(larger)); // Passes before this one may have bound it in this list.
        }
        if (replaced || table != last) {
            last = table;
            ++moved;
        }
        const auto header = detail::airHeader(table);
        auto& upload = own.upload;
        if (!upload)
            upload = context.buffer(sizeof(header), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Header of the air");
        {
            const Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), header.data(), sizeof(header));
        }
        transition(list, *volume.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list.CopyBufferRegion(volume.Get(), 0, upload.Get(), 0, sizeof(header));
        return replaced;
    }
    // After the copies and before the passes that write froxels and parts. These never touch the same bytes.
    void open(List& list) const {
        if (shows)
            transition(list, *volume.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    // Before the first pass that reads it.
    void close(List& list) const {
        if (shows)
            transition(list, *volume.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

  private:
    struct Turn {
        Resource upload, outgrown;
    };
    Resource off, volume;
    std::unordered_map<const void*, Turn> turns;
    detail::AirTable last;
    unsigned moved = 0;
    bool shows = false;
};

} // namespace engine::gpu::d3d12
