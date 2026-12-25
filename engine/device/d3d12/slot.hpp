#pragma once
#include "display.hpp"
#include "geometry.hpp"
#include "../transport.hpp"
#include <bit>
#include <cstring>
#include <stdexcept>
#include <vector>
namespace engine::gpu::d3d12 {
// The command allocator and upload bytes are writable only after their
// submission has completed. Captures wait separately on their copy list.
struct Slot {
    // What GPU skinning staged for this submission: palette rows, rest vertices that changed
    // and storage it replaced. See SkinPass::encode.
    struct Posing {
        Resource palette, staging;
        std::vector<Resource> retired;
    } posing;
    Resource deformation, acceleration;
    Resource pictures; // What Pipeline::paint sent with this submission. See PictureSet::record.
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    Resource upload;
    UINT64 serial = 0;

    // Wait before replacing a buffer or writing its bytes. Allocate and map
    // vertex staging before opening the list so pressure can be retried.
    detail::SkinUpload::Ranges stageVertices(Context& context, const detail::SkinUpload& skin) {
        const auto ranges = skin.ranges();
        if (ranges.empty())
            return ranges;
        context.wait(serial);
        if (!deformation || deformation->GetDesc().Width < ranges.bytes)
            deformation = context.buffer(ranges.stagingCapacity(skin.changed().size()),
                                         D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Skin upload");
        const Mapping mapped(*deformation.Get());
        size_t packed = 0;
        for (const auto& range : ranges) {
            std::memcpy(mapped.data() + packed, range.bytes.data(), range.bytes.size());
            packed += range.bytes.size();
        }
        return ranges;
    }

    template <class Block>
    List& begin(Context& context, const Block& frame, std::span<const render::Instance> instances) {
        static_assert(sizeof(frame) % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT == 0);
        if (allocator)
            context.wait(serial);
        // A scene edit can add draws. The wait above covers the buffer being replaced.
        const UINT64 bytes = sizeof(frame) + instances.size_bytes();
        if (!upload || upload->GetDesc().Width < bytes)
            upload = context.buffer(upload ? std::bit_ceil(bytes) : bytes, D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"View and draw instances");
        const Mapping mapped(*upload.Get());
        if (!allocator) {
            auto next = context.allocator();
            list = context.commandList(*next.Get());
            allocator = std::move(next);
        } else {
            check(allocator->Reset(), "Reset frame allocator");
            check(list->Reset(allocator.Get(), nullptr), "Reset frame commands");
        }
        std::memcpy(mapped.data(), &frame, sizeof(frame));
        if (!instances.empty())
            std::memcpy(mapped.data() + sizeof(frame), instances.data(), instances.size_bytes());
        return *list.Get();
    }

    bool updateVertices(List& commands, const Geometry& geometry, const detail::SkinUpload::Ranges& ranges) {
        if (ranges.empty())
            return false;
        const auto read =
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        auto& vertices = *geometry.vertices.Get();
        transition(commands, vertices, read, D3D12_RESOURCE_STATE_COPY_DEST);
        UINT64 packed = 0;
        for (const auto& range : ranges) {
            commands.CopyBufferRegion(&vertices, range.offset, deformation.Get(), packed, range.bytes.size());
            packed += range.bytes.size();
        }
        transition(commands, vertices, D3D12_RESOURCE_STATE_COPY_DEST, read);
        return true;
    }
};
inline void capture(Context& context, Display& display, bool rendered, const std::filesystem::path& path,
                    float paperWhite = 0) {
    if (display.chain())
        throw std::logic_error("Display capture requires an offscreen device");
    if (!rendered)
        throw std::logic_error("Render a frame before capturing");
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    auto& surface = display.surface(0);
    d3d12::Capture copy;
    d3d12::transition(*list.Get(), surface, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    copy.record(context, *list.Get(), surface);
    d3d12::transition(*list.Get(), surface, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    context.wait(context.submit(*list.Get()));
    context.diagnostics();
    copy.save(path, paperWhite);
}
} // namespace engine::gpu::d3d12
