// SPDX-License-Identifier: MIT
#pragma once
// An experiment behind RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE. It looks again at the tiles of a resolved picture that need
// it most and shows the picture with what it found. Another finish keeps the display of passes/display.hpp.

#include "../hud.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <filesystem>

namespace engine::gpu::d3d12 {

class AdaptiveResolve {
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.

  public:
    void create(Context& context, const std::filesystem::path& directory) {
        const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_MIRROR)};
        const D3D12_DESCRIPTOR_RANGE inputRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0};
        const D3D12_DESCRIPTOR_RANGE resolved{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 3, 0, 0};
        const std::array bindings{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), table(inputRange), table(resolved),
                                  descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        boundedRoot = signature(*context.gpu.Get(), bindings, samplers);
        const auto createPass = [&](const char* name) {
            const Shader shader(directory / name);
            D3D12_COMPUTE_PIPELINE_STATE_DESC step{};
            step.pRootSignature = boundedRoot.Get();
            step.CS = shader.code();
            return build(context, step, name);
        };
        scoreTiles = createPass("adaptive-scoreTiles.dxil");
        D3D12_FEATURE_DATA_D3D12_OPTIONS1 lanes{};
        const bool fixed32 = SUCCEEDED(context.gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &lanes, sizeof(lanes))) &&
                             lanes.WaveOps && lanes.WaveLaneCountMin == 32 &&
                             lanes.WaveLaneCountMax == 32;
        selectTiles = createPass(fixed32 ? "adaptive-selectWave.dxil" : "adaptive-selectTiles.dxil");
        sampleTiles = createPass("adaptive-sampleTiles.dxil");

        const D3D12_DESCRIPTOR_RANGE image{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, WORDS};
        const std::array shown{constants, table(image), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1)};
        displayRoot = signature(*context.gpu.Get(), shown, samplers);
        const Shader vs(directory / "output-vs.dxil"), ps(directory / "adaptive-ps.dxil");
        auto desc = graphics(displayRoot.Get(), vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = OUTPUT_FORMAT;
        boundedDisplay = build(context, desc);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS);
    }
    [[nodiscard]] bool acceptsTiles(UINT width, UINT height) const {
        const UINT64 count = tiles(width, height);
        return boundedRoot && count >= 50 && count <= 65535;
    }
    // For the linear picture of a view, before its frame records anything. Another picture waits for the graphics card.
    void prepare(Context& context, UINT slot, UINT width, UINT height, ID3D12Resource& linear) {
        if (pictures.at(slot).Get() == &linear)
            return;
        if (pictures[slot])
            context.drain();
        release(slot);
        const UINT64 count = tiles(width, height);
        tileLists.at(slot) = context.buffer(4 * (count + 65 * (count / 50)), D3D12_RESOURCE_STATE_COMMON,
                                            D3D12_HEAP_TYPE_DEFAULT, L"Adaptive display tiles",
                                            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        context.gpu->CreateShaderResourceView(&linear, nullptr, heap.cpu(slot));
        pictures[slot] = &linear;
    }
    // Only while no submitted list can read them.
    void release(UINT slot) {
        tileLists.at(slot).Reset();
        pictures.at(slot).Reset();
    }

    // The camera heap is still bound. Borrow only this view's resolve inputs and output.
    // The caller consumes the list immediately in show(), on the same command list.
    bool revisit(List& list, const detail::OutputFrame& frame, D3D12_GPU_VIRTUAL_ADDRESS camera,
                 D3D12_GPU_DESCRIPTOR_HANDLE inputs, D3D12_GPU_DESCRIPTOR_HANDLE resolved,
                 const std::array<ID3D12Resource*, 4>& imagesIn) {
        auto& store = tileLists.at(frame.view.x);
        if (!store || !boundedRoot || frame.display.w <= 0 || frame.display.x > 0 || frame.exposure.y > 0 ||
            frame.view.w || frame.frame.z || frame.frame.w)
            return false;
        for (auto* image : imagesIn)
            if (!image)
                return false;
        const TimedPass pass(list, "Adaptive sampling");
        constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto both = read | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto writing = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        for (auto* image : imagesIn)
            transition(list, *image, read, both);
        transition(list, *store.Get(), D3D12_RESOURCE_STATE_COMMON, writing);
        list.SetComputeRootSignature(boundedRoot.Get());
        list.SetComputeRootConstantBufferView(0, camera);
        list.SetComputeRootDescriptorTable(1, inputs);
        list.SetComputeRootDescriptorTable(2, resolved);
        list.SetComputeRootUnorderedAccessView(3, store->GetGPUVirtualAddress());
        const UINT x = (frame.view.y + 7) / 8, y = (frame.view.z + 7) / 8;
        list.SetPipelineState(scoreTiles.Get());
        list.Dispatch(x, y, 1);
        written(list, *store.Get());
        list.SetPipelineState(selectTiles.Get());
        list.Dispatch(1, 1, 1);
        written(list, *store.Get());
        list.SetPipelineState(sampleTiles.Get());
        list.Dispatch(x * y / 50, 1, 1);
        transition(list, *store.Get(), writing, read);
        for (auto* image : imagesIn)
            transition(list, *image, both, read);
        return true;
    }
    // Instead of the display program, over the whole output target. The linear picture is readable.
    void show(List& list, const detail::OutputFrame& frame, D3D12_CPU_DESCRIPTOR_HANDLE output) {
        const TimedPass pass(list, "Output");
        const UINT slot = frame.view.x;
        auto& store = *tileLists.at(slot).Get();
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(displayRoot.Get());
        list.SetGraphicsRoot32BitConstants(0, WORDS, &frame, 0);
        list.SetGraphicsRootDescriptorTable(1, heap.gpu(slot));
        list.SetGraphicsRootShaderResourceView(2, store.GetGPUVirtualAddress());
        list.SetPipelineState(boundedDisplay.Get());
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.OMSetRenderTargets(1, &output, FALSE, nullptr);
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, store, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    }

  private:
    static constexpr UINT WORDS = sizeof(detail::OutputFrame) / 4;
    static UINT64 tiles(UINT width, UINT height) { return UINT64((width + 7) / 8) * ((height + 7) / 8); }
    static void written(List& list, ID3D12Resource& resource) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &resource;
        list.ResourceBarrier(1, &barrier);
    }
    ComPtr<ID3D12RootSignature> boundedRoot, displayRoot;
    Pipeline scoreTiles, selectTiles, sampleTiles, boundedDisplay;
    std::array<Resource, SLOTS> tileLists{}, pictures{}; // The second ones are those of the display.
    Descriptors heap;
};

} // namespace engine::gpu::d3d12
