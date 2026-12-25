#pragma once

#include "context.hpp"
#include "hidden.hpp"
#include "map-cost.hpp"
#include "../frame-stats.hpp"

namespace engine::gpu::d3d12 {

// A host can replace an atlas with a packed 3D texture during upload.
// Source bytes are borrowed until Geometry::upload returns.
struct Volume {
    unsigned index;
    UINT height;
    UINT16 depth;
    std::span<const std::byte> bytes;
};

// The shader-visible heap is [reserved][additional images][3 SRVs per material].
struct Layout {
    UINT reserved = 0;
    std::span<const unsigned> images;
    std::span<const Volume> volumes;
    bool hitRecords = false;
    bool bakedLight = false; // Quality::bakedLight: also upload Scene::baked.
    // Quality::lobes: each material table holds its six lobe maps (space 2) after its three.
    std::span<const render::LobeMaps> lobes;
};

struct Binding {
    ID3D12PipelineState* state;
    bool maps = true;
};

// Synchronous one-level RGBA16F or RGBA8 upload. The caller retains the CPU data.
Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint16_t> rgba);
Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint8_t> rgba);
// Synchronous upload of tightly packed levels, largest first.
Resource uploadLevels(Context& context, unsigned width, unsigned height, unsigned levels, DXGI_FORMAT format,
                      std::span<const std::byte> bytes, const char* name);
// Synchronous array upload. All slices must have matching extents, mip counts and formats.
Resource uploadArray(Context& context, std::span<const render::Texture> layers);

struct UploadBatch {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    std::vector<Resource> staging;
};

struct Bindings {
    Descriptors heap;
    std::vector<Resource> textures;
    std::unique_ptr<UploadBatch> batch;
    std::vector<uint8_t> overridden;
};

// Storage an edit replaced. Submitted frames may still read it, so keep each entry
// until `serial` has finished. A table is `Geometry::stride` descriptors that can then be reused.
struct Retired {
    UINT64 serial = 0;
    ComPtr<IUnknown> object;
    Descriptors heap;
    UINT table = UINT32_MAX;
    UINT64 bytes = 0;
    ComPtr<ID3D12Heap> place; // The memory of an image that streams.
    Resource staging;         // What an image that streams was copied from.
};

// Memory for images that change their mip levels while the game runs. Asking Windows for it or giving it back can take
// 40 ms, so what a finished frame leaves behind serves the next image.
struct ImageMemory {
    static constexpr UINT64 LIMIT = 64ull << 20; // Bytes of each kind that wait for use at most.
    template <class T> struct Spare {
        ComPtr<T> memory;
        UINT64 bytes = 0;
    };
    std::vector<Spare<ID3D12Heap>> places;
    std::vector<Spare<ID3D12Resource>> staging;

    template <class T> static ComPtr<T> take(std::vector<Spare<T>>& from, UINT64 bytes, UINT64 most) {
        auto best = from.end();
        for (auto it = from.begin(); it != from.end(); ++it)
            if (it->bytes >= bytes && it->bytes <= most && (best == from.end() || it->bytes < best->bytes))
                best = it;
        if (best == from.end())
            return {};
        auto memory = std::move(best->memory);
        from.erase(best);
        return memory;
    }
    template <class T> static void keep(std::vector<Spare<T>>& in, ComPtr<T> memory, UINT64 bytes) {
        in.push_back({std::move(memory), bytes});
        while (held(in) > LIMIT)
            in.erase(in.begin());
    }
    template <class T> static UINT64 held(const std::vector<Spare<T>>& in) {
        UINT64 all = 0;
        for (const auto& item : in)
            all += item.bytes;
        return all;
    }
    [[nodiscard]] UINT64 held() const { return held(places) + held(staging); }
};

struct SceneChange {
    UINT64 uploaded = 0;         // Bytes staged for this edit.
    bool grew = false;           // A buffer was replaced by a larger one.
    bool heapReplaced = false;   // The caller must write its reserved views again.
    std::vector<UINT> materials; // Materials whose table was written.
};

struct Geometry {
    Resource vertices, indices, hitDraws;
    UINT64 vertexCapacity = 0, indexCapacity = 0; // Bytes allocated. The views cover the part in use.
    UINT tableFirst = 0, tableEnd = 0;            // Material tables occupy [tableFirst, tableEnd).
    std::vector<UINT> spareTables;
    std::vector<render::MaterialMaps> maps;       // Texture of every material slot.
    std::vector<render::LobeMaps> lobeMaps;       // With Quality::lobes, its lobe maps.
    static constexpr UINT LOBED_STRIDE = 3 + UINT(std::tuple_size_v<render::LobeMaps>);
    UINT stride = 3;                              // Descriptors per material table, or LOBED_STRIDE.
    std::vector<Retired> retired;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    Resource baked; // With Quality::bakedLight, Scene::baked for every vertex.
    UINT64 bakedCapacity = 0;
    D3D12_VERTEX_BUFFER_VIEW bakedView{};
    Resource numbers; // 0, 1, 2 and so on: which object each copy of a draw is. Room for more than there are.
    D3D12_VERTEX_BUFFER_VIEW numbersView{};
    static constexpr UINT NUMBERS = 3; // The slot that camera programs read them from.
    D3D12_INDEX_BUFFER_VIEW ibv{};
    std::vector<render::Draw> draws;
    std::vector<Resource> textures;
    std::vector<ComPtr<ID3D12Heap>> places; // The memory of textures that stream. Null for the others.
    ImageMemory spareImages;
    struct TextureSlot {
        std::uint64_t sourceBytes = 0;
        std::uint64_t gpuBytes = 0;
        render::Format sourceFormat = render::Format::rgba8;
        render::Format gpuFormat = render::Format::rgba8;
        bool compressed = false;
        bool transcoded = false;
    };
    render::CompressionSupport compression{.bc = true};
    std::vector<TextureSlot> textureInfo;
    std::vector<render::Format> sourceFormatList;
    std::vector<UINT> materialOffset;
    std::vector<bool> twoSided;
    bool instanceRuns = false;

