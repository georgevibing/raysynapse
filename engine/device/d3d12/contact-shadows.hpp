#pragma once
// Contact shadows of the D3D12 Pipeline, with Quality::contactShadows only. Compute between the depth
// of a view and its colour. The shade lies in the light buffer, so the camera pass needs no other
// binding. Mirrors webgpu/contact-shadows.hpp. See shaders/contact-shadows.slang.

#include "../contact-shadows.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <array>
#include <string>

namespace engine::gpu::d3d12 {

class ContactPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.

    void create(Context& context, const std::filesystem::path& directory) {
        const D3D12_DESCRIPTOR_RANGE images{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, UINT(sizeof(detail::ContactFrame) / 4)};
        const std::array params{constants, table(images), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        root = signature(*context.gpu.Get(), params, {});
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
        folder = directory;
        clear = program(context, "contact-clear");
    }
    // The program for a camera with this many samples.
    void add(Context& context, UINT samples) {
        march[samples > 1] = program(context, samples > 1 ? "contact-shadows4" : "contact-shadows");
    }
    [[nodiscard]] bool created() const { return root != nullptr; }
    [[nodiscard]] bool ready(UINT samples) const { return march[samples > 1] != nullptr; }

    // After the view's depth draws, with the depth in DEPTH_WRITE and the light buffer readable by
    // pixel shaders. Leaves both as it found them. The caller binds its descriptor heap again.
    void record(Context& context, List& list, UINT slot, UINT flight, UINT samples, ID3D12Resource& depth,
                ID3D12Resource& light, const detail::ContactFrame& frame) {
        const UINT at = slot * FRAME_COUNT + flight;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (samples == 4) {
            z.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else {
            z.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            z.Texture2D.MipLevels = 1;
        }
        context.gpu->CreateShaderResourceView(&depth, &z, heap.cpu(at));
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(list, light, pixel, write);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRoot32BitConstants(0, sizeof(frame) / 4, &frame, 0);
        list.SetComputeRootDescriptorTable(1, heap.gpu(at));
        list.SetComputeRootUnorderedAccessView(2, light.GetGPUVirtualAddress());
        const auto run = [&](const Pipeline& pass, UINT groups) {
            list.SetPipelineState(pass.Get());
            list.Dispatch(detail::contactRow, (groups + detail::contactRow - 1) / detail::contactRow, 1);
        };
        run(clear, (frame.layout.y * frame.layout.z + 63) / 64);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &light;
        list.ResourceBarrier(1, &barrier);
        run(march[samples > 1], detail::contactLines(frame));
        transition(list, light, write, pixel);
        transition(list, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    Pipeline program(Context& context, const char* name) const {
        const Shader code(folder / (std::string(name) + ".dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = code.code();
        return build(context, compute, "Create contact shadows");
    }
    ComPtr<ID3D12RootSignature> root;
    Pipeline clear;
    std::array<Pipeline, 2> march; // One sample, then four.
    Descriptors heap;
    std::filesystem::path folder;
};

} // namespace engine::gpu::d3d12
