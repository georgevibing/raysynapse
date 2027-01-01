#pragma once
#include "display.hpp"
#include "geometry.hpp"
#include "../cull.hpp"
#include "../transport.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
namespace engine::gpu::d3d12 {
// The command allocator and upload bytes are writable only after their
// submission has completed. Captures wait separately on their copy list.
struct Slot {
    Resource deformation, acceleration;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    Resource upload;
    Resource draws; // The commands of joined draws, see stageDraws().
    UINT64 serial = 0;

    Slot() = default;
    ~Slot() {
        drawsMapping.reset();
        uploadMapping.reset();
        deformationMapping.reset();
    }
    Slot(const Slot&) = delete;
    Slot& operator=(const Slot&) = delete;
    Slot(Slot&& other) noexcept
        : deformation(std::move(other.deformation)),
          acceleration(std::move(other.acceleration)),
          allocator(std::move(other.allocator)),
          list(std::move(other.list)),
          upload(std::move(other.upload)),
          draws(std::move(other.draws)),
          serial(std::exchange(other.serial, 0)),
          deformationMapping(std::move(other.deformationMapping)),
          uploadMapping(std::move(other.uploadMapping)),
          drawsMapping(std::move(other.drawsMapping)),
          drawsMemory(std::exchange(other.drawsMemory, {})),
          drawsAsked(std::exchange(other.drawsAsked, 0)) {}
    Slot& operator=(Slot&& other) noexcept {
        if (this == &other)
            return *this;
        drawsMapping.reset();
        uploadMapping.reset();
        deformationMapping.reset();
        deformation = std::move(other.deformation);
        acceleration = std::move(other.acceleration);
        allocator = std::move(other.allocator);
        list = std::move(other.list);
        upload = std::move(other.upload);
        draws = std::move(other.draws);
        serial = std::exchange(other.serial, 0);
        deformationMapping = std::move(other.deformationMapping);
        uploadMapping = std::move(other.uploadMapping);
        drawsMapping = std::move(other.drawsMapping);
        drawsMemory = std::exchange(other.drawsMemory, {});
        drawsAsked = std::exchange(other.drawsAsked, 0);
        return *this;
    }

    // Wait before replacing a buffer or writing its bytes. Allocate and map
    // vertex staging before opening the list so pressure can be retried.
    void stageVertices(Context& context, const detail::SkinUpload& skin, const detail::SkinUpload::Ranges& ranges) {
        if (ranges.empty())
            return;
        context.wait(serial);
        if (!deformation || deformation->GetDesc().Width < ranges.bytes)
            replaceMapped(context, deformation, deformationMapping,
                          ranges.stagingCapacity(skin.changed().size()), L"Skin upload");
        else if (!deformationMapping)
            deformationMapping = std::make_unique<Mapping>(*deformation.Get());
        auto* dst = deformationMapping->data();
        size_t packed = 0;
        for (const auto& range : ranges) {
            std::memcpy(dst + packed, range.bytes.data(), range.bytes.size());
            packed += range.bytes.size();
        }
    }

    // Existing native callers may stage a tail without preparing a complete frame.
    detail::SkinUpload::Ranges stageVertices(Context& context, const detail::SkinUpload& skin) {
        const auto ranges = skin.ranges();
        stageVertices(context, skin, ranges);
        return ranges;
    }

    // Memory for so many commands of joined draws, or less where there is none for all. Waits for the submission that read it
    // last. Before begin(), so that a refusal costs no frame.
    std::span<std::byte> stageDraws(Context& context, std::size_t commands) {
        context.wait(serial);
        if (commands <= drawsAsked)
            return drawsMemory;
        drawsAsked = std::bit_ceil(commands);
        const UINT64 bytes = drawsAsked * sizeof(cull::RootIndexed);
        if (auto next = context.tryBuffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Joined draws")) {
            auto mapped = std::make_unique<Mapping>(*next.Get());
            drawsMemory = {mapped->data(), std::size_t(bytes)};
            drawsMapping = std::move(mapped); // The old one unmaps while its buffer is still there.
            draws = std::move(next);
        }
        return drawsMemory;
    }

    template <class Block>
    List& begin(Context& context, const Block& frame, std::span<const render::Instance> instances) {
        static_assert(sizeof(frame) % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT == 0);
        if (allocator)
            context.wait(serial);
        // A scene edit can add draws. The wait above covers the buffer being replaced.
        // An empty scene binds its instances all the same, and an address behind the buffer is none.
        const UINT64 bytes = sizeof(frame) + (std::max)(instances.size_bytes(), sizeof(render::Instance));
        if (!upload || upload->GetDesc().Width < bytes + context.reach(D3D12_HEAP_TYPE_UPLOAD))
            replaceMapped(context, upload, uploadMapping, upload ? std::bit_ceil(bytes) : bytes,
                          L"View and draw instances");
        else if (!uploadMapping)
            uploadMapping = std::make_unique<Mapping>(*upload.Get());
        if (!allocator) {
            auto next = context.allocator();
            list = context.commandList(*next.Get());
            allocator = std::move(next);
        } else {
            check(allocator->Reset(), "Reset frame allocator");
            check(list->Reset(allocator.Get(), nullptr), "Reset frame commands");
        }
        auto* dst = uploadMapping->data();
        std::memcpy(dst, &frame, sizeof(frame));
        if (!instances.empty())
            std::memcpy(dst + sizeof(frame), instances.data(), instances.size_bytes());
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

  private:
    static void replaceMapped(Context& context, Resource& buffer, std::unique_ptr<Mapping>& mapping,
                              UINT64 capacity, std::wstring_view label) {
        auto next = context.buffer(capacity, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, label);
        auto mapped = std::make_unique<Mapping>(*next.Get());
        mapping = std::move(mapped);
        buffer = std::move(next);
    }

    // Declared after deformation and upload so mappings unmap before resources release.
    std::unique_ptr<Mapping> deformationMapping;
    std::unique_ptr<Mapping> uploadMapping;
    std::unique_ptr<Mapping> drawsMapping;
    std::span<std::byte> drawsMemory;
    std::size_t drawsAsked = 0; // Also where there was no memory, so that not every frame asks again.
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