    [[nodiscard]] std::span<const render::Format> sourceFormats() const noexcept { return sourceFormatList; }

    [[nodiscard]] TextureStats textureStats() const noexcept {
        TextureStats out;
        out.count = static_cast<std::uint32_t>(textureInfo.size());
        out.support = compression;
        out.preferredFormat = render::selectCompressionFormat(compression, false);
        out.fallbackReason = render::compressionFallbackReason(compression);
        for (const auto& info : textureInfo) {
            out.sourceBytes += info.sourceBytes;
            out.gpuBytes += info.gpuBytes;
            out.compressedCount += info.compressed ? 1u : 0u;
            out.transcodedCount += info.transcoded ? 1u : 0u;
            const auto bit = static_cast<std::uint32_t>(info.gpuFormat);
            if (bit < 32u)
                out.uploadedMask |= (1u << bit);
        }
        return out;
    }

    void upload(Context& context, Descriptors& heap, const render::Scene& scene,
                std::span<const std::array<unsigned, 3>> materials, Layout layout = {});

    std::shared_ptr<Bindings> replacePlanned(Context& context,
                                             std::span<const render::MaterialMaps> originals,
                                             const detail::MapSet& plan, UINT prefix,
                                             std::shared_ptr<Bindings> next,
                                             ID3D12QueryHeap* start = nullptr) const;

    // Apply a caller's scene edit without waiting for the GPU. Throws std::invalid_argument
    // before anything changes. Old buffers, tables and images go to `retired`.
    SceneChange edit(Context& context, Descriptors& heap, const render::Scene& scene,
                     const render::SceneEdit& change);
    // Release what no submitted frame can read any more. Returns the bytes still held.
    UINT64 collect(const Context& context);

    void bind(List& list) const {
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.IASetVertexBuffers(0, 1, &vbv);
        if (baked) // Slot 1 holds the widths of thin draws. Only camera programs read this one.
            list.IASetVertexBuffers(2, 1, &bakedView);
        list.IASetVertexBuffers(NUMBERS, 1, &numbersView);
        list.IASetIndexBuffer(&ibv);
    }

    // FramePacket::ranges of the frame being drawn. Empty for the scene's own triangles.
    std::span<const render::Draw> chosen;
    // Quality::occlusionCulling: the draws of this view and the pass that counts their copies, or null.
    hidden::Plan* counting = nullptr;
    const HiddenPass* counted = nullptr;

    // One policy selection per consecutive material run. The root constant
    // remains the original scene ID, even when the pass was culled and sorted.
    template <class Select>
    void draw(List& list, const Descriptors& heap, std::span<const unsigned> ids, UINT drawRoot,
              UINT materialRoot, Select&& select, FrameStats::Pass* stats = nullptr,
              std::span<const render::Draw> ranges = {}) const {
        ID3D12PipelineState* previous = nullptr;
        // Counted draws that follow each other go in one call.
        unsigned first = 0, waiting = 0;
        auto bound = numbersView.BufferLocation;
        const auto objects = [&](const D3D12_VERTEX_BUFFER_VIEW& view) {
            if (std::exchange(bound, view.BufferLocation) != view.BufferLocation)
                list.IASetVertexBuffers(NUMBERS, 1, &view);
        };
        const auto flush = [&] {
            if (waiting)
                counted->draw(list, first, std::exchange(waiting, 0));
        };
        FrameStats::encode(
            !ranges.empty() ? ranges : !chosen.empty() ? chosen : std::span<const render::Draw>(draws), ids, instanceRuns, stats,
            [&](unsigned id, unsigned material) {
                const Binding binding = select(id, material, twoSided.at(material) ? 1u : 0u);
                if (binding.maps || previous != binding.state)
                    flush();
                if (previous != binding.state) {
                    list.SetPipelineState(binding.state);
                    previous = binding.state;
                }
                if (binding.maps)
                    list.SetGraphicsRootDescriptorTable(materialRoot, heap.gpu(materialOffset[material]));
            },
            [&](unsigned id, unsigned start, unsigned count, unsigned copies) {
                using Way = hidden::Plan::Way;
                const auto call = counting ? counting->ask(id, copies, start, count) : hidden::Plan::Call{Way::direct};
                if (call.way == Way::nothing)
                    return;
                if (call.way == Way::counted) {
                    objects(counted->counted());
                    if (!waiting++)
                        first = call.command;
                    return;
                }
                flush();
                list.SetGraphicsRoot32BitConstant(drawRoot, id, 0);
                if (call.way == Way::listed) {
                    objects(counted->listed());
                    list.DrawIndexedInstanced(count, call.copies, start, 0, call.region);
                } else {
                    objects(numbersView);
                    list.DrawIndexedInstanced(count, copies, start, 0, id);
                }
            });
        flush();
        objects(numbersView);
    }
};
} // namespace engine::gpu::d3d12
