#pragma once
// Opaque scene colour for transmissive materials (Quality::lobes) and for host shaders that look behind
// their surface. One copy shared by the window and every render target, grown to the largest view, with
// a box-filtered mip chain. Views are recorded in order on one queue, so they can share it.
// See shaders/lobes-mip.slang and shaders/behind.slang.
#include "context.hpp"
#include "display.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>

namespace engine::gpu::d3d12 {
struct SceneColour {
    static constexpr UINT VIEWS = 16;   // The whole chain, then one view per level (15 at most).
    static constexpr UINT TARGETS = 15; // One render target per level.
    static constexpr UINT SEEING = 3;   // Behind them for such a shader: the distance and the depth of two rasters.
    static constexpr auto DISTANCE = DXGI_FORMAT_R16G16_FLOAT;
    Resource image, distance; // How far the solid scene lies. See shaders/behind-depth.slang.
    UINT width = 0, height = 0, levels = 0;
    UINT srv = 0, rtv = 0; // First shader-visible and render target descriptor.
    Pipeline mip;
    struct Programs {
        Pipeline copy, pair, velocity, distance;
    };
    std::array<Programs, 2> programs; // For one and for four samples.
    bool seeing = false;              // Some shader looks behind its surface.
    [[nodiscard]] UINT depthSlot(UINT raster) const { return srv + VIEWS + 1 + raster; }

