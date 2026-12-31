#pragma once
// What the reflections of the D3D12 Pipeline keep for one view (Quality::screenReflections). Exists only when
// reserved. ../passes/reflection-trace.hpp traces them. The scene pass reads the result. See docs/reflections.md.

#include "../passes/reflection-trace.hpp"
#include "../transport.hpp"
#include "effects.hpp"

namespace engine::gpu::d3d12 {

using ReflectionPass = passes::reflection::TracePass<EffectContext>;

struct ReflectionView {
    ReflectionPass::View trace;
    EffectContext::Block surfaces, mirrored; // What the scene reads for the front surfaces and for the mirrored camera.
    // The scene draws a mirrored camera with its regular clipped programs. Without one these are empty.
    Resource radiance, motion, depth;
    Descriptors rtvs, dsv;

    ReflectionView() = default;
    ReflectionView(EffectContext& gpu, const ReflectionPass& pass, UINT width, UINT height)
        : trace(pass.view(gpu, {width, height})), surfaces(gpu.block({sizeof(detail::Constants), "Reflection surfaces"})) {}

    // Returns what the mirrored camera takes, or zero when it does not fit.
    UINT64 addMirror(Context& context, EffectContext& effects, const ReflectionPass& pass, UINT width, UINT height, UINT samples,
                     bool reverse, UINT64 budget, bool temporal) {
        if (!detail::canMirror(width, height, samples, temporal))
            return 0;
        auto& gpu = *context.gpu.Get();
        const auto size = detail::mirrorExtent(width, height);
        auto color = imageDesc(size.x, size.y, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        auto z = imageDesc(size.x, size.y, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        color.SampleDesc.Count = z.SampleDesc.Count = samples;
        const auto cost = [&](const D3D12_RESOURCE_DESC& desc) { return gpu.GetResourceAllocationInfo(0, 1, &desc).SizeInBytes; };
        UINT64 bytes = 2 * cost(color) + cost(z);
        for (const auto& image : passes::reflection::mirrorImages({size.x, size.y}, samples, temporal))
            bytes += cost(EffectContext::described(image));
        if (bytes > budget)
            return 0;
        pass.addMirror(effects, trace, {size.x, size.y});
        mirrored = effects.block({sizeof(detail::Constants), "Reflection mirror"});
        D3D12_CLEAR_VALUE clear{};
        clear.Format = HDR_FORMAT;
        radiance = context.create(color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                                  L"Mirror lighting and distance", &clear);
        motion = context.create(color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_HEAP_TYPE_DEFAULT, L"Mirror motion", &clear);
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil = {reverse ? 0.f : 1.f, 0};
        depth = context.create(z, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Mirror depth", &clear);
        rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        gpu.CreateRenderTargetView(radiance.Get(), nullptr, rtvs.cpu(0));
        gpu.CreateRenderTargetView(motion.Get(), nullptr, rtvs.cpu(1));
        gpu.CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
        return bytes;
    }

    void begin(List& list, bool reverse) const {
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto first = rtvs.cpu(0), z = dsv.cpu(0);
        list.OMSetRenderTargets(2, &first, TRUE, &z);
        constexpr float black[4]{};
        list.ClearRenderTargetView(first, black, 0, nullptr);
        list.ClearRenderTargetView(rtvs.cpu(1), black, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, reverse ? 0.f : 1.f, 0, 0, nullptr);
    }
    void end(List& list) const {
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
};

} // namespace engine::gpu::d3d12
