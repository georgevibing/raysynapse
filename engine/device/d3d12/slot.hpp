#pragma once
#include "display.hpp"
#include "geometry.hpp"
#include "../transport.hpp"
#include <cstring>
#include <stdexcept>
namespace engine::gpu::d3d12 {
// The command allocator and upload bytes are writable only after their
// submission has completed. Captures wait separately on their copy list.
struct Slot {
    Resource deformation, acceleration;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    Resource upload;
    UINT64 serial = 0;

    template <class Block>
    List& begin(Context& context, const Block& frame, std::span<const render::Instance> instances) {
        static_assert(sizeof(frame) % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT == 0);
        if (!allocator) {
            allocator = context.allocator();
            list = context.commandList(*allocator.Get());
            upload = context.buffer(sizeof(frame) + instances.size_bytes(), D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"View and draw instances");
        } else {
            context.wait(serial);
            check(allocator->Reset(), "Reset frame allocator");
            check(list->Reset(allocator.Get(), nullptr), "Reset frame commands");
        }
        const Mapping mapped(*upload.Get());
        std::memcpy(mapped.data(), &frame, sizeof(frame));
        if (!instances.empty())
            std::memcpy(mapped.data() + sizeof(frame), instances.data(), instances.size_bytes());
        return *list.Get();
    }

    bool updateVertices(Context& context, List& commands, const Geometry& geometry,
                        const detail::SkinUpload& skin) {
        // Recorded actor ranges since this device's last commit, or the whole tail.
        const auto ranges = skin.ranges();
        if (ranges.empty())
            return false;
        // Staging holds the whole tail, the largest possible packed upload. begin()
        // has already waited for this slot's previous submission.
        const auto capacity = skin.changed().size();
        if (!deformation || deformation->GetDesc().Width < capacity)
            deformation = context.buffer(capacity, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Skin upload");
        const Mapping mapped(*deformation.Get());
        const auto read =
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        auto& vertices = *geometry.vertices.Get();
        transition(commands, vertices, read, D3D12_RESOURCE_STATE_COPY_DEST);
        UINT64 packed = 0;
        for (const auto& range : ranges) {
            std::memcpy(mapped.data() + packed, range.bytes.data(), range.bytes.size());
            commands.CopyBufferRegion(&vertices, range.offset, deformation.Get(), packed, range.bytes.size());
            packed += range.bytes.size();
        }
        transition(commands, vertices, D3D12_RESOURCE_STATE_COPY_DEST, read);
        return true;
    }
};
inline void capture(Context& context, Display& display, bool rendered, const std::filesystem::path& path) {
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
    copy.save(path);
}
} // namespace engine::gpu::d3d12
