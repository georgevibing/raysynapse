#pragma once

// Offscreen views for the photometric raster Pipeline. Each target owns its
// HDR, motion, depth, history, descriptor table and flight slots. The scene
// geometry, shaders, light map and environment stay shared.

#include "overlay.hpp"
#include "reflections.hpp"
#include "slot.hpp"
#include "view-image.hpp"
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

constexpr UINT64 minimumHistory(UINT64 w, UINT64 h) {
    constexpr UINT64 alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    return 2 * ((w * h * 8 + alignment - 1) / alignment) * alignment;
}

// Shared over raster profile switches (which always cut history), never
// over simultaneous targets. The write index follows the colour history.
struct TemporalPair {
    std::array<Resource, 2> data;
    UINT64 bytes = 0;
    UINT64 allocationBytes = 0; // Committed size, cached when the pair is made.
    // An ordinary target can stay single-sampled for its entire life. Keep
    // its place in the set's budget without reporting any resident buffers.
    struct Plan {
        UINT64 perBuffer = 0, charge = 0;
    } plan;
};

struct TargetView {
    // The first five entries are also RTV slots.
    using Picture = passes::view::Picture;
    enum Image : UINT { HDR = Picture::light, MOTION = Picture::motion, HISTORY0 = Picture::history, HISTORY1, COLOR = Picture::shown, DEPTH = Picture::depth, IMAGES = Picture::count };
    static_assert(MOTION == HDR + 1 && DEPTH == IMAGES - 1);
    struct Flight {
        Slot slot;
        Resource shadows; // Transforms of the pages. Created on first use with a page pool.
    };
    RenderTarget shape;
    UINT64 imageBytes = 0; // Charge against the set limit, including any planned detail.
    UINT64 stockColorBytes = 0; // The resident HISTORY0/1 subset of imageBytes.
    TemporalPair temporal;
    std::array<Resource, IMAGES> images;
    float farthest = 1; // What a clear writes into the depth.
    ReflectionView reflection; // Quality::screenReflections.
    Descriptors rtvs, dsv, heap;
    // Separate from the window path, so several views in one frame do not wait on each other.
    std::array<Flight, FRAME_COUNT> flights;
    unsigned write = 0;
    size_t cursor = 0;

    [[nodiscard]] UINT64 residentBytes() const noexcept { return imageBytes - temporal.plan.charge; }

    // The first temporal request follows a cut (including a sampling change).
    // Publish only a complete pair. A refusal keeps stock sampling until the
    // next target set or profile change, both of which also cut history.
    template <class Make> bool prepareDetail(UINT64 available, Make&& make) {
        if (temporal.plan.perBuffer) {
            // The adapter budget can change after configuration. Keep the
            // original tier if it fits, then try the output-only history.
            const auto pixels = UINT64(shape.width) * shape.height;
            const auto bytes = available >= temporal.plan.charge ? temporal.plan.perBuffer
                             : available >= minimumHistory(shape.width, shape.height) ? pixels * 8 : 0;
            auto pair = bytes ? make(bytes) : TemporalPair{};
            imageBytes = residentBytes() + pair.allocationBytes;
            temporal = std::move(pair);
        }
        return temporal.bytes != 0;
    }
};

struct TargetSet {
    std::array<Slot, FRAME_COUNT> slots; // Window composition only.
    std::vector<TargetView> targets;
    std::vector<uint8_t> drawn;
    size_t cursor = 0;
    // Set while commands are recorded. It stays set if recording or submission throws.
    bool failed = false;

    [[nodiscard]] UINT64 pendingHistory() const noexcept {
        UINT64 bytes = 0;
        for (const auto& target : targets)
            bytes += target.temporal.plan.charge;
        return bytes;
    }
};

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

// The descriptor table is left empty. Its layout belongs to the pipeline. The images are not zeroed, so submit clearTarget()
// before any other use of them.
inline TargetView createTarget(Context& context, const RenderTarget& shape, UINT samples, bool reverse,
                               UINT descriptors, bool readableDepth = false) {
    TargetView result;
    result.shape = shape;
    result.farthest = emptyDepth(reverse);
    auto& gpu = *context.gpu.Get();
    result.rtvs.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, TargetView::DEPTH);
    result.dsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
    result.heap.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, descriptors);
    D3D12_RENDER_TARGET_VIEW_DESC encoded{};
    encoded.Format = OUTPUT_FORMAT;
    encoded.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    const auto list = passes::view::pictures({shape.width, shape.height}, samples);
    // The clear values match clearTarget and the scene pass. The resolve covers every display
    // pixel, so RenderTarget::clearHint has nothing to speed up here.
    for (UINT i = 0; i < TargetView::IMAGES; ++i) {
        result.images[i] = drawnImage(context, list[i], {.reverse = reverse, .readableDepth = readableDepth, .holds = NewMemory::unknown});
        if (i != TargetView::DEPTH)
            gpu.CreateRenderTargetView(result.images[i].Get(), i == TargetView::COLOR ? &encoded : nullptr, result.rtvs.cpu(i));
    }
    depthStencilView(gpu, *result.images[TargetView::DEPTH].Get(), result.dsv.cpu(0));
    result.stockColorBytes = 2 * CardSizes(gpu).of(list[TargetView::HISTORY0]);
    return result;
}

// Fills every image of a new target and of its mirrored camera. A view that is skipped or draws only a part of an image then
// never shows what the memory held before. A monitor shows black until its first view, and empty history can never be reused.
inline void clearTarget(List& list, const TargetView& view) {
    for (UINT i = 0; i < TargetView::DEPTH; ++i) {
        auto& image = *view.images[i].Get();
        const float value[4]{0, 0, 0, i == TargetView::COLOR ? 1.f : 0.f};
        transition(list, image, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_RENDER_TARGET);
        list.ClearRenderTargetView(view.rtvs.cpu(i), value, 0, nullptr);
        transition(list, image, D3D12_RESOURCE_STATE_RENDER_TARGET,
                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    list.ClearDepthStencilView(view.dsv.cpu(0), D3D12_CLEAR_FLAG_DEPTH, view.farthest, 0, 0, nullptr);
    view.reflection.clearMirror(list);
}

// Start a list that needs no frame constants. Waits only for this slot's previous use.
inline List& openCommands(Context& context, Slot& slot) {
    if (!slot.list) {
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
