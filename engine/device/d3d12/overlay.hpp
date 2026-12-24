#pragma once

// HUD composition shared by the forward Device and the HDR Pipeline. Header
// only. The pass is created lazily by the first request that needs it.

#include "display.hpp"
#include "pipeline.hpp"
#include "../hud.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

// Persistently mapped upload chunks for one frame slot. Reset only after that
// slot's fence completed. Chunks are kept for later frames.
class UploadRing {
  public:
    struct Range {
        std::byte* cpu;
        GpuAddress gpu;
        ID3D12Resource* buffer;
        UINT64 offset;
    };
    void reset() noexcept {
        current = 0;
        used = 0;
    }
    Range allocate(Context& context, UINT64 bytes) {
        bytes = (bytes + 255) & ~UINT64(255);
        while (current < chunks.size() && chunks[current].size - used < bytes) {
            ++current;
            used = 0;
        }
        if (current == chunks.size()) {
            Chunk next;
            next.size = std::max<UINT64>(std::bit_ceil(bytes), UINT64(1) << 20);
            next.buffer = context.buffer(next.size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Display uploads");
            const D3D12_RANGE none{};
            void* data = nullptr;
            check(next.buffer->Map(0, &none, &data), "Map display uploads");
            next.data = static_cast<std::byte*>(data);
            chunks.push_back(std::move(next));
            used = 0;
        }
        auto& chunk = chunks[current];
        const auto offset = used;
        used += bytes;
        return {chunk.data + offset, chunk.buffer->GetGPUVirtualAddress() + offset, chunk.buffer.Get(), offset};
    }

  private:
    struct Chunk {
        Resource buffer;
        std::byte* data = nullptr;
        UINT64 size = 0;
    };
    std::vector<Chunk> chunks;
    size_t current = 0;
    UINT64 used = 0;
};

// R8G8B8A8 view of a typeless render target with alpha forced to one.
inline D3D12_SHADER_RESOURCE_VIEW_DESC feedView(bool srgb) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping =
        D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    view.Texture2D.MipLevels = 1;
    return view;
}

// Heap layout: [null][one SRV per scene texture][maxTargets feed SRVs][glyph sheet].
// Descriptors change only at creation, in setFeed after the caller drained, and for a
// glyph sheet of another size, which drains first.
class HudPass {
  public:
    [[nodiscard]] bool ready() const { return state != nullptr; }
    [[nodiscard]] std::span<const uint8_t> modes() const { return sourceModes; }
    [[nodiscard]] std::span<const render::Format> formats() const { return sourceFormats; }

