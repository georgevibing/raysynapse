#pragma once
// D3D12 attachments and commands for the shared scattering schedule.
#include "../output.hpp"
#include "../scatter.hpp"
#include "context.hpp"
#include "display.hpp"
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
    static constexpr UINT LEVELS = detail::scatterMaxLevels, VIEWS = 5 + 2 * (LEVELS - 1);
    UINT srv = 0;

    // The steps use the mesh signature: these views in the material table, ScatterFrame as the frame.
    void create(Context& context, ID3D12RootSignature* mesh, const std::filesystem::path& dir, UINT samples) {
        count = samples;
        const std::string suffix = samples > 1 ? "4-ps.dxil" : "-ps.dxil";
        const Shader vs(dir / "scatter-vs.dxil");
        for (UINT step = 0; step < steps.size(); ++step) {
            const auto program = passes::scatter::programs[step];
            const Shader ps(dir / (program.name + (program.perSample ? suffix : std::string("-ps.dxil"))));
            auto desc = graphics(mesh, vs, ps.code(), true, true);
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = HDR_FORMAT;
            if (program.additive) {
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
    [[nodiscard]] bool ready() const { return steps.back() != nullptr; }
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
        const auto image = [&](UINT index) {
            auto* resource = v.images[index].Get();
            const auto desc = resource->GetDesc();
            return passes::scatter::Image{reinterpret_cast<std::uintptr_t>(resource), {UINT(desc.Width), desc.Height},
                                          desc.SampleDesc.Count, desc.MipLevels};
        };
        v.storage = {image(LIT), image(COLOUR), {image(LIGHT), image(BLURRED)}};
        slots.at(slot) = std::move(v);
    }
    void release(UINT slot) { slots.at(slot) = {}; }
    // Also call it when the view's motion image or its heap is replaced.
    void views(Context& context, UINT slot, ID3D12Resource& motion, const Descriptors& table) {
        auto& v = slots.at(slot);
        if (!v.images[LIT])
            return;
        v.motion = reinterpret_cast<std::uintptr_t>(&motion);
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
    void record(List& list, UINT slot, UINT flight, passes::scatter::Camera camera,
                D3D12_CPU_DESCRIPTOR_HANDLE picture, ID3D12Resource& motion,
                D3D12_CPU_DESCRIPTOR_HANDLE motionTarget, D3D12_CPU_DESCRIPTOR_HANDLE depth,
                std::span<const glm::vec3> profiles, const glm::mat4& viewProjection, glm::uvec2 area,
                const Descriptors& table, UINT frameRoot, UINT materialRoot, Draw&& draw) {
        auto& v = slots.at(slot);
        const passes::scatter::Schedule schedule(camera, v.storage, {v.width, v.height}, area, count);
        if (flight >= FRAME_COUNT || v.motion != camera.motion || v.motion != reinterpret_cast<std::uintptr_t>(&motion))
            throw std::invalid_argument("Invalid scattering flight or stale motion descriptor");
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
        schedule.record([&](passes::scatter::Step step) {
            const auto image = step.axis ? BLURRED : LIGHT;
            const bool combine = step.kernel == passes::scatter::Kernel::along;
            const auto out = combine ? picture : target(slot, image, step.level);
            if (!combine) {
                level(list, *v.images[image].Get(), READ, DRAWING, step.level);
                list.ClearRenderTargetView(out, none, 0, nullptr);
            }
            // A reduction reads only the preceding mip in the fourth table entry.
            if (step.kernel == passes::scatter::Kernel::halve)
                list.SetGraphicsRootDescriptorTable(materialRoot, table.gpu(source(image, step.level - 1) - 3));
            else if (step.kernel != passes::scatter::Kernel::gather)
                list.SetGraphicsRootDescriptorTable(materialRoot, table.gpu(srv));
            if (step.kernel != passes::scatter::Kernel::gather)
                viewport(list, step.viewport.x, step.viewport.y);
            list.OMSetRenderTargets(1, &out, FALSE, nullptr);
            list.SetPipelineState(steps[unsigned(step.kernel)].Get());
            list.DrawInstanced(3, 1, 0, 0);
            if (!combine)
                level(list, *v.images[image].Get(), DRAWING, READ, step.level);
        });
        transition(list, motion, READ, DRAWING);
    }

  private:
    static constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto DRAWING = D3D12_RESOURCE_STATE_RENDER_TARGET;
    static void level(List& list, ID3D12Resource& image, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after, UINT at) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {&image, at, before, after};
        list.ResourceBarrier(1, &barrier);
    }
    static constexpr UINT64 STRIDE = 2304;
    static_assert(STRIDE >= sizeof(detail::ScatterFrame) && STRIDE % 256 == 0);
    enum : UINT { LIT, COLOUR, LIGHT, BLURRED, IMAGES };
    static constexpr UINT TARGETS = 2 + 2 * LEVELS;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE target(UINT slot, UINT image, UINT level = 0) const {
        return rtvs.cpu(slot * TARGETS + (image <= COLOUR ? image : 2 + (image - LIGHT) * LEVELS + level));
    }
    [[nodiscard]] UINT source(UINT image, UINT level) const { return srv + 5 + (image - LIGHT) * (LEVELS - 1) + level; }
    struct View {
        std::array<Resource, IMAGES> images;
        passes::scatter::Storage storage{};
        std::uint64_t motion = 0;
        UINT width = 0, height = 0;
        detail::ScatterFrame frame{};
    };
    UINT count = 1;
    std::array<Pipeline, passes::scatter::programs.size()> steps;
    std::array<View, SLOTS> slots;
    Descriptors rtvs;
    Resource frames;
};
} // namespace engine::gpu::d3d12
