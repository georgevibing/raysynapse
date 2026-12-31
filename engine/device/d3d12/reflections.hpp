#pragma once
// What the reflections of the D3D12 Pipeline keep for one view (Quality::screenReflections). Exists only when
// reserved. ../passes/reflection-trace.hpp traces them. The scene pass reads the result. See docs/reflections.md.

#include "../passes/reflection-trace.hpp"
#include "../transport.hpp"
#include "effects.hpp"
#include "view-image.hpp"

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

    void addMirror(Context& context, EffectContext& effects, const ReflectionPass& pass, UINT width, UINT height, UINT samples, bool reverse) {
        using passes::view::Reflected;
        auto& gpu = *context.gpu.Get();
        const auto size = detail::mirrorExtent(width, height);
        const auto list = passes::view::mirrored({size.x, size.y}, samples);
        pass.addMirror(effects, trace, {size.x, size.y});
        mirrored = effects.block({sizeof(detail::Constants), "Reflection mirror"});
        radiance = drawnImage(context, list[Reflected::light], {.state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE});
        motion = drawnImage(context, list[Reflected::motion], {.state = D3D12_RESOURCE_STATE_RENDER_TARGET});
        depth = drawnImage(context, list[Reflected::depth], {.reverse = reverse});
        rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        gpu.CreateRenderTargetView(radiance.Get(), nullptr, rtvs.cpu(0));
        gpu.CreateRenderTargetView(motion.Get(), nullptr, rtvs.cpu(1));
        gpu.CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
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
