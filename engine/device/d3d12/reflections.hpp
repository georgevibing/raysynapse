#pragma once
// Screen-space reflections of the D3D12 Pipeline (Quality::screenReflections). Exists only when
// reserved. Owns each view's pyramid of the previous frame, the compute pass that builds it after
// the resolve and the constants the scene pass reads. See shaders/reflections.slang,
// shaders/reflect-pyramid.slang and docs/reflections.md.

#include "../reflections.hpp"
#include "pipeline.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <vector>

namespace engine::gpu::d3d12 {

class ReflectionPass {
  public:
    static constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    // Source and target of the first pass from either history, then one pair per further level.
    static constexpr UINT PER_SLOT = 2 * (detail::reflectionLevels + 1);

    void create(Context& context, const std::filesystem::path& directory, UINT slots) {
        const std::array ranges{D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
                                D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
        D3D12_ROOT_PARAMETER pair{};
        pair.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        pair.DescriptorTable = {UINT(ranges.size()), ranges.data()};
        const std::array params{pair};
        root = signature(*context.gpu.Get(), params, {});
        const Shader firstCs(directory / "reflect-first.dxil"), reduceCs(directory / "reflect-reduce.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = firstCs.code();
        first = build(context, compute, "Create reflection pyramid");
        compute.CS = reduceCs.code();
        reduce = build(context, compute, "Create reflection pyramid");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots * PER_SLOT);
        constants = context.buffer(UINT64(slots) * FRAME_COUNT * 256, D3D12_RESOURCE_STATE_GENERIC_READ,
                                   D3D12_HEAP_TYPE_UPLOAD, L"Reflection constants");
        sources.resize(slots);
        sizes.resize(slots);
        frames.resize(slots);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // Mip levels of the half-size pyramid of a view.
    static UINT levels(UINT width, UINT height) {
        const UINT w = (width + 1) / 2, h = (height + 1) / 2;
        return std::min<UINT>(detail::reflectionLevels, std::bit_width(std::max(w, h)));
    }
    // A view's pyramid, readable by every stage. 2.7 bytes a view pixel.
    static Resource image(Context& context, UINT width, UINT height) {
        auto desc = imageDesc((width + 1) / 2, (height + 1) / 2, FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        desc.MipLevels = UINT16(levels(width, height));
        return context.create(desc, READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Reflection pyramid");
    }

    // The views a slot's passes use. Call only while no submitted list can run them, and again
    // whenever the view's histories or pyramid are replaced. The view forgets its source.
    void views(Context& context, UINT slot, ID3D12Resource& history0, ID3D12Resource& history1,
               ID3D12Resource& pyramid, UINT width, UINT height) {
        auto& gpu = *context.gpu.Get();
        const UINT count = levels(width, height);
        for (UINT h = 0; h < 2; ++h) {
            gpu.CreateShaderResourceView(h ? &history1 : &history0, nullptr, heap.cpu(index(slot, h, 0)));
            uav(gpu, pyramid, 0, heap.cpu(index(slot, h, 1)));
        }
        for (UINT k = 1; k < count; ++k) {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = FORMAT;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D = {k - 1, 1, 0, 0};
            gpu.CreateShaderResourceView(&pyramid, &view, heap.cpu(index(slot, k + 1, 0)));
            uav(gpu, pyramid, k, heap.cpu(index(slot, k + 1, 1)));
        }
        sizes.at(slot) = {width, height};
        sources.at(slot) = {};
    }
    detail::ReflectionSource& source(UINT slot) { return sources.at(slot); }
    // Frames this view has drawn since its last host cut, which shifts the step dither. The frame
    // after a cut dithers as a new view's first frame does.
    std::uint32_t frame(UINT slot, bool cut) {
        if (cut)
            frames.at(slot) = 0;
        return frames.at(slot)++;
    }

    // This frame's constants for a view's flight. The returned address stays valid until the
    // flight is reused.
    D3D12_GPU_VIRTUAL_ADDRESS upload(UINT slot, UINT flight, const detail::ReflectionConstants& c) {
        const UINT64 offset = (UINT64(slot) * FRAME_COUNT + flight) * 256;
        {
            const Mapping mapped(*constants.Get());
            std::memcpy(mapped.data() + offset, &c, sizeof(c));
        }
        return constants->GetGPUVirtualAddress() + offset;
    }

    // After the resolve wrote history `written`, which is readable by pixel shaders. Leaves it
    // and every pyramid level as they were. Sets this pass's descriptor heap: the caller sets
    // its own again afterwards.
    void record(List& list, UINT slot, UINT written, ID3D12Resource& history, ID3D12Resource& pyramid) {
        const auto [width, height] = sizes.at(slot);
        const UINT count = levels(width, height);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        transition(list, history, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, READABLE);
        UINT w = width, h = height;
        for (UINT k = 0; k < count; ++k) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            barrier(list, pyramid, k, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetPipelineState(k ? reduce.Get() : first.Get());
            list.SetComputeRootDescriptorTable(0, heap.gpu(k ? index(slot, k + 1, 0) : index(slot, written, 0)));
            list.Dispatch((w + 7) / 8, (h + 7) / 8, 1);
            barrier(list, pyramid, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
        }
        transition(list, history, READABLE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

  private:
    [[nodiscard]] static UINT index(UINT slot, UINT pass, UINT k) { return slot * PER_SLOT + 2 * pass + k; }
    static void uav(ID3D12Device& gpu, ID3D12Resource& pyramid, UINT mip, D3D12_CPU_DESCRIPTOR_HANDLE at) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = FORMAT;
        view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipSlice = mip;
        gpu.CreateUnorderedAccessView(&pyramid, nullptr, &view, at);
    }
    static void barrier(List& list, ID3D12Resource& image, UINT mip, D3D12_RESOURCE_STATES before,
                        D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {&image, mip, before, after};
        list.ResourceBarrier(1, &b);
    }
    ComPtr<ID3D12RootSignature> root;
    Pipeline first, reduce;
    Descriptors heap;
    Resource constants;
    std::vector<detail::ReflectionSource> sources;
    std::vector<std::array<UINT, 2>> sizes;
    std::vector<std::uint32_t> frames;
};

} // namespace engine::gpu::d3d12