    static void barrier(List& list, ID3D12Resource& resource, D3D12_RESOURCE_STATES before,
                        D3D12_RESOURCE_STATES after, UINT subresource) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {&resource, subresource, before, after};
        list.ResourceBarrier(1, &b);
    }
    // Both passes use the mesh signature: inputs in the material table, the source limit in the
    // per-draw root constant and the clear colour in the frame constants.
    void create(Context& context, ID3D12RootSignature* mesh, const std::filesystem::path& dir, UINT samples,
                bool reflections) {
        auto& made = programs[samples > 1 ? 1 : 0];
        const Shader vs(dir / "lobes-mip-vs.dxil"), ps(dir / "lobes-mip-ps.dxil");
        const Shader first(dir / (samples > 1 ? "lobes-copy-ms-ps.dxil" : "lobes-copy-ps.dxil"));
        auto desc = graphics(mesh, vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = HDR_FORMAT;
        mip = build(context, desc);
        desc.PS = first.code();
        made.copy = build(context, desc);
        if (seeing) {
            const Shader solid(dir / (samples > 1 ? "behind-depth-ms-ps.dxil" : "behind-depth-ps.dxil"));
            auto measured = desc;
            measured.PS = solid.code();
            measured.RTVFormats[0] = DISTANCE;
            made.distance = build(context, measured);
        }
        if (reflections) {
            const Shader motion(dir / (samples > 1 ? "lobes-motion-ms-ps.dxil" : "lobes-motion-ps.dxil"));
            desc.PS = motion.code();
            made.velocity = build(context, desc);
            const Shader both(dir / (samples > 1 ? "lobes-pair-ms-ps.dxil" : "lobes-pair-ps.dxil"));
            desc.PS = both.code();
            desc.NumRenderTargets = 2;
            desc.RTVFormats[1] = HDR_FORMAT;
            made.pair = build(context, desc);
        }
        if (!image)
            allocate(context, 1, 1);
    }
    [[nodiscard]] bool fits(UINT w, UINT h) const { return w <= width && h <= height; }
    // Drain the queue before replacing a live image.
    void allocate(Context& context, UINT w, UINT h) {
        width = std::max(w, width);
        height = std::max(h, height);
        levels = std::min<UINT>(std::bit_width(std::max(width, height)), TARGETS);
        const auto desc = imageDesc(width, height, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                    static_cast<UINT16>(levels));
        image = context.create(desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                               L"Transmission scene colour");
        if (seeing)
            distance = context.create(imageDesc(width, height, DISTANCE, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                                      D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                                      L"Distance of the solid scene");
    }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 total = 0;
        for (UINT i = 0; i < levels; ++i)
            total += UINT64(std::max(1u, width >> i)) * std::max(1u, height >> i) * 8;
        return seeing ? total + UINT64(width) * height * 4 : total;
    }
    void views(Context& context, const Descriptors& table) const {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = HDR_FORMAT;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = levels;
        context.gpu->CreateShaderResourceView(image.Get(), &view, table.cpu(srv));
        view.Texture2D.MipLevels = 1;
        for (UINT i = 0; i < levels; ++i) {
            view.Texture2D.MostDetailedMip = i;
            context.gpu->CreateShaderResourceView(image.Get(), &view, table.cpu(srv + 1 + i));
        }
        if (seeing)
            context.gpu->CreateShaderResourceView(distance.Get(), nullptr, table.cpu(srv + VIEWS));
    }
    // The depth that a raster of the window, or a render target, draws with.
    void depthView(Context& context, const Descriptors& table, ID3D12Resource* depth, UINT raster) const {
        if (!seeing || !depth)
            return;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_FLOAT;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (depth->GetDesc().SampleDesc.Count > 1) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
        }
        context.gpu->CreateShaderResourceView(depth, &view, table.cpu(depthSlot(raster)));
    }
    void targets(Context& context, const Descriptors& rtvs) const {
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format = HDR_FORMAT;
        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        for (UINT i = 0; i < levels; ++i) {
            view.Texture2D.MipSlice = i;
            context.gpu->CreateRenderTargetView(image.Get(), &view, rtvs.cpu(rtv + i));
        }
        if (seeing)
            context.gpu->CreateRenderTargetView(distance.Get(), nullptr, rtvs.cpu(rtv + TARGETS));
    }
    // How far the solid scene lies, from the depth that `input` shows. The caller binds its targets, viewport
    // and pipeline again.
    void measure(List& list, ID3D12Resource& depth, D3D12_GPU_DESCRIPTOR_HANDLE input, UINT samples, UINT w, UINT h,
                 const Descriptors& rtvs, UINT materialRoot) const {
        constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto DRAW = D3D12_RESOURCE_STATE_RENDER_TARGET;
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, READ);
        transition(list, *distance.Get(), READ, DRAW);
        const auto target = rtvs.cpu(rtv + TARGETS);
        list.OMSetRenderTargets(1, &target, FALSE, nullptr);
        viewport(list, w, h);
        list.SetPipelineState(programs[samples > 1 ? 1 : 0].distance.Get());
        list.SetGraphicsRootDescriptorTable(materialRoot, input);
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, *distance.Get(), DRAW, READ);
        transition(list, depth, READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }
    // Copy the view's colour over the clear (averaging 4x samples), then build its levels.
    // `inputs` is the shader-visible pair of HDR and motion views. Both targets return to
    // RENDER_TARGET. The caller binds its targets, viewport and pipeline again.
    void record(List& list, ID3D12Resource& hdr, ID3D12Resource& motion, D3D12_GPU_DESCRIPTOR_HANDLE inputs, UINT samples,
                UINT w, UINT h, const Descriptors& table, const Descriptors& rtvs, UINT materialRoot, UINT drawRoot,
                ID3D12Resource* travel, D3D12_CPU_DESCRIPTOR_HANDLE destination) const {
        constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto DRAW = D3D12_RESOURCE_STATE_RENDER_TARGET;
        const auto& made = programs[samples > 1 ? 1 : 0];
        transition(list, hdr, DRAW, READ);
        transition(list, motion, DRAW, READ);
        // The shared colour copy can be larger than this view. In that case
        // draw the motion copy separately to keep target dimensions equal.
        const bool shared = travel && width == w && height == h;
        if (travel) {
            transition(list, *travel, READ, DRAW);
            if (!shared) {
                list.OMSetRenderTargets(1, &destination, FALSE, nullptr);
                viewport(list, w, h);
                list.SetPipelineState(made.velocity.Get());
                list.SetGraphicsRootDescriptorTable(materialRoot, inputs);
                list.DrawInstanced(3, 1, 0, 0);
            }
        }
        UINT sw = w, sh = h;
        for (UINT i = 0; i < levels; ++i) {
            const UINT dw = i ? std::min((sw + 1) / 2, std::max(1u, width >> i)) : w;
            const UINT dh = i ? std::min((sh + 1) / 2, std::max(1u, height >> i)) : h;
            barrier(list, *image.Get(), READ, DRAW, i);
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{rtvs.cpu(rtv + i), destination};
            list.OMSetRenderTargets(!i && shared ? 2 : 1, targets, FALSE, nullptr);
            viewport(list, dw, dh);
            list.SetPipelineState(i ? mip.Get() : shared ? made.pair.Get() : made.copy.Get());
            list.SetGraphicsRootDescriptorTable(materialRoot, i ? table.gpu(srv + i) : inputs);
            list.SetGraphicsRoot32BitConstant(drawRoot, (sw - 1) | ((sh - 1) << 16), 0);
            list.DrawInstanced(3, 1, 0, 0);
            barrier(list, *image.Get(), DRAW, READ, i);
            if (i) {
                sw = dw;
                sh = dh;
            }
        }
        if (travel)
            transition(list, *travel, DRAW, READ);
        transition(list, hdr, READ, DRAW);
        transition(list, motion, READ, DRAW);
    }
};
} // namespace engine::gpu::d3d12
