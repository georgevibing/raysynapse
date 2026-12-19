#pragma once
// Bloom pyramid of the D3D12 Pipeline (Finish::bloomFilter pyramid). Exists only with
// Quality::bloomPyramid. Reads a view's linear image from the output pass and leaves
// the sum of every level at half the view's size for the display pass. Linear, so it
// conserves light. See shaders/bloom.slang and docs/finish.md#bloom-pyramid.

#include "../output.hpp"
#include "pipeline.hpp"
#include <array>
#include <vector>

namespace engine::gpu::d3d12 {

class BloomPyramid {
  public:
    static constexpr UINT LEVELS = 6;
    static constexpr UINT PASSES = 2 * LEVELS - 1; // Down every level, up every level but the last.
    static constexpr UINT PER_PASS = 3;            // Source, detail, target.

    void create(Context& context, const std::filesystem::path& directory, UINT slots) {
        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        const D3D12_DESCRIPTOR_RANGE writes{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, 8};
        const std::array params{constants, table(reads), table(writes)};
        const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_MIRROR)};
        root = signature(*context.gpu.Get(), params, samplers);
        const Shader downCs(directory / "bloom-down.dxil"), upCs(directory / "bloom-up.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = downCs.code();
        down = build(context, compute, "Create bloom downsample");
        compute.CS = upCs.code();
        up = build(context, compute, "Create bloom upsample");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots * PASSES * PER_PASS);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // Images for a view of this size, made on first use and again when the size or
    // the linear image changes. Writes the SRV of the level sum to sum. Replacing
    // images of another size drains the GPU.
    void prepare(Context& context, UINT slot, ID3D12Resource& linear, UINT width, UINT height,
                 D3D12_CPU_DESCRIPTOR_HANDLE sum) {
        auto& v = views.at(slot);
        if (v.width == width && v.height == height && v.source == &linear)
            return;
        if (v.width != width || v.height != height) {
            if (!v.downs.empty())
                context.drain();
            v = {};
            v.levels = detail::bloomLevels(width, height);
            UINT w = width, h = height;
            for (UINT i = 0; i < v.levels; ++i) {
                w = (w + 1) / 2;
                h = (h + 1) / 2;
                const auto desc = imageDesc(w, h, FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                v.downs.push_back(context.create(desc, READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Bloom level"));
                if (i + 1 < v.levels)
                    v.ups.push_back(context.create(desc, READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Bloom sum"));
                v.sizes.push_back({w, h});
            }
            v.width = width;
            v.height = height;
        }
        v.source = &linear;
        // Pass p of the slot: down passes 0..levels-1, then up passes for levels-2..0.
        UINT p = 0;
        for (UINT i = 0; i < v.levels; ++i, ++p) {
            srv(context, slot, p, 0, i == 0 ? linear : *v.downs[i - 1].Get());
            srv(context, slot, p, 1, i == 0 ? linear : *v.downs[i - 1].Get());
            uav(context, slot, p, *v.downs[i].Get());
        }
        for (UINT i = v.levels - 1; i-- > 0; ++p) {
            srv(context, slot, p, 0, coarser(v, i));
            srv(context, slot, p, 1, *v.downs[i].Get());
            uav(context, slot, p, *v.ups[i].Get());
        }
        const auto& last = v.ups.empty() ? v.downs[0] : v.ups[0];
        context.gpu->CreateShaderResourceView(last.Get(), nullptr, sum);
    }
    void release(UINT slot) { views.at(slot) = {}; }
    // Bytes of the view's levels, zero before first use.
    [[nodiscard]] UINT64 bytes(Context& context, UINT slot) const {
        UINT64 total = 0;
        for (const auto* list : {&views.at(slot).downs, &views.at(slot).ups})
            for (const auto& image : *list) {
                const auto desc = image->GetDesc();
                total += context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
            }
        return total;
    }

    // The linear image must be readable by shaders. Leaves every level readable.
    // Sets this pass's descriptor heap: the caller sets its own again afterwards.
    void record(List& list, UINT slot) {
        auto& v = views.at(slot);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        UINT p = 0;
        std::array<UINT, 2> from{v.width, v.height};
        for (UINT i = 0; i < v.levels; ++i, ++p) {
            dispatch(list, slot, p, down.Get(), from, v.sizes[i], *v.downs[i].Get());
            from = v.sizes[i];
        }
        for (UINT i = v.levels - 1; i-- > 0; ++p)
            dispatch(list, slot, p, up.Get(), v.sizes[i + 1], v.sizes[i], *v.ups[i].Get());
    }

  private:
    static constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct View {
        UINT width = 0, height = 0, levels = 0;
        const ID3D12Resource* source = nullptr; // The linear image the descriptors read.
        std::vector<Resource> downs, ups;
        std::vector<std::array<UINT, 2>> sizes;
    };
    static ID3D12Resource& coarser(View& v, UINT i) {
        return i + 2 == v.levels ? *v.downs[i + 1].Get() : *v.ups[i + 1].Get();
    }
    [[nodiscard]] UINT index(UINT slot, UINT pass, UINT k) const { return (slot * PASSES + pass) * PER_PASS + k; }
    void srv(Context& context, UINT slot, UINT pass, UINT k, ID3D12Resource& image) {
        context.gpu->CreateShaderResourceView(&image, nullptr, heap.cpu(index(slot, pass, k)));
    }
    void uav(Context& context, UINT slot, UINT pass, ID3D12Resource& image) {
        context.gpu->CreateUnorderedAccessView(&image, nullptr, nullptr, heap.cpu(index(slot, pass, 2)));
    }
    void dispatch(List& list, UINT slot, UINT pass, ID3D12PipelineState* program, std::array<UINT, 2> source,
                  std::array<UINT, 2> target, ID3D12Resource& image) {
        const float constants[8] = {float(source[0]), float(source[1]), 1.f / float(source[0]), 1.f / float(source[1]),
                                    float(target[0]), float(target[1]), 1.f / float(target[0]), 1.f / float(target[1])};
        transition(list, image, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetPipelineState(program);
        list.SetComputeRoot32BitConstants(0, 8, constants, 0);
        list.SetComputeRootDescriptorTable(1, heap.gpu(index(slot, pass, 0)));
        list.SetComputeRootDescriptorTable(2, heap.gpu(index(slot, pass, 2)));
        list.Dispatch((target[0] + 7) / 8, (target[1] + 7) / 8, 1);
        transition(list, image, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
    }
    ComPtr<ID3D12RootSignature> root;
    Pipeline down, up;
    Descriptors heap;
    std::vector<View> views;
};

} // namespace engine::gpu::d3d12
