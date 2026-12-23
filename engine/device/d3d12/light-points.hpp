#pragma once
// Light points of the D3D12 Pipeline, with probe light or ambient occlusion. Compute between the
// depth of a view and its colour. The points lie in the light buffer, so the camera pass needs no
// other binding. Mirrors webgpu/light-points.hpp. See shaders/light-points.slang.

#include "../light-points.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <array>
#include <string>

namespace engine::gpu::d3d12 {

class LightPointPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.

    void create(Context& context, const std::filesystem::path& directory) {
        const D3D12_DESCRIPTOR_RANGE images{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, UINT(sizeof(detail::PointFrame) / 4)};
        const std::array params{constants, table(images), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        const std::array nearest{sampler(0, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        root = signature(*context.gpu.Get(), params, nearest);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
        folder = directory;
    }
    // The programs for a camera with this many samples, for the terms that the Pipeline reserves.
    void add(Context& context, UINT samples, bool probes, bool occlusion) {
        const bool four = samples > 1;
        auto& kind = kinds[four];
        const auto program = [&](const char* name) {
            const Shader code(folder / (std::string(name) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = root.Get();
            compute.CS = code.code();
            return build(context, compute, "Create light points");
        };
        kind.place = program(four ? "point-place4" : "point-place");
        if (probes)
            kind.probes = program("point-probes");
        if (occlusion) {
            kind.shade = program(four ? "point-shade4" : "point-shade");
            kind.smooth = program("point-smooth");
        }
    }
    [[nodiscard]] bool created() const { return root != nullptr; }
    [[nodiscard]] bool ready(UINT samples) const { return kinds[samples > 1].place != nullptr; }

    // After the view's depth draws, with the depth in DEPTH_WRITE and the light buffer readable by
    // pixel shaders. Leaves both as it found them. The caller binds its descriptor heap again.
    // Terms that are off cost nothing.
    void record(Context& context, List& list, UINT slot, UINT flight, UINT samples, ID3D12Resource& depth,
                ID3D12Resource& light, const detail::PointFrame& frame, LightPointState terms) {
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
        const auto& kind = kinds[samples > 1];
        // Each step reads what the one before wrote. The second layer has its own groups.
        const auto run = [&](const Pipeline& program, UINT layers, bool after = true) {
            if (after) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = &light;
                list.ResourceBarrier(1, &barrier);
            }
            list.SetPipelineState(program.Get());
            list.Dispatch((frame.layout.y + 7) / 8, (frame.layout.z + 7) / 8, layers);
        };
        run(kind.place, 1, false);
        if (terms.probes)
            run(kind.probes, detail::pointLayers);
        if (terms.occlusion) {
            run(kind.shade, detail::pointLayers);
            run(kind.smooth, detail::pointLayers);
        }
        transition(list, light, write, pixel);
        transition(list, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    struct Kind {
        Pipeline place, probes, shade, smooth;
    };
    ComPtr<ID3D12RootSignature> root;
    std::array<Kind, 2> kinds; // One sample, then four.
    Descriptors heap;
    std::filesystem::path folder;
};

} // namespace engine::gpu::d3d12
