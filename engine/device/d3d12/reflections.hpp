#pragma once
// Screen-space reflections of the D3D12 Pipeline (Quality::screenReflections). Exists only when
// reserved. Owns each view's pyramid of the previous frame, the compute pass that builds it after
// the resolve and the constants the scene pass reads. See shaders/reflections.slang,
// shaders/reflect-pyramid.slang and docs/reflections.md.

#include "../transport.hpp"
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
    static constexpr UINT TRACE = 4 * (detail::reflectionLevels + 1);
    static constexpr UINT PER_SLOT = TRACE + 2 * 6;
    static constexpr UINT STRIDE = 256 + sizeof(detail::Constants);

    void create(Context& context, const std::filesystem::path& directory, UINT slots, UINT samples) {
        const std::array ranges{D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
                                D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1},
                                D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 2},
                                D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 1, 0, 3}};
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
        const std::array scene{D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 0, 0, 0},
                               D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 5}};
        pair.DescriptorTable = {UINT(scene.size()), scene.data()};
        const std::array args{pair, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        const std::array linear{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        traceRoot = signature(*context.gpu.Get(), args, linear);
        const Shader cs(directory / (samples == 4 ? "reflect-trace-4.dxil" : "reflect-trace.dxil"));
        compute.pRootSignature = traceRoot.Get();
        compute.CS = cs.code();
        trace = build(context, compute, "Trace reflections");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots * PER_SLOT);
        constants = context.buffer(UINT64(slots) * FRAME_COUNT * STRIDE, D3D12_RESOURCE_STATE_GENERIC_READ,
                                   D3D12_HEAP_TYPE_UPLOAD, L"Reflection constants");
        sources.resize(slots);
        sizes.resize(slots);
        frames.resize(slots);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // Mip levels of the half-size pyramid of a view.
    static UINT levels(UINT width, UINT height) { return detail::reflectionMipCount(width, height); }

    static D3D12_RESOURCE_DESC fullDesc(UINT width, UINT height) {
        return imageDesc(width, height, FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    static D3D12_RESOURCE_DESC pyramidDesc(UINT width, UINT height) {
        auto desc = fullDesc((width + 1) / 2, (height + 1) / 2);
        desc.MipLevels = UINT16(levels(width, height));
        return desc;
    }
    // A view's pyramid, readable by every stage. 2.7 bytes a view pixel.
    static Resource image(Context& context, UINT width, UINT height) {
        return context.create(pyramidDesc(width, height), READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Reflection pyramid");
    }

    static Resource result(Context& context, UINT width, UINT height) {
        return context.create(fullDesc(width, height), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                              D3D12_HEAP_TYPE_DEFAULT, L"Reflection radiance and confidence");
    }

    // The views a slot's passes use. Call only while no submitted list can run them, and again
    // whenever the view's histories or pyramid are replaced. The view forgets its source.
    void views(Context& context, UINT slot, ID3D12Resource& history0, ID3D12Resource& history1,
               ID3D12Resource& pyramid, ID3D12Resource& bounds, ID3D12Resource& hdr, ID3D12Resource& motion,
               ID3D12Resource& output, UINT width, UINT height) {
        auto& gpu = *context.gpu.Get();
        const UINT count = levels(width, height);
        for (UINT h = 0; h < 2; ++h) {
            gpu.CreateShaderResourceView(h ? &history1 : &history0, nullptr, heap.cpu(index(slot, h, 0)));
            uav(gpu, pyramid, 0, heap.cpu(index(slot, h, 1)));
            gpu.CreateShaderResourceView(h ? &history1 : &history0, nullptr, heap.cpu(index(slot, h, 2)));
            uav(gpu, bounds, 0, heap.cpu(index(slot, h, 3)));
            const UINT base = slot * PER_SLOT + TRACE + h * 6;
            gpu.CreateShaderResourceView(&hdr, nullptr, heap.cpu(base));
            gpu.CreateShaderResourceView(&motion, nullptr, heap.cpu(base + 1));
            gpu.CreateShaderResourceView(h ? &history1 : &history0, nullptr, heap.cpu(base + 2));
            gpu.CreateShaderResourceView(&pyramid, nullptr, heap.cpu(base + 3));
            gpu.CreateShaderResourceView(&bounds, nullptr, heap.cpu(base + 4));
            uav(gpu, output, 0, heap.cpu(base + 5));
        }
        for (UINT k = 1; k < count; ++k) {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = FORMAT;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D = {k - 1, 1, 0, 0};
            gpu.CreateShaderResourceView(&pyramid, &view, heap.cpu(index(slot, k + 1, 0)));
            uav(gpu, pyramid, k, heap.cpu(index(slot, k + 1, 1)));
            gpu.CreateShaderResourceView(&bounds, &view, heap.cpu(index(slot, k + 1, 2)));
            uav(gpu, bounds, k, heap.cpu(index(slot, k + 1, 3)));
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
    D3D12_GPU_VIRTUAL_ADDRESS upload(UINT slot, UINT flight, const detail::ReflectionConstants& c,
                                      detail::Constants frame) {
        frame.occlusion.y = -1;
        const UINT64 offset = (UINT64(slot) * FRAME_COUNT + flight) * STRIDE;
        {
            const Mapping mapped(*constants.Get());
            std::memcpy(mapped.data() + offset, &c, sizeof(c));
            std::memcpy(mapped.data() + offset + 256, &frame, sizeof(frame));
        }
        return constants->GetGPUVirtualAddress() + offset;
    }

    // Read the temporary surface attributes, then give the attachments back to the camera.
    void computeTrace(List& list, UINT slot, UINT previous, D3D12_GPU_VIRTUAL_ADDRESS address,
                      ID3D12Resource& hdr, ID3D12Resource& motion, ID3D12Resource& history,
                      ID3D12Resource& output, UINT width, UINT height) {
        constexpr auto ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(traceRoot.Get());
        list.SetPipelineState(trace.Get());
        for (auto* image : {&hdr, &motion, &history})
            transition(list, *image, ps, READABLE);
        transition(list, output, ps, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetComputeRootDescriptorTable(0, heap.gpu(slot * PER_SLOT + TRACE + previous * 6));
        list.SetComputeRootConstantBufferView(1, address);
        list.Dispatch((width + 7) / 8, (height + 7) / 8, 1);
        transition(list, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, ps);
        for (auto* image : {&hdr, &motion, &history})
            transition(list, *image, READABLE, ps);
    }

    // After the resolve wrote history `written`, which is readable by pixel shaders. Leaves it
    // and every pyramid level as they were. Sets this pass's descriptor heap: the caller sets
    // its own again afterwards.
    void record(List& list, UINT slot, UINT written, ID3D12Resource& history, ID3D12Resource& pyramid, ID3D12Resource& bounds) {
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
            barrier(list, bounds, k, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetPipelineState(k ? reduce.Get() : first.Get());
            list.SetComputeRootDescriptorTable(0, heap.gpu(k ? index(slot, k + 1, 0) : index(slot, written, 0)));
            list.Dispatch((w + 7) / 8, (h + 7) / 8, 1);
            barrier(list, pyramid, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
            barrier(list, bounds, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
        }
        transition(list, history, READABLE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

  private:
    [[nodiscard]] static UINT index(UINT slot, UINT pass, UINT k) { return slot * PER_SLOT + 4 * pass + k; }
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
    ComPtr<ID3D12RootSignature> root, traceRoot;
    Pipeline first, reduce, trace;
    Descriptors heap;
    Resource constants;
    std::vector<detail::ReflectionSource> sources;
    std::vector<std::array<UINT, 2>> sizes;
    std::vector<std::uint32_t> frames;
};

} // namespace engine::gpu::d3d12
