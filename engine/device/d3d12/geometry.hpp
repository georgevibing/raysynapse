#pragma once

#include "context.hpp"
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
};

struct Binding {
    ID3D12PipelineState* state;
    bool maps = true;
};

// Synchronous one-level HDR upload. The caller retains the CPU data.
Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint16_t> rgba);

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

struct Geometry {
    Resource vertices, indices, hitDraws;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    D3D12_INDEX_BUFFER_VIEW ibv{};
    std::vector<render::Draw> draws;
    std::vector<Resource> textures;
    std::vector<UINT> materialOffset;
    std::vector<bool> twoSided;
    bool instanceRuns = false;

    void upload(Context& context, Descriptors& heap, const render::Scene& scene,
                std::span<const std::array<unsigned, 3>> materials, Layout layout = {});

    std::shared_ptr<Bindings> replacePlanned(Context& context,
                                             std::span<const render::MaterialMaps> originals,
                                             const detail::MapSet& plan, UINT prefix,
                                             std::shared_ptr<Bindings> next,
                                             ID3D12QueryHeap* start = nullptr) const;

    void bind(List& list) const {
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.IASetVertexBuffers(0, 1, &vbv);
        list.IASetIndexBuffer(&ibv);
    }

    // One policy selection per consecutive material run. The root constant
    // remains the original scene ID, even when the pass was culled and sorted.
    template <class Select>
    void draw(List& list, const Descriptors& heap, std::span<const unsigned> ids, UINT drawRoot,
              UINT materialRoot, Select&& select, FrameStats::Pass* stats = nullptr) const {
        ID3D12PipelineState* previous = nullptr;
        FrameStats::encode(
            draws, ids, instanceRuns, stats,
            [&](unsigned id, unsigned material) {
                const Binding binding = select(id, material, twoSided.at(material) ? 1u : 0u);
                if (previous != binding.state) {
                    list.SetPipelineState(binding.state);
                    previous = binding.state;
                }
                if (binding.maps)
                    list.SetGraphicsRootDescriptorTable(materialRoot, heap.gpu(materialOffset[material]));
            },
            [&](unsigned id, unsigned first, unsigned count, unsigned instances) {
                list.SetGraphicsRoot32BitConstant(drawRoot, id, 0);
                list.DrawIndexedInstanced(count, instances, first, 0, 0);
            });
    }
};
} // namespace engine::gpu::d3d12
