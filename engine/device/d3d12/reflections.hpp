#pragma once
// What the reflections of the D3D12 Pipeline keep for one view (Quality::screenReflections). Exists only when
// reserved. ../passes/reflection-trace.hpp traces them. The scene pass reads the result. See docs/reflections.md.

#include "../passes/reflection-trace.hpp"
#include "../transport.hpp"
#include "effects.hpp"
#include "scene-view.hpp"
#include "view-image.hpp"

namespace engine::gpu::d3d12 {

using ReflectionPass = passes::reflection::TracePass<EffectContext>;

struct ReflectionView {
    ReflectionPass::View trace;
    EffectContext::Block surfaces, mirrored; // What the scene reads for the front surfaces and for the mirrored camera.
    // The scene draws a mirrored camera with its regular clipped programs. Without one these are empty.
    Resource radiance, motion, depth;
    Descriptors rtvs, dsv;
    float farthest = 1; // What a clear writes into the depth.

    ReflectionView() = default;
    ReflectionView(EffectContext& gpu, const ReflectionPass& pass, UINT width, UINT height)
        : trace(pass.view(gpu, {width, height})), surfaces(gpu.block({sizeof(detail::Constants), "Reflection surfaces"})) {}

    // What its images and buffers take on the card.
    [[nodiscard]] UINT64 bytes(const CardSizes& sizes) const {
        const auto of = [&](const auto&... made) { return (sizes.of(made.resource) + ...); };
        return sizes.of(radiance) + sizes.of(motion) + sizes.of(depth) + of(trace.result, trace.tiles, trace.counts, trace.before.color,
               trace.before.bounds, trace.history[0], trace.history[1], trace.mirrored.color, trace.mirrored.bounds);
    }

    // With NewMemory::unknown the caller submits clearMirror() before any other use of the images.
    void addMirror(Context& context, EffectContext& effects, const ReflectionPass& pass, UINT width, UINT height, UINT samples, bool reverse,
                   NewMemory holds = NewMemory::zeroed) {
        using passes::view::Reflected;
        auto& gpu = *context.gpu.Get();
        const auto size = detail::mirrorExtent(width, height);
        const auto list = passes::view::mirrored({size.x, size.y}, samples);
        pass.addMirror(effects, trace, {size.x, size.y});
        mirrored = effects.block({sizeof(detail::Constants), "Reflection mirror"});
        radiance = drawnImage(context, list[Reflected::light], {.state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, .holds = holds});
        motion = drawnImage(context, list[Reflected::motion], {.state = D3D12_RESOURCE_STATE_RENDER_TARGET, .holds = holds});
        depth = drawnImage(context, list[Reflected::depth], {.reverse = reverse, .holds = holds});
        farthest = emptyDepth(reverse);
        rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        gpu.CreateRenderTargetView(radiance.Get(), nullptr, rtvs.cpu(0));
        gpu.CreateRenderTargetView(motion.Get(), nullptr, rtvs.cpu(1));
        gpu.CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
    }
    // Fills the images of a new mirrored camera. Does nothing without one.
    void clearMirror(List& list) const {
        if (!radiance)
            return;
        constexpr std::array<float, 4> none{};
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list.ClearRenderTargetView(rtvs.cpu(0), none.data(), 0, nullptr);
        transition(list, *radiance.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        list.ClearRenderTargetView(rtvs.cpu(1), none.data(), 0, nullptr);
        list.ClearDepthStencilView(dsv.cpu(0), D3D12_CLEAR_FLAG_DEPTH, farthest, 0, 0, nullptr);
    }
    // For the steps of the scene. The motion rests as a target until the trace.
    [[nodiscard]] ScenePlace place(GpuAddress constants, rhi::Extent size, float empty) const {
        return {constants, {{{rtvs.cpu(0), radiance.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}, {rtvs.cpu(1)}}}, 2, dsv.cpu(0), size, empty};
    }
};

} // namespace engine::gpu::d3d12
