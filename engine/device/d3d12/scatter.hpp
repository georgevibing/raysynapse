#pragma once
// The blur of light under scattering surfaces (Quality::scatterBlur) of the D3D12 Pipeline. Mirrors
// webgpu/scatter.hpp. See shaders/scatter.slang.
#include "../output.hpp"
#include "../scatter.hpp"
#include "context.hpp"
#include "display.hpp"
#include "lobes.hpp"
#include "pipeline.hpp"
#include <array>
#include <filesystem>

namespace engine::gpu::d3d12 {
class ScatterPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    static constexpr DXGI_FORMAT PIGMENT = DXGI_FORMAT_R8G8B8A8_UNORM;
    // What a view's heap holds from `srv` on: light, colour and motion of each sample, both blurs, then
    // each level of the two that has a smaller one.
    static constexpr UINT LEVELS = 7, VIEWS = 5 + 2 * (LEVELS - 1);
    UINT srv = 0;

    // The steps use the mesh signature: these views in the material table, ScatterFrame as the frame.
    void create(Context& context, ID3D12RootSignature* mesh, const std::filesystem::path& dir, UINT samples) {
        count = samples;
        const std::string suffix = samples > 1 ? "4-ps.dxil" : "-ps.dxil";
        const Shader vs(dir / "scatter-vs.dxil");
        constexpr std::array names{"scatter-gather", "scatter-across", "scatter-along", "scatter-halve"};
        for (UINT step = 0; step < names.size(); ++step) {
            const Shader ps(dir / (names[step] + (step == HALVE ? std::string("-ps.dxil") : suffix)));
            auto desc = graphics(mesh, vs, ps.code(), true, true);
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = HDR_FORMAT;
            if (step == ALONG) {
                auto& target = desc.BlendState.RenderTarget[0];
                target.BlendEnable = TRUE;
                target.SrcBlend = target.DestBlend = D3D12_BLEND_ONE;
                target.BlendOp = target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                target.SrcBlendAlpha = D3D12_BLEND_ZERO;
                target.DestBlendAlpha = D3D12_BLEND_ONE;
                desc.SampleDesc.Count = samples;
                desc.RasterizerState.MultisampleEnable = samples > 1;
            }
            steps[step] = build(context, desc);
        }
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, SLOTS * TARGETS);
        frames = context.buffer(UINT64(SLOTS) * FRAME_COUNT * STRIDE, D3D12_RESOURCE_STATE_GENERIC_READ,
                                D3D12_HEAP_TYPE_UPLOAD, L"Scatter frames");
    }
    [[nodiscard]] bool ready() const { return steps[HALVE] != nullptr; }
    [[nodiscard]] bool fits(UINT slot, UINT width, UINT height) const {
        const auto& v = slots.at(slot);
        return v.images[LIT] && v.width == width && v.height == height;
    }
    [[nodiscard]] UINT64 bytes(UINT slot) const {
        const auto& v = slots.at(slot);
        return v.images[LIT] ? detail::scatterBytes(v.width, v.height, count) : 0;
    }
    // Drain the queue before replacing live images. The caller then writes views() to the view's heaps.
    // A failure leaves the slot empty, so the next frame tries again.
    void allocate(Context& context, UINT slot, UINT width, UINT height) {
        release(slot);
        View v;
        v.width = width;
        v.height = height;
        for (UINT i = 0; i < IMAGES; ++i) {
            const glm::uvec2 view(width, height);
            const bool copies = i > COLOUR;
            const UINT levels = copies ? detail::scatterLevels(view) : 1;
            auto desc = imageDesc(copies ? detail::scatterPadded(width, view) : width,
                                  copies ? detail::scatterPadded(height, view) : height, i == COLOUR ? PIGMENT : HDR_FORMAT,
                                  D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, UINT16(levels));
            desc.SampleDesc.Count = i <= COLOUR ? count : 1;
            const D3D12_CLEAR_VALUE clear{.Format = desc.Format};
            v.images[i] = context.create(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Scattered light", &clear);
            D3D12_RENDER_TARGET_VIEW_DESC one{.Format = desc.Format,
                                              .ViewDimension = desc.SampleDesc.Count > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS
                                                                                         : D3D12_RTV_DIMENSION_TEXTURE2D};
            for (UINT level = 0; level < levels; ++level) {
                if (levels > 1)
                    one.Texture2D.MipSlice = level;
                context.gpu->CreateRenderTargetView(v.images[i].Get(), &one, target(slot, i, level));
            }
        }
        slots.at(slot) = std::move(v);
    }
    void release(UINT slot) { slots.at(slot) = {}; }
    // Also call it when the view's motion image or its heap is replaced.
    void views(Context& context, UINT slot, ID3D12Resource& motion, const Descriptors& table) const {
        const auto& v = slots.at(slot);
        if (!v.images[LIT])
            return;
        const std::array order{v.images[LIT].Get(), v.images[COLOUR].Get(), &motion, v.images[LIGHT].Get(),
                               v.images[BLURRED].Get()};
        for (UINT i = 0; i < order.size(); ++i)
            context.gpu->CreateShaderResourceView(order[i], nullptr, table.cpu(srv + i));
        D3D12_SHADER_RESOURCE_VIEW_DESC one{.Format = HDR_FORMAT, .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D,
                                            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
        one.Texture2D.MipLevels = 1;
        for (const UINT image : {LIGHT, BLURRED})
            for (UINT level = 0; level + 1 < detail::scatterLevels({v.width, v.height}); ++level) {
                one.Texture2D.MostDetailedMip = level;
                context.gpu->CreateShaderResourceView(v.images[image].Get(), &one, table.cpu(source(image, level)));
            }
    }

    // Draws the surfaces with their light apart, then adds what the blur changes to the picture. `picture`
    // and `motion` are render targets before and after. The caller binds its targets, viewport and frame again.
    template <class Draw>
    void record(List& list, UINT slot, UINT flight, D3D12_CPU_DESCRIPTOR_HANDLE picture, ID3D12Resource& motion,
                D3D12_CPU_DESCRIPTOR_HANDLE motionTarget, D3D12_CPU_DESCRIPTOR_HANDLE depth,
                std::span<const glm::vec3> profiles, const glm::mat4& viewProjection, glm::uvec2 area,
                const Descriptors& table, UINT frameRoot, UINT materialRoot, Draw&& draw) {
        auto& v = slots.at(slot);
        v.frame.profiles(profiles);
        v.frame.view(viewProjection, area, {v.width, v.height});
        const UINT64 at = (UINT64(slot) * FRAME_COUNT + flight) * STRIDE;
        {
            const Mapping mapped(*frames.Get());
            std::memcpy(mapped.data() + at, &v.frame, sizeof(v.frame));
        }
        constexpr float none[4]{};
        for (const UINT image : {LIT, COLOUR}) {
            transition(list, *v.images[image].Get(), READ, DRAWING);
            list.ClearRenderTargetView(target(slot, image), none, 0, nullptr);
        }
        const std::array all{picture, motionTarget, target(slot, LIT), target(slot, COLOUR)};
        list.OMSetRenderTargets(UINT(all.size()), all.data(), FALSE, &depth);
        viewport(list, area.x, area.y);
        draw();
        for (const UINT image : {LIT, COLOUR})
            transition(list, *v.images[image].Get(), DRAWING, READ);
        transition(list, motion, DRAWING, READ);
        list.SetGraphicsRootConstantBufferView(frameRoot, frames->GetGPUVirtualAddress() + at);
        list.SetGraphicsRootDescriptorTable(materialRoot, table.gpu(srv));
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const auto fill = [&](UINT step, UINT image, UINT level) {
            const auto out = target(slot, image, level);
            SceneColour::barrier(list, *v.images[image].Get(), READ, DRAWING, level);
            list.ClearRenderTargetView(out, none, 0, nullptr);
            list.OMSetRenderTargets(1, &out, FALSE, nullptr);
            list.SetPipelineState(steps[step].Get());
            list.DrawInstanced(3, 1, 0, 0);
            SceneColour::barrier(list, *v.images[image].Get(), DRAWING, READ, level);
        };
        for (UINT step = 0; step < 2; ++step) {
            const UINT image = step ? BLURRED : LIGHT;
            fill(step, image, 0);
            for (UINT level = 1; level < detail::scatterLevels({v.width, v.height}); ++level) {
                // It reads one image, the fourth of the table.
                list.SetGraphicsRootDescriptorTable(materialRoot, table.gpu(source(image, level - 1) - 3));
                viewport(list, detail::scatterSide(area.x, level), detail::scatterSide(area.y, level));
                fill(HALVE, image, level);
            }
            list.SetGraphicsRootDescriptorTable(materialRoot, table.gpu(srv));
            viewport(list, area.x, area.y);
        }
        list.OMSetRenderTargets(1, &picture, FALSE, nullptr);
        list.SetPipelineState(steps[ALONG].Get());
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, motion, READ, DRAWING);
    }

  private:
    static constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto DRAWING = D3D12_RESOURCE_STATE_RENDER_TARGET;
    static constexpr UINT64 STRIDE = 2304;
    static_assert(STRIDE >= sizeof(detail::ScatterFrame) && STRIDE % 256 == 0);
    enum : UINT { LIT, COLOUR, LIGHT, BLURRED, IMAGES };
    enum : UINT { GATHER, ACROSS, ALONG, HALVE, STEPS };
    static constexpr UINT TARGETS = 2 + 2 * LEVELS;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE target(UINT slot, UINT image, UINT level = 0) const {
        return rtvs.cpu(slot * TARGETS + (image <= COLOUR ? image : 2 + (image - LIGHT) * LEVELS + level));
    }
    [[nodiscard]] UINT source(UINT image, UINT level) const { return srv + 5 + (image - LIGHT) * (LEVELS - 1) + level; }
    struct View {
        std::array<Resource, IMAGES> images;
        UINT width = 0, height = 0;
        detail::ScatterFrame frame{};
    };
    UINT count = 1;
    std::array<Pipeline, STEPS> steps;
    std::array<View, SLOTS> slots;
    Descriptors rtvs;
    Resource frames;
};
} // namespace engine::gpu::d3d12
