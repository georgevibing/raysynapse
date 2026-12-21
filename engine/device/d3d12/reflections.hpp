#pragma once
// Screen-space reflections of the D3D12 Pipeline (Quality::screenReflections). Exists only when
// reserved. Builds the pyramid of the usable previous frame immediately before tracing.
// The scene pass reads the result. See shaders/reflections.slang,
// shaders/reflect-pyramid.slang and docs/reflections.md.

#include "../transport.hpp"
#include "pipeline.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <vector>

namespace engine::gpu::d3d12 {

// Only the first attachment is sampled. The second keeps the regular camera PSOs
// (including custom materials) compatible with this clipped color and depth pass.
struct MirrorTargets {
    Resource radiance, motion, depth, pyramid, bounds;
    Descriptors rtvs, dsv;

    static D3D12_RESOURCE_DESC description(UINT w, UINT h, UINT samples, bool z) {
        const auto size = detail::mirrorExtent(w, h);
        auto desc =
            imageDesc(size.x, size.y, z ? DEPTH_FORMAT : HDR_FORMAT,
                      z ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        return desc;
    }
    UINT64 prepare(Context& context, UINT w, UINT h, UINT samples, bool reverse, UINT64 budget);
    void begin(List& list, bool reverse) const {
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto first = rtvs.cpu(0), z = dsv.cpu(0);
        list.OMSetRenderTargets(2, &first, TRUE, &z);
        constexpr float black[4]{};
        list.ClearRenderTargetView(first, black, 0, nullptr);
        list.ClearRenderTargetView(rtvs.cpu(1), black, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, reverse ? 0.f : 1.f, 0, 0, nullptr);
    }
    void end(List& list) const {
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
};

class ReflectionPass {
  public:
    static constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    // Source and target of the first pass from either history, then one pair per further level.
    static constexpr UINT TRACE = 4 * (detail::reflectionLevels + 1);
    static constexpr UINT TRACE_VIEWS = 9;
    static constexpr UINT MIRROR = TRACE + 2 * TRACE_VIEWS;
    static constexpr UINT STRIDE = 256 + sizeof(detail::Constants);

    void create(Context& context, const std::filesystem::path& directory, UINT slots, UINT samples,
                bool mirror) {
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
        const std::array scene{D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, 0, 0, 0},
                               D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 8}};
        pair.DescriptorTable = {UINT(scene.size()), scene.data()};
        const std::array args{pair, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        const std::array linear{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        traceRoot = signature(*context.gpu.Get(), args, linear);
        const Shader cs(directory / (samples == 4 ? "reflect-trace-4.dxil" : "reflect-trace.dxil"));
        compute.pRootSignature = traceRoot.Get();
        compute.CS = cs.code();
        trace = build(context, compute, "Trace reflections");
        perSlot = MIRROR + (mirror && samples == 1 ? 4 * detail::reflectionLevels : 0);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots * perSlot);
        stride = STRIDE + (mirror ? sizeof(detail::Constants) : 0);
        constants = context.buffer(UINT64(slots) * FRAME_COUNT * stride, D3D12_RESOURCE_STATE_GENERIC_READ,
                                   D3D12_HEAP_TYPE_UPLOAD, L"Reflection constants");
        sources.resize(slots);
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
               ID3D12Resource& output, const MirrorTargets& mirror, UINT width, UINT height) {
        auto& gpu = *context.gpu.Get();
        pyramidViews(gpu, slot * perSlot, levels(width, height), history0, &history1, pyramid, bounds);
        if (mirror.pyramid) {
            const auto size = detail::mirrorExtent(width, height);
            pyramidViews(gpu, slot * perSlot + MIRROR, levels(size.x, size.y), *mirror.radiance.Get(),
                         nullptr, *mirror.pyramid.Get(), *mirror.bounds.Get());
        }
        for (UINT h = 0; h < 2; ++h) {
            const UINT base = slot * perSlot + TRACE + h * TRACE_VIEWS;
            gpu.CreateShaderResourceView(&hdr, nullptr, heap.cpu(base));
            gpu.CreateShaderResourceView(&motion, nullptr, heap.cpu(base + 1));
            gpu.CreateShaderResourceView(h ? &history1 : &history0, nullptr, heap.cpu(base + 2));
            gpu.CreateShaderResourceView(&pyramid, nullptr, heap.cpu(base + 3));
            gpu.CreateShaderResourceView(&bounds, nullptr, heap.cpu(base + 4));
            // Unused mirror inputs alias the corresponding readable camera resources.
            gpu.CreateShaderResourceView(mirror.radiance ? mirror.radiance.Get() : &hdr, nullptr,
                                         heap.cpu(base + 5));
            gpu.CreateShaderResourceView(mirror.pyramid ? mirror.pyramid.Get() : &pyramid, nullptr,
                                         heap.cpu(base + 6));
            gpu.CreateShaderResourceView(mirror.bounds ? mirror.bounds.Get() : &bounds, nullptr,
                                         heap.cpu(base + 7));
            uav(gpu, output, 0, heap.cpu(base + 8));
        }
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
                                     detail::Constants frame, const detail::Constants* mirror) {
        frame.occlusion.y = -1;
        const UINT64 offset = (UINT64(slot) * FRAME_COUNT + flight) * stride;
        {
            const Mapping mapped(*constants.Get());
            std::memcpy(mapped.data() + offset, &c, sizeof(c));
            std::memcpy(mapped.data() + offset + 256, &frame, sizeof(frame));
            if (mirror)
                std::memcpy(mapped.data() + offset + STRIDE, mirror, sizeof(*mirror));
        }
        return constants->GetGPUVirtualAddress() + offset;
    }

    // Prefilter and trace with one descriptor heap. The caller restores the camera heap.
    void computeTrace(List& list, UINT slot, UINT previous, D3D12_GPU_VIRTUAL_ADDRESS address,
                      ID3D12Resource& hdr, ID3D12Resource& motion, ID3D12Resource& history,
                      ID3D12Resource& output, ID3D12Resource& pyramid, ID3D12Resource& bounds,
                      const MirrorTargets& mirror, const detail::ReflectionConstants& values) {
        constexpr auto ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        const UINT base = slot * perSlot;
        const auto size = values.viewport;
        // The previous resolve wrote 1 - write. Keep that history readable for
        // both reductions and tracing. A cold or cut view skips the reductions.
        transition(list, history, ps, READABLE);
        if (values.limits.x > 0)
            prefilter(list, base + 4 * previous, base + 8, size.z, size.w, pyramid, bounds);
        if (values.mirror.w > 0 && mirror.pyramid) {
            // MirrorTargets::end already made the full allocation readable.
            const auto extent = detail::mirrorExtent(size.z, size.w);
            prefilter(list, base + MIRROR, base + MIRROR + 4, extent.x, extent.y,
                      *mirror.pyramid.Get(), *mirror.bounds.Get());
        }
        list.SetComputeRootSignature(traceRoot.Get());
        list.SetPipelineState(trace.Get());
        for (auto* image : {&hdr, &motion})
            transition(list, *image, ps, READABLE);
        transition(list, output, ps, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetComputeRootDescriptorTable(0, heap.gpu(base + TRACE + previous * TRACE_VIEWS));
        list.SetComputeRootConstantBufferView(1, address);
        list.Dispatch((size.x + 7) / 8, (size.y + 7) / 8, 1);
        transition(list, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, ps);
        for (auto* image : {&hdr, &motion, &history})
            transition(list, *image, READABLE, ps);
    }

  private:
    // Each group of four descriptors is one reduction. The camera has a second
    // possible source for level zero. The current mirror has just one.
    void pyramidViews(ID3D12Device& gpu, UINT base, UINT count, ID3D12Resource& source,
                      ID3D12Resource* alternate, ID3D12Resource& pyramid, ID3D12Resource& bounds) {
        const auto pair = [&](ID3D12Resource& color, ID3D12Resource& depth,
                              const D3D12_SHADER_RESOURCE_VIEW_DESC* view, UINT mip) {
            gpu.CreateShaderResourceView(&color, view, heap.cpu(base));
            uav(gpu, pyramid, mip, heap.cpu(base + 1));
            gpu.CreateShaderResourceView(&depth, view, heap.cpu(base + 2));
            uav(gpu, bounds, mip, heap.cpu(base + 3));
            base += 4;
        };
        pair(source, source, nullptr, 0);
        if (alternate)
            pair(*alternate, *alternate, nullptr, 0);
        for (UINT k = 1; k < count; ++k) {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = FORMAT;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D = {k - 1, 1, 0, 0};
            pair(pyramid, bounds, &view, k);
        }
    }
    void prefilter(List& list, UINT initial, UINT rest, UINT width, UINT height, ID3D12Resource& pyramid,
                   ID3D12Resource& bounds) {
        const UINT count = levels(width, height);
        list.SetComputeRootSignature(root.Get());
        UINT w = width, h = height;
        for (UINT k = 0; k < count; ++k) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            barrier(list, pyramid, k, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(list, bounds, k, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetPipelineState(k ? reduce.Get() : first.Get());
            list.SetComputeRootDescriptorTable(0, heap.gpu(k ? rest + 4 * (k - 1) : initial));
            list.Dispatch((w + 7) / 8, (h + 7) / 8, 1);
            barrier(list, pyramid, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
            barrier(list, bounds, k, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
        }
    }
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
    UINT perSlot = 0;
    UINT64 stride = 0;
    std::vector<detail::ReflectionSource> sources;
    std::vector<std::uint32_t> frames;
};

inline UINT64 MirrorTargets::prepare(Context& context, UINT w, UINT h, UINT samples, bool reverse,
                                     UINT64 budget) {
    if (!detail::canMirror(w, h, samples))
        return 0;
    auto& gpu = *context.gpu.Get();
    const auto color = description(w, h, samples, false);
    const auto z = description(w, h, samples, true);
    const auto colorBytes = gpu.GetResourceAllocationInfo(0, 1, &color).SizeInBytes;
    const auto depthBytes = gpu.GetResourceAllocationInfo(0, 1, &z).SizeInBytes;
    if (depthBytes > budget || colorBytes > (budget - depthBytes) / 2)
        return 0;

    UINT64 bytes = 2 * colorBytes + depthBytes;
    if (samples == 1) {
        const auto size = detail::mirrorExtent(w, h);
        const auto desc = ReflectionPass::pyramidDesc(size.x, size.y);
        const auto mipBytes = gpu.GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        if (mipBytes > (budget - bytes) / 2)
            return 0;
        bytes += 2 * mipBytes;
        pyramid = ReflectionPass::image(context, size.x, size.y);
        bounds = ReflectionPass::image(context, size.x, size.y);
    }
    D3D12_CLEAR_VALUE clear{};
    clear.Format = HDR_FORMAT;
    radiance = context.create(color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                              L"Mirror lighting and distance", &clear);
    motion = context.create(color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_HEAP_TYPE_DEFAULT,
                            L"Mirror motion", &clear);
    clear.Format = DEPTH_FORMAT;
    clear.DepthStencil = {reverse ? 0.f : 1.f, 0};
    depth =
        context.create(z, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Mirror depth", &clear);
    rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
    dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
    gpu.CreateRenderTargetView(radiance.Get(), nullptr, rtvs.cpu(0));
    gpu.CreateRenderTargetView(motion.Get(), nullptr, rtvs.cpu(1));
    gpu.CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
    return bytes;
}

} // namespace engine::gpu::d3d12
