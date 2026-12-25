#pragma once
// Debug shapes of the D3D12 Pipeline. Exists only with Quality::debugDraw. One instanced draw over the finished
// picture. See shaders/debug-draw.slang and docs/debug-draw.md.

#include "../debug-draw.hpp"
#include "../transport.hpp"
#include "display.hpp"
#include "overlay.hpp"
#include "pipeline.hpp"
#include <array>
#include <cstring>
#include <filesystem>

namespace engine::gpu::d3d12 {

class DebugPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets);

    void create(Context& context, const std::filesystem::path& directory) {
        folder = directory;
        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
                                table(reads)};
        root = signature(*context.gpu.Get(), params, {});
        show = program(context, OUTPUT_FORMAT);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    void enableHdr(Context& context) {
        if (!showHdr)
            showHdr = program(context, HDR_FORMAT);
    }

    // scene is the resolved history of this frame, readable by pixel programs. output is a render target.
    // Each view draws once while its frame is in flight.
    void draw(Context& context, List& list, UINT view, UINT flight, const detail::DebugWork& work, ID3D12Resource& scene,
              D3D12_CPU_DESCRIPTOR_HANDLE output, float hdrScale) {
        const UINT slot = view * FRAME_COUNT + flight;
        auto& ring = rings[slot];
        ring.reset();
        auto frame = work.frame;
        frame.size.z = hdrScale;
        const auto constants = ring.allocate(context, sizeof(frame));
        std::memcpy(constants.cpu, &frame, sizeof(frame));
        const auto bytes = work.records.size() * sizeof(render::DebugRecord);
        const auto records = ring.allocate(context, bytes);
        std::memcpy(records.cpu, work.records.data(), bytes);
        D3D12_SHADER_RESOURCE_VIEW_DESC read{};
        read.Format = HDR_FORMAT;
        read.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        read.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(&scene, &read, heap.cpu(slot));

        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(root.Get());
        list.SetPipelineState(hdrScale > 0 ? showHdr.Get() : show.Get());
        list.SetGraphicsRootConstantBufferView(0, constants.gpu);
        list.SetGraphicsRootShaderResourceView(1, records.gpu);
        list.SetGraphicsRootDescriptorTable(2, heap.gpu(slot));
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        viewport(list, UINT(frame.size.x), UINT(frame.size.y));
        list.OMSetRenderTargets(1, &output, FALSE, nullptr);
        list.DrawInstanced(6, UINT(work.records.size()), 0, 0);
    }

  private:
    Pipeline program(Context& context, DXGI_FORMAT format) const {
        const Shader vs(folder / "debug-draw-vs.dxil"), ps(folder / "debug-draw-ps.dxil");
        auto desc = graphics(root.Get(), vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = format;
        auto& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        return build(context, desc);
    }

    std::filesystem::path folder;
    ComPtr<ID3D12RootSignature> root;
    Pipeline show, showHdr;
    Descriptors heap;
    std::array<UploadRing, SLOTS * FRAME_COUNT> rings;
};

} // namespace engine::gpu::d3d12
