#pragma once

#include "pipeline.hpp"
#include "../../render/skinning.hpp"
#include <array>
#include <cstring>
#include <vector>

namespace engine::gpu::d3d12 {
// Opt-in linear blend skinning of the whole deformation tail. Rest vertices
// and influences are uploaded once. Each frame writes only the palette rows
// into the upload buffer of the current fenced frame slot.
class SkinPass {
  public:
    [[nodiscard]] bool active() const { return setup != nullptr; }
    // Empty when disabled. Validates the frame before any command is recorded.
    [[nodiscard]] render::SkinProfile profile(bool packedMotion, unsigned firstPackedDraw) const {
        return setup ? setup->profile(packedMotion, firstPackedDraw) : render::SkinProfile{};
    }

    void create(Context& context, const std::filesystem::path& shaderDirectory,
                const render::Skinning& skinning, const render::Scene& scene, size_t slotCount) {
        if (setup || !slotCount)
            throw std::invalid_argument("Invalid skinning allocation");
        skinning.associate(scene);
        const auto rest = skinning.rest();
        const auto weights = skinning.influences();
        if (rest.empty() || rest.size() > render::Skinning::MAX_VERTICES || !skinning.joints())
            throw std::invalid_argument("Invalid skinning allocation");
        const auto restBytes = rest.size_bytes(), weightBytes = weights.size_bytes();
        paletteBytes = 2 * skinning.joints() * render::Skinning::JOINT_FLOATS * sizeof(float);
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, sizeof(render::SkinProfile) / 4};
        const std::array parameters{constants, descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        root = signature(*context.gpu.Get(), parameters, {});
        Shader shader(shaderDirectory / "skin.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = shader.code();
        check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)),
              "Create skinning pipeline");
        source = context.buffer(restBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                L"Skin rest vertices");
        influences = context.buffer(weightBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                    L"Skin influences");
        scratch = context.buffer(restBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                 L"Skin result", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        palettes.clear();
        for (size_t i = 0; i < slotCount; ++i)
            palettes.push_back(context.buffer(paletteBytes, D3D12_RESOURCE_STATE_GENERIC_READ,
                                              D3D12_HEAP_TYPE_UPLOAD, L"Skin palette"));
        auto upload = context.buffer(restBytes + weightBytes, D3D12_RESOURCE_STATE_GENERIC_READ,
                                     D3D12_HEAP_TYPE_UPLOAD, L"Stage skin payload");
        {
            Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), rest.data(), restBytes);
            std::memcpy(mapped.data() + restBytes, weights.data(), weightBytes);
        }
        auto allocator = context.allocator();
        auto list = context.commandList(*allocator.Get());
        list->CopyBufferRegion(source.Get(), 0, upload.Get(), 0, restBytes);
        list->CopyBufferRegion(influences.Get(), 0, upload.Get(), restBytes, weightBytes);
        transition(*list.Get(), *source.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(*list.Get(), *influences.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // Static payload, once at creation. No per-frame fence.
        context.wait(context.submit(*list.Get()));
        history = {};
        setup = &skinning;
    }

    // Call after the frame slot's fence wait (Slot::begin). Returns whether a
    // dispatch and tail copy were recorded. An unchanged still pose keeps the
    // last submitted result. On true the caller owns the final COPY_DEST to
    // readable-state barrier and BLAS refits.
    [[nodiscard]] bool encode(List& list, size_t slot, ID3D12Resource& destination, UINT64 offset,
                              const render::SkinProfile& job, bool reset) {
        if (!setup)
            throw std::invalid_argument("Invalid skinning frame");
        const auto bytes = UINT64(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetDesc().Width;
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid skinning target");
        auto& palette = *palettes.at(slot).Get();
        const auto plan = history.plan(*setup, job, reset);
        if (!plan.dispatch)
            return false;
        {
            // Still frames upload only the current rows. The kernel skips prior rows.
            const Mapping mapped(palette);
            std::memcpy(mapped.data(), plan.current.data(), plan.current.size_bytes());
            if (!plan.prior.empty())
                std::memcpy(mapped.data() + plan.current.size_bytes(), plan.prior.data(),
                            plan.prior.size_bytes());
        }
        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(pipeline.Get());
        list.SetComputeRoot32BitConstants(0, sizeof(job) / 4, &job, 0);
        list.SetComputeRootShaderResourceView(1, source->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(2, influences->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, palette.GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(4, scratch->GetGPUVirtualAddress());
        // Scratch decays to COMMON between submissions and is promoted to UAV.
        list.Dispatch((job.count + 127u) / 128u, 1, 1);
        transition(list, *scratch.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(&destination, offset, scratch.Get(), 0, bytes);
        return true;
    }
    // Call beside SkinUpload::committed() after a successful submission.
    void committed() { history.committed(); }

  private:
    const render::Skinning* setup{};
    size_t paletteBytes{};
    render::SkinHistory history;
    Resource source, influences, scratch;
    std::vector<Resource> palettes;
    Pipeline pipeline;
    ComPtr<ID3D12RootSignature> root;
};
} // namespace engine::gpu::d3d12
