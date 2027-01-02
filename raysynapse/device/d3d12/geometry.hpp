#pragma once

#include "context.hpp"
#include "map-cost.hpp"
#include <ranges>

namespace raysynapse::gpu::d3d12 {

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
    // Quality::lobes: each material table holds six lobe maps (space 2) after its three maps. A separate flag, because an
    // empty scene has no lobe maps yet.
    bool lobed = false;
    std::span<const render::LobeMaps> lobes;
    bool writableVertices = false; // Fixed GPU poses write directly into the scene tail.
};

// Synchronous one-level RGBA16F upload. The caller retains the CPU data.
Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint16_t> rgba);
// Synchronous upload of tightly packed levels, largest first. Layers without data repeat the last entry.
Resource uploadLevels(Context& context, unsigned width, unsigned height, unsigned levels, unsigned layers, DXGI_FORMAT format,
                      std::span<const std::span<const std::byte>> texels, const char* name);

// Staging memory of one batch of a scene upload. More data waits for the copy of the batch before it. A multiple of the
// stride of every scene stream.
inline constexpr size_t uploadPiece = size_t(96) << 20;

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
    ComPtr<ID3D12Heap> place; // Heap of a streamed image.
    Resource staging;         // Upload buffer of a streamed image.
};

// Recycled memory for images whose mip levels change at run time. Creating or destroying a heap can stall for tens of
// milliseconds.
struct ImageMemory {
    static constexpr UINT64 LIMIT = 64ull << 20; // Maximum number of idle bytes of each kind.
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
    // Bytes staged for this edit. Includes the row padding of textures, so it is higher than on the other backends.
    UINT64 uploaded = 0;
    bool grew = false;           // A buffer or the descriptor heap was replaced by a larger one. A new material does not always require that.
    bool heapReplaced = false;   // The caller must write its reserved views again.
    std::vector<UINT> materials; // Materials whose table was written.
    std::vector<Descriptors> tables; // With heapReplaced, an empty heap of the new size for each view.
};

struct Geometry {
    Resource vertices, indices, hitDraws;
    UINT64 vertexCapacity = 0, indexCapacity = 0; // Bytes allocated. The views cover the part in use.
    UINT tableFirst = 0, tableEnd = 0;            // Material tables occupy [tableFirst, tableEnd).
    std::vector<UINT> spareTables;
    std::vector<render::MaterialMaps> maps;       // Texture of every material slot.
    render::FallbackMaps fallback;                // Result of the last edit.
    std::vector<render::LobeMaps> lobeMaps;       // With Quality::lobes, its lobe maps.
    static constexpr UINT LOBED_STRIDE = 3 + UINT(std::tuple_size_v<render::LobeMaps>);
    UINT stride = 3;                              // Descriptors per material table, or LOBED_STRIDE.
    std::vector<Retired> retired;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    Resource baked; // With Quality::bakedLight, Scene::baked for every vertex.
    UINT64 bakedCapacity = 0;
    // Large scenes with open lamp channels share one white row until a
    // vertex edit needs independent values. The other fields stay exact.
    Resource lamps;
    D3D12_VERTEX_BUFFER_VIEW bakedView{}, skyView{}, lampsView{};
    static constexpr UINT SKY = 4, LAMPS = 5;
    void lightViews(UINT count, bool varying);
    Resource numbers; // Ascending object indices, read per instance. The capacity exceeds the draw count.
    D3D12_VERTEX_BUFFER_VIEW numbersView{};
    static constexpr UINT NUMBERS = 3; // Vertex slot of `numbers` in the scene programs.
    D3D12_INDEX_BUFFER_VIEW ibv{};
    std::vector<render::Draw> draws;
    std::vector<Resource> textures;
    std::vector<ComPtr<ID3D12Heap>> places; // Heaps of streamed textures. Null for the others.
    ImageMemory spareImages;
    struct TextureSlot {
        std::uint64_t sourceBytes = 0;
        std::uint64_t gpuBytes = 0;
        render::Format gpuFormat = render::Format::rgba8;
        bool compressed = false;
        bool transcoded = false;
    };
    render::CompressionSupport compression{.bc = true};
    std::vector<TextureSlot> textureInfo;
    std::vector<UINT> materialOffset;
    std::vector<bool> twoSided;
    bool instanceRuns = false;

    [[nodiscard]] auto formats() const noexcept { return textureInfo | std::views::transform(&TextureSlot::gpuFormat); } // After transcoding.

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

    // Apply a caller's scene edit without waiting for the GPU. Throws std::invalid_argument, or std::runtime_error
    // without memory, before anything changes. Old buffers, tables and images go to `retired`. Each of the `views`
    // has a heap of its own with the same tables.
    SceneChange edit(Context& context, Descriptors& heap, const render::Scene& scene,
                     const render::SceneEdit& change, size_t views = 0);
    // Release what no submitted frame can read any more. Returns the bytes still held.
    UINT64 collect(const Context& context);

    void bind(List& list) const {
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.IASetVertexBuffers(0, 1, &vbv);
        if (baked) { // Slot 1 holds the widths of thin draws.
            list.IASetVertexBuffers(2, 1, &bakedView);
            const D3D12_VERTEX_BUFFER_VIEW extra[]{skyView, lampsView};
            list.IASetVertexBuffers(SKY, 2, extra);
        }
        list.IASetVertexBuffers(NUMBERS, 1, &numbersView);
        list.IASetIndexBuffer(&ibv);
    }
};
} // namespace raysynapse::gpu::d3d12
