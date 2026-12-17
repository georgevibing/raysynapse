#pragma once

#include "../visibility.hpp"
#include "pipeline.hpp"
#include <cstring>

namespace engine::gpu::d3d12 {
// A single direct queue orders compute, draw, and the next update. Buffers decay to
// COMMON between submissions. Caller reuses a staging slot only after its frame fence.
class VisibilityPass {
  public:
    struct Patch {
        uint32_t first;
        std::span<const std::byte> bytes;
    };

    void create(Context& context, const std::filesystem::path& directory, const visibility::Plan& plan,
                uint32_t maxBlocks, bool measure) {
        namespace v = visibility;
        if (root || plan.meshes.empty() || !maxBlocks || maxBlocks > v::MAX_BLOCKS ||
            plan.blocks.size() > maxBlocks || plan.masks.size() > maxBlocks)
            throw std::invalid_argument("Invalid visibility allocation");
        const auto srv = D3D12_ROOT_PARAMETER_TYPE_SRV, uav = D3D12_ROOT_PARAMETER_TYPE_UAV;
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0),
                                descriptor(srv, 0),
                                descriptor(srv, 1),
                                descriptor(srv, 2),
                                descriptor(srv, 3),
                                descriptor(uav, 0),
                                descriptor(uav, 1),
                                descriptor(uav, 2)};
        root = signature(*context.gpu.Get(), params, {});
        const std::array names{"classify", "prefix", "scatter"};
        for (size_t i = 0; i < names.size(); ++i) {
            const Shader shader(directory / ("visibility-" + std::string(names[i]) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = shader.code();
            check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipelines[i])),
                  "Create visibility compute pass");
        }
        D3D12_INDIRECT_ARGUMENT_DESC indexed{};
        indexed.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        const D3D12_COMMAND_SIGNATURE_DESC draw{sizeof(v::Indexed), 1, &indexed, 0};
        check(context.gpu->CreateCommandSignature(&draw, nullptr, IID_PPV_ARGS(&signatureIndexed)),
              "Create indexed command signature");
        draws = uint32_t(plan.meshes.size());
        maxGroups = maxBlocks;
        shapes = uint32_t(plan.prototypes.size());
        const auto allocate = [&](UINT64 bytes, const wchar_t* name, bool writable = false) {
            payload += bytes;
            return context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name,
                                  writable ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                                           : D3D12_RESOURCE_FLAG_NONE);
        };
        blocks = allocate(UINT64(maxBlocks) * 2 * sizeof(v::Block), L"Visibility spans and masks");
        profiles = allocate(UINT64(shapes) * sizeof(v::Prototype), L"Visibility profiles");
        meshes = allocate(UINT64(draws) * sizeof(v::Mesh), L"Visibility mesh catalogue");
        scratch = allocate(UINT64(maxBlocks) * v::WORDS * sizeof(uint32_t), L"Visibility ranks", true);
        args = allocate(UINT64(draws) * sizeof(v::Indexed), L"Indexed draw arguments", true);
        const auto bytes = UINT64(maxBlocks) * v::LANES * STRIDE;
        output = allocate(bytes, L"Visible instances", true);
        visible = {output->GetGPUVirtualAddress(), UINT(bytes), STRIDE};
        if (measure) {
            counters.resize(draws);
            payload += draws * sizeof(v::Indexed);
            readback = context.buffer(draws * sizeof(v::Indexed), D3D12_RESOURCE_STATE_COPY_DEST,
                                      D3D12_HEAP_TYPE_READBACK, L"Visibility statistics");
        }
    }

    size_t encode(Context& context, List& list, uint32_t slot, GpuAddress camera, ID3D12Resource& source,
                  const visibility::Plan& plan, bool changed, std::span<const Patch> patches) {
        const auto bytes = upload(context, list, slot, source, plan, changed, patches);
        dispatch(list, camera, source, plan, false);
        return bytes;
    }

    // Upload once per frame. Sequential views can consume the same source and
    // catalogue without copying or allocating another full instance stream.
    size_t upload(Context& context, List& list, uint32_t slot, ID3D12Resource& source,
                  const visibility::Plan& plan, bool changed, std::span<const Patch> patches) {
        if (slot >= FRAME_COUNT || plan.blocks.size() > maxGroups || plan.masks.size() > maxGroups ||
            plan.meshes.size() != draws || plan.prototypes.size() != shapes)
            throw std::invalid_argument("Stale visibility allocation");
        changed |= initial;
        const auto blockData = changed ? std::as_bytes(plan.table(packed)) : std::span<const std::byte>{};
        const auto meshData = std::as_bytes(std::span(plan.meshes));
        const auto shapeData = std::as_bytes(std::span(plan.prototypes));
        size_t bytes = (changed ? blockData.size() + shapeData.size() : 0) + (initial ? meshData.size() : 0);
        const auto maxBytes = source.GetDesc().Width;
        for (const auto& patch : patches) {
            const auto start = UINT64(patch.first) * STRIDE;
            if (start > maxBytes || patch.bytes.size() % STRIDE || patch.bytes.size() > maxBytes - start)
                throw std::invalid_argument("Invalid visibility update");
            bytes += patch.bytes.size();
        }
        if (bytes) {
            auto& stage = staging[slot];
            if (!stage || stage->GetDesc().Width < bytes)
                stage = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                       L"Visibility staging");
            Mapping mapped(*stage.Get());
            size_t cursor = 0;
            const auto copy = [&](ID3D12Resource& dest, UINT64 offset, std::span<const std::byte> data) {
                if (data.empty())
                    return;
                std::memcpy(mapped.data() + cursor, data.data(), data.size());
                list.CopyBufferRegion(&dest, offset, stage.Get(), cursor, data.size());
                cursor += data.size();
            };
            const auto ready = [&](ID3D12Resource& dest) {
                transition(list, dest, D3D12_RESOURCE_STATE_COPY_DEST,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            };
            if (initial) {
                copy(*meshes.Get(), 0, meshData);
                ready(*meshes.Get());
                initial = false;
            }
            if (changed) {
                copy(*blocks.Get(), 0, blockData);
                if (!blockData.empty())
                    ready(*blocks.Get());
                copy(*profiles.Get(), 0, shapeData);
                ready(*profiles.Get());
            }
            for (const auto& patch : patches)
                copy(source, UINT64(patch.first) * STRIDE, patch.bytes);
            if (!patches.empty())
                ready(source);
        }
        return bytes;
    }

    // Draw this view before reusing its output. Set reuse for subsequent views
    // in the same submission. Only capture counters after the final draw.
    void dispatch(List& list, GpuAddress camera, ID3D12Resource& source, const visibility::Plan& plan,
                  bool reuse = false) const {
        if (initial || plan.blocks.size() > maxGroups || plan.masks.size() > maxGroups ||
            plan.meshes.size() != draws || plan.prototypes.size() != shapes)
            throw std::invalid_argument("Missing visibility upload");
        D3D12_RESOURCE_BARRIER order{};
        order.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        order.UAV.pResource = scratch.Get();
        if (reuse) {
            list.ResourceBarrier(1, &order);
            transition(list, *args.Get(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,
                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            transition(list, *output.Get(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(0, camera);
        list.SetComputeRootShaderResourceView(1, source.GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(2, blocks->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, profiles->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(4, meshes->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(5, scratch->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(6, args->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(7, output->GetGPUVirtualAddress());
        for (size_t i = 0; i < 3; ++i) {
            list.SetPipelineState(pipelines[i].Get());
            list.Dispatch(i == 1 ? draws : UINT(plan.blocks.size()), 1, 1);
            if (i != 2)
                list.ResourceBarrier(1, &order);
        }
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        transition(list, *output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    }

    void bind(List& list, unsigned slot) const { list.IASetVertexBuffers(slot, 1, &visible); }
    void draw(List& list, UINT first, UINT count) const {
        if (first >= draws || count > draws - first)
            throw std::out_of_range("Invalid indirect draw range");
        list.ExecuteIndirect(signatureIndexed.Get(), count, args.Get(),
                             UINT64(first) * sizeof(visibility::Indexed), nullptr, 0);
    }
    void captureCounts(List& list) const {
        if (!readback)
            return;
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(readback.Get(), 0, args.Get(), 0,
                              counters.size() * sizeof(visibility::Indexed));
    }
    // Only on a timed pass after the owner has waited for this frame's fence.
    std::span<const visibility::Indexed> results() {
        if (!readback)
            throw std::logic_error("Visibility counters disabled");
        const size_t bytes = counters.size() * sizeof(visibility::Indexed);
        const Mapping mapped(*readback.Get(), {0, bytes});
        std::memcpy(counters.data(), mapped.data(), bytes);
        return counters;
    }
    [[nodiscard]] UINT64 bytes() const { return payload; }
    [[nodiscard]] UINT64 uploadCapacity() const {
        UINT64 bytes = 0;
        for (const auto& stage : staging)
            if (stage)
                bytes += stage->GetDesc().Width;
        return bytes;
    }

  private:
    static constexpr UINT STRIDE = 32;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> signatureIndexed;
    std::array<Pipeline, 3> pipelines;
    Resource blocks, profiles, meshes, scratch, args, output, readback;
    std::array<Resource, FRAME_COUNT> staging;
    std::vector<visibility::Indexed> counters;
    std::vector<visibility::Block> packed;
    D3D12_VERTEX_BUFFER_VIEW visible{};
    uint32_t draws{}, shapes{}, maxGroups{};
    UINT64 payload{};
    bool initial = true;
};
} // namespace engine::gpu::d3d12