    void create(Context& context, const std::filesystem::path& directory,
                std::span<const Resource> textures) {
        constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
        if (textures.size() > limit - 2 - maxTargets)
            throw std::invalid_argument("Too many scene textures for the HUD table");
        const Shader vs(directory / "hud-vs.dxil"), ps(directory / "hud-ps.dxil");
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, 4};
        const D3D12_DESCRIPTOR_RANGE image{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
        const std::array params{constants, descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0), table(image)};
        const std::array samplers{
            sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        auto nextRoot = signature(*context.gpu.Get(), params, samplers);
        auto nextState = build(context, describe(nextRoot.Get(), vs, ps, OUTPUT_FORMAT));
        shaders = directory;

        const auto count = static_cast<UINT>(textures.size());
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 + count + UINT(maxTargets));
        nullView(context, 0);
        sourceModes.assign(count, detail::hudUnsupported);
        sourceFormats.assign(count, render::Format::rgba8);
        for (UINT i = 0; i < count; ++i)
            source(context, textures, i);
        textureCount = count;
        for (UINT i = 0; i <= maxTargets; ++i)
            nullView(context, 1 + count + i);
        root = std::move(nextRoot);
        state = std::move(nextState);
        context.diagnostics();
    }

    // Reserve the scRGB variant for an HDR window. Built once, on first use.
    void enableHdr(Context& context) {
        if (hdrState)
            return;
        const Shader vs(shaders / "hud-vs.dxil"), ps(shaders / "hud-ps.dxil");
        hdrState = build(context, describe(root.Get(), vs, ps, HDR_FORMAT));
    }

    // Scene images replaced by an edit. Images added after creation have no HUD slot.
    void refresh(Context& context, std::span<const Resource> textures, std::span<const uint32_t> ids) {
        if (std::ranges::none_of(ids, [&](uint32_t id) { return id < textureCount; }))
            return;
        if (std::exchange(sourced, false))
            context.drain(); // A frame in flight may still read one of these slots.
        for (const auto id : ids)
            if (id < textureCount)
                source(context, textures, id);
    }

    // Only while no submitted list can read the slot.
    void setFeed(Context& context, UINT index, ID3D12Resource* color) {
        if (index >= maxTargets)
            throw std::out_of_range("Feed slot");
        if (!color) {
            nullView(context, 1 + textureCount + index);
            return;
        }
        const auto view = feedView(false);
        context.gpu->CreateShaderResourceView(color, &view, heap.cpu(1 + textureCount + index));
    }

    void source(Context& context, std::span<const Resource> textures, UINT i) {
        const auto info = textures[i]->GetDesc();
        sourceModes[i] = detail::hudUnsupported;
        sourceFormats[i] = info.Format == DXGI_FORMAT_R8G8B8A8_UNORM        ? render::Format::rgba8
                           : info.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? render::Format::srgb8
                           : info.Format == DXGI_FORMAT_R16G16B16A16_FLOAT  ? render::Format::rgba16f
                           : info.Format == DXGI_FORMAT_BC7_UNORM           ? render::Format::bc7
                           : info.Format == DXGI_FORMAT_BC7_UNORM_SRGB      ? render::Format::bc7srgb
                                                                            : render::Format::rgba16f;
        if (info.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && info.DepthOrArraySize == 1)
            sourceModes[i] = detail::hudMode(sourceFormats[i]);
        if (sourceModes[i] != detail::hudUnsupported)
            context.gpu->CreateShaderResourceView(textures[i].Get(), nullptr, heap.cpu(1 + i));
        else
            nullView(context, 1 + i);
    }

    // The output must be in the render target state. Validate quads first. A positive
    // hdrScale draws into an scRGB window, with that value per unit of display white.
    void draw(Context& context, List& list, UploadRing& ring, D3D12_CPU_DESCRIPTOR_HANDLE output, UINT width,
              UINT height, std::span<const HudQuad> quads,
              const std::shared_ptr<const render::GlyphSheet>& sheet, float hdrScale = 0) {
        if (quads.empty())
            return;
        if (sheet)
            copyGlyphs(context, list, ring, sheet);
        const auto upload = ring.allocate(context, quads.size_bytes());
        detail::encodeHud(quads, reinterpret_cast<HudQuad*>(upload.cpu), sourceModes);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(root.Get());
        if (hdrScale > 0 && !hdrState)
            throw std::logic_error("Enable the HDR HUD before drawing it");
        list.SetPipelineState(hdrScale > 0 ? hdrState.Get() : state.Get());
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        viewport(list, width, height);
        list.OMSetRenderTargets(1, &output, FALSE, nullptr);
        const float inverse[2]{1.f / float(width), 1.f / float(height)};
        list.SetGraphicsRoot32BitConstants(0, 2, inverse, 0);
        // Zero keeps the SDR encoding. The HDR scale is passed as its float bits.
        UINT scale = 0;
        if (hdrScale > 0)
            std::memcpy(&scale, &hdrScale, sizeof(scale));
        list.SetGraphicsRoot32BitConstant(0, scale, 3);
        list.SetGraphicsRootShaderResourceView(1, upload.gpu);
        Hud::forEachBatch(quads, [&](size_t first, size_t count, uint32_t key) {
            UINT slot = 0;
            if (key == HudQuad::glyphs)
                slot = 1 + textureCount + UINT(maxTargets);
            else if (key != HudQuad::none) {
                slot = (key & HudQuad::feed) ? 1 + textureCount + (key & ~HudQuad::feed) : 1 + key;
                sourced = sourced || !(key & HudQuad::feed);
            }
            list.SetGraphicsRootDescriptorTable(2, heap.gpu(slot));
            list.SetGraphicsRoot32BitConstant(0, static_cast<UINT>(first), 2);
            list.DrawInstanced(6, static_cast<UINT>(count), 0, 0);
        });
    }

  private:
    ComPtr<ID3D12RootSignature> root;
    Pipeline state, hdrState;
    std::filesystem::path shaders;

    static D3D12_GRAPHICS_PIPELINE_STATE_DESC describe(ID3D12RootSignature* signature, const Shader& vs,
                                                       const Shader& ps, DXGI_FORMAT format) {
        auto desc = graphics(signature, vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = format;
        auto& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE; // The shader multiplies by alpha.
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        return desc;
    }
    Descriptors heap;
    std::vector<uint8_t> sourceModes;
    std::vector<render::Format> sourceFormats;
    UINT textureCount = 0;
    bool sourced = false; // A quad showed a scene image since the last refresh.
    Resource glyphs;
    detail::GlyphUploads uploads;

    void copyGlyphs(Context& context, List& list, UploadRing& ring,
                    const std::shared_ptr<const render::GlyphSheet>& sheet) {
        if (!glyphs || uploads.resized(*sheet)) {
            if (glyphs)
                context.drain(); // Frames in flight still read the old image and descriptor.
            glyphs = context.create(imageDesc(sheet->size, sheet->size, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE),
                                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                                    L"Glyph sheet", nullptr);
            context.gpu->CreateShaderResourceView(glyphs.Get(), nullptr, heap.cpu(1 + textureCount + UINT(maxTargets)));
        }
        const auto rows = uploads.take(sheet);
        if (!rows.count)
            return;
        const UINT64 bytes = UINT64(sheet->size) * rows.count; // The size is a multiple of the 256-byte pitch.
        constexpr UINT64 align = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        const auto stage = ring.allocate(context, bytes + align);
        const UINT64 skip = (align - stage.offset % align) % align;
        std::memcpy(stage.cpu + skip, rows.pixels, size_t(bytes));
        D3D12_TEXTURE_COPY_LOCATION from{}, to{};
        from.pResource = stage.buffer;
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint = {stage.offset + skip,
                                {DXGI_FORMAT_R8_UNORM, sheet->size, rows.count, 1, sheet->size}};
        to.pResource = glyphs.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        transition(list, *glyphs.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        list.CopyTextureRegion(&to, 0, rows.first, 0, &from, nullptr);
        transition(list, *glyphs.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void nullView(Context& context, UINT slot) const {
        const auto view = feedView(false);
        context.gpu->CreateShaderResourceView(nullptr, &view, heap.cpu(slot));
    }
};
} // namespace engine::gpu::d3d12
