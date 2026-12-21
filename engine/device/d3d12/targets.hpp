#pragma once

// Offscreen views for the photometric raster Pipeline. Each target owns its
// HDR, motion, depth, history, descriptor table and flight slots. The scene
// geometry, shaders, light map and environment stay shared.

#include "overlay.hpp"
#include "reflections.hpp"
#include "slot.hpp"
#include <stdexcept>
#include <vector>

namespace engine::gpu::d3d12 {

// Allocation size of one complete target set. Replacing a set briefly holds both.
inline constexpr UINT64 targetMemoryLimit = UINT64(768) << 20;

// Shared over raster profile switches (which always cut history), never
// over simultaneous targets. The write index follows the colour history.
struct TemporalPair {
    std::array<Resource, 2> data;
    UINT64 bytes = 0;
    bool enhanced = false;
};

struct TargetView {
    // The first five entries are also RTV slots. HDR and MOTION must stay adjacent.
    enum Image : UINT { HDR, MOTION, HISTORY0, HISTORY1, COLOR, DEPTH, IMAGES };
    struct Flight {
        Slot slot;
        Resource lights;
        Resource shadows; // Page table and transforms. Created on first use with a page pool.
    };
    RenderTarget shape;
    UINT64 imageBytes = 0;
    TemporalPair temporal;
    std::array<Resource, IMAGES> images;
    Resource reflection, depthRange;
    MirrorTargets mirror;
    Resource pyramid; // Quality::screenReflections: the previous frame, halved. See reflections.hpp.
    Descriptors rtvs, dsv, heap;
    // Separate from the window path, so several views in one frame do not wait on each other.
    std::array<Flight, FRAME_COUNT> flights;
    unsigned write = 0;
    size_t cursor = 0;
};

struct TargetSet {
    HudPass hud;
    std::array<Slot, FRAME_COUNT> slots; // Window composition only.
    std::array<UploadRing, FRAME_COUNT> rings;
    std::vector<TargetView> targets;
    std::vector<uint8_t> drawn;
    size_t cursor = 0;
    // Set while commands are recorded. It stays set if recording or submission throws.
    bool failed = false;
};

inline D3D12_RESOURCE_DESC targetDesc(const RenderTarget& shape, UINT image, UINT samples) {
    const bool z = image == TargetView::DEPTH;
    const auto format = z                            ? DEPTH_FORMAT
                        : image == TargetView::COLOR ? DXGI_FORMAT_R8G8B8A8_TYPELESS
                                                     : HDR_FORMAT;
    auto desc = imageDesc(shape.width, shape.height, format,
                          z ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    if (z || image == TargetView::HDR || image == TargetView::MOTION)
        desc.SampleDesc.Count = samples;
    return desc;
}

// Uses the adapter's own allocation sizes. Call before creating anything.
inline std::array<UINT64, maxTargets> checkTargetMemory(Context& context, std::span<const RenderTarget> list,
                                                       UINT samples, bool reflections) {
    std::array<UINT64, maxTargets> bytes{};
    UINT64 total = 0;
    for (size_t t = 0; t < list.size(); ++t) {
        const auto charge = [&](const D3D12_RESOURCE_DESC& desc, UINT count) {
            const auto info = context.gpu->GetResourceAllocationInfo(0, 1, &desc);
            if (info.SizeInBytes > (targetMemoryLimit - total) / count)
                throw std::length_error("Pipeline render targets exceed 768 MiB. Use fewer or smaller targets, "
                                        "or one scene sample");
            total += info.SizeInBytes * count;
            bytes[t] += info.SizeInBytes * count;
        };
        for (UINT i = 0; i < TargetView::IMAGES; ++i)
            charge(targetDesc(list[t], i, samples), 1);
        if (reflections) {
            const auto& view = list[t];
            charge(ReflectionPass::fullDesc(view.width, view.height), 1);
            charge(ReflectionPass::pyramidDesc(view.width, view.height), 2);
            constexpr auto writable = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            charge(bufferDesc(detail::reflectionTiles(view.width, view.height), writable), 1);
            charge(bufferDesc(sizeof(D3D12_DISPATCH_ARGUMENTS), writable), 1);
        }
    }
    return bytes;
}

// A typeless depth image, which ambient occlusion reads, needs an explicit view format.
inline void depthStencilView(ID3D12Device& gpu, ID3D12Resource& depth, D3D12_CPU_DESCRIPTOR_HANDLE at) {
    const auto desc = depth.GetDesc();
    if (desc.Format != DXGI_FORMAT_R32_TYPELESS) {
        gpu.CreateDepthStencilView(&depth, nullptr, at);
        return;
    }
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format = DEPTH_FORMAT;
    view.ViewDimension = desc.SampleDesc.Count > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
    gpu.CreateDepthStencilView(&depth, &view, at);
}

// The descriptor table is left empty. Its layout belongs to the pipeline.
inline TargetView createTarget(Context& context, const RenderTarget& shape, UINT samples, bool reverse,
                               UINT descriptors, bool readableDepth = false) {
    TargetView result;
    result.shape = shape;
    auto& gpu = *context.gpu.Get();
    result.rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, TargetView::DEPTH);
    result.dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
    result.heap.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, descriptors);
    D3D12_RENDER_TARGET_VIEW_DESC encoded{};
    encoded.Format = OUTPUT_FORMAT;
    encoded.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    for (UINT i = 0; i < TargetView::DEPTH; ++i) {
        const bool display = i == TargetView::COLOR;
        // Match clearTarget and the scene pass clears. The resolve covers every display
        // pixel, so RenderTarget::clearHint has nothing to speed up here.
        D3D12_CLEAR_VALUE clear{};
        clear.Format = display ? OUTPUT_FORMAT : HDR_FORMAT;
        clear.Color[3] = display ? 1.f : 0.f;
        result.images[i] =
            context.create(targetDesc(shape, i, samples), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                           D3D12_HEAP_TYPE_DEFAULT, L"Pipeline target", &clear);
        gpu.CreateRenderTargetView(result.images[i].Get(), display ? &encoded : nullptr, result.rtvs.cpu(i));
    }
    D3D12_CLEAR_VALUE farthest{};
    farthest.Format = DEPTH_FORMAT;
    farthest.DepthStencil = {reverse ? 0.f : 1.f, 0};
    auto& z = result.images[TargetView::DEPTH];
    auto depthDesc = targetDesc(shape, TargetView::DEPTH, samples);
    if (readableDepth)
        depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
    z = context.create(depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Pipeline target depth",
                       &farthest);
    depthStencilView(gpu, *z.Get(), result.dsv.cpu(0));
    return result;
}

// A monitor shows black until its first view, and empty history can never be reused.
inline void clearTarget(List& list, const TargetView& view) {
    for (const UINT i : {TargetView::HISTORY0, TargetView::HISTORY1, TargetView::COLOR}) {
        auto& image = *view.images[i].Get();
        const float value[4]{0, 0, 0, i == TargetView::COLOR ? 1.f : 0.f};
        transition(list, image, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_RENDER_TARGET);
        list.ClearRenderTargetView(view.rtvs.cpu(i), value, 0, nullptr);
        transition(list, image, D3D12_RESOURCE_STATE_RENDER_TARGET,
                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
}

// Start a list that needs no frame constants. Waits only for this slot's previous use.
inline List& openCommands(Context& context, Slot& slot) {
    if (!slot.allocator) {
        slot.allocator = context.allocator();
        slot.list = context.commandList(*slot.allocator.Get());
    } else {
        context.wait(slot.serial);
        check(slot.allocator->Reset(), "Reset composition allocator");
        check(slot.list->Reset(slot.allocator.Get(), nullptr), "Reset composition commands");
    }
    return *slot.list.Get();
}
} // namespace engine::gpu::d3d12
