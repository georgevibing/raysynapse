#pragma once
// The depth of each view as a pyramid, for what tests against it: clusters.hpp and hidden.hpp. Sizes:
// ../depth-pyramid.hpp. Program: ../shaders/depth-pyramid.slang. Mirrors webgpu/depth-pyramid.hpp.

#include "../depth-pyramid.hpp"
#include "../hud.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace engine::gpu::d3d12 {

class DepthPyramid {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    void create(Context& context, const std::filesystem::path& directory, bool four) {
        const D3D12_DESCRIPTOR_RANGE images{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        std::vector<D3D12_ROOT_PARAMETER> params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        auto& level = params.emplace_back();
        level.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        level.Constants = {1, 0, 4};
        params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0));
        params.push_back(table(images));
        root = signature(*context.gpu.Get(), params, {});
        const auto program = [&](const char* name) {
            const Shader code(directory / ("depth-pyramid" + std::string(name) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = root.Get();
            compute.CS = code.code();
            return build(context, compute, "Create a depth pyramid");
        };
        reduce = program("-reduce"), first[0] = program("");
        if (four)
            first[1] = program("4");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 sum = 0;
        for (const auto& eye : eyes)
            sum += eye.texels ? eye.texels->GetDesc().Width : 0;
        return sum;
    }
    // Its memory for a view of this size. False when there is too little.
    [[nodiscard]] bool reserve(Context& context, UINT slot, glm::uvec2 pixels) {
        auto& eye = eyes[slot];
        if (eye.texels && eye.pixels == pixels)
            return true;
        const pyramid::Pyramid shape(pixels);
        auto texels = context.tryBuffer(4ull * shape.texels, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                        L"Farthest depth", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto constants = context.tryBuffer(512, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Depth pyramid");
        if (!texels || !constants)
            return false;
        if (eye.texels)
            context.drain();
        eye = {std::move(texels), std::move(constants), shape, pixels, eye.before};
        return true;
    }
    // Once for each frame of a view, after reserve() and before its list opens. `vp` is the camera of this frame.
    [[nodiscard]] pyramid::Seen begin(UINT slot, bool reversed, const glm::mat4& vp, bool cut) {
        auto& eye = eyes[slot];
        if (std::exchange(eye.empty, false)) {
            const pyramid::Constants constants{{glm::vec2(eye.pixels), reversed ? 1.f : 0.f, 0}, eye.shape.mips};
            const Mapping mapped(*eye.constants.Get());
            std::memcpy(mapped.data(), &constants, sizeof(constants));
            cut = true;
        }
        return {eye.shape.mips, std::exchange(eye.before, vp), !cut};
    }
    // In the list, before anything reads it.
    void open(List& list, UINT slot) const { transition(list, *eyes[slot].texels.Get(), D3D12_RESOURCE_STATE_COMMON, READABLE); }
    // Look at the depth that this view has now. It is in DEPTH_WRITE and comes back in it. The caller binds its
    // descriptor heap again.
    void cover(Context& context, List& list, UINT slot, UINT flight, ID3D12Resource& depth, UINT samples) {
        auto& eye = eyes[slot];
        const UINT at = slot * FRAME_COUNT + flight;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples != 4)
            z.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(&depth, &z, heap.cpu(at));
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE);
        transition(list, *eye.texels.Get(), READABLE, WRITTEN);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(FRAME, eye.constants->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(TEXELS, eye.texels->GetGPUVirtualAddress());
        list.SetComputeRootDescriptorTable(IMAGE, heap.gpu(at));
        list.SetPipelineState(first[samples == 4].Get());
        const auto fill = [&](unsigned level) {
            list.Dispatch((eye.shape.mips[level].y + 7) / 8, (eye.shape.mips[level].z + 7) / 8, 1);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = eye.texels.Get();
            list.ResourceBarrier(1, &barrier);
        };
        fill(0);
        list.SetPipelineState(reduce.Get());
        for (UINT level = 0; level + 1 < eye.shape.levels; ++level) {
            list.SetComputeRoot32BitConstant(LEVEL, level, 0);
            fill(level + 1);
        }
        transition(list, *eye.texels.Get(), WRITTEN, READABLE);
        transition(list, depth, READABLE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }
    [[nodiscard]] GpuAddress address(UINT slot) const { return eyes[slot].texels->GetGPUVirtualAddress(); }

  private:
    enum Root : UINT { FRAME, LEVEL, TEXELS, IMAGE };
    static constexpr auto READABLE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto WRITTEN = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    struct Eye {
        Resource texels, constants;
        pyramid::Pyramid shape;
        glm::uvec2 pixels{0};
        glm::mat4 before{1};
        bool empty = true; // No frame has used it.
    };
    ComPtr<ID3D12RootSignature> root;
    Pipeline reduce;
    std::array<Pipeline, 2> first; // One sample, then four.
    std::array<Eye, SLOTS> eyes;
    Descriptors heap;
};

} // namespace engine::gpu::d3d12
