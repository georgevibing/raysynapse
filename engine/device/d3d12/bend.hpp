#pragma once

#include "pipeline.hpp"
#include "../../render/bend.hpp"
#include "../../render/scene.hpp"
#include <array>
#include <cstring>

namespace engine::gpu::d3d12 {
// Compute pass over a bounded immutable bind stream. The
// destination remains a vertex buffer with the existing resource flags.
class BendPass {
  public:
    void create(Context& context, const std::filesystem::path& shaderDirectory,
                std::span<const render::Vertex> source, size_t maxVertices) {
        if (bind || !maxVertices || source.empty() || source.size() > UINT32_MAX ||
            maxVertices > 65535u * 128u)
            throw std::invalid_argument("Invalid bend allocation");
        const auto bytes = source.size_bytes();
        capacity = maxVertices;
        vertices = source.size();
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, sizeof(render::BendProfile) / 4};
        const std::array parameters{constants, descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        root = signature(*context.gpu.Get(), parameters, {});
        Shader shader(shaderDirectory / "bend.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = shader.code();
        check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)),
              "Create bend pipeline");
        bind = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                              L"Bend bind vertices");
        scratch = context.buffer(maxVertices * sizeof(render::Vertex), D3D12_RESOURCE_STATE_COMMON,
                                 D3D12_HEAP_TYPE_DEFAULT, L"Bend result",
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                     L"Stage bend bind pose");
        {
            Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), source.data(), bytes);
        }
        auto allocator = context.allocator();
        auto list = context.commandList(*allocator.Get());
        list->CopyBufferRegion(bind.Get(), 0, upload.Get(), 0, bytes);
        transition(*list.Get(), *bind.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // Upload happens once, before the first draw. No per-frame fence.
        context.wait(context.submit(*list.Get()));
    }
    // Same direct queue as the vertex uploads. The caller owns the final
    // COPY_DEST to readable-state barrier and subsequent BLAS refits.
    void encode(List& list, ID3D12Resource& destination, UINT64 offset, const render::BendProfile& job,
                bool reuseScratch) const {
        const auto groups = job.groups(vertices, capacity);
        const auto bytes = UINT64(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetDesc().Width;
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid bend target");
        // Buffers decay to COMMON between direct queue submissions. Order
        // repeated use in one submission after the previous range copy.
        if (reuseScratch)
            transition(list, *scratch.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(pipeline.Get());
        list.SetComputeRoot32BitConstants(0, sizeof(job) / 4, &job, 0);
        list.SetComputeRootShaderResourceView(1, bind->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(2, scratch->GetGPUVirtualAddress());
        list.Dispatch(groups, 1, 1);
        transition(list, *scratch.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(&destination, offset, scratch.Get(),
                              UINT64(job.outputBase) * sizeof(render::Vertex), bytes);
    }

  private:
    size_t vertices{}, capacity{};
    Resource bind, scratch;
    Pipeline pipeline;
    ComPtr<ID3D12RootSignature> root;
};
} // namespace engine::gpu::d3d12
