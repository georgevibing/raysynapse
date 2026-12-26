#pragma once
// Volumetric fog of the D3D12 Pipeline. Each view slot keeps two froxel buffers, this frame's
// lit medium and the last one, so a render target never reprojects the window's fog. This
// frame's raw samples and the integrated volume the scene reads, an AirVolume, are shared and
// rebuilt for every view. Everything here exists only with Quality::fogTile. See docs/fog.md.

#include "../fog.hpp"
#include "../hud.hpp"
#include "pipeline.hpp"
#include <array>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace engine::gpu::d3d12 {

class FogPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets);

    void create(Context& context, const std::filesystem::path& directory, bool pages, ID3D12RootSignature& mesh,
                UINT samples, unsigned pixels, unsigned depth) {
        tile = pixels;
        slices = depth;
        const D3D12_DESCRIPTOR_RANGE atlas{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 3, 1, 0};
        const D3D12_DESCRIPTOR_RANGE sunMap{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 4, 0, 0};
        auto lights = descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0);
        lights.Descriptor.RegisterSpace = 1;
        auto table = descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2);
        table.Descriptor.RegisterSpace = 1;
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 1),
                                lights,
                                table,
                                d3d12::table(atlas),
                                d3d12::table(sunMap),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 6),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 7),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 8),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 2)};
        auto compare = sampler(1, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        compare.ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        const std::array samplers{
            sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP), compare,
            sampler(2, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        root = signature(*context.gpu.Get(), params, samplers);
        const Shader injectCs(directory / (pages ? "fog-pages-inject.dxil" : "fog-inject.dxil")),
            temporalCs(directory / "fog-temporal.dxil"), integrateCs(directory / "fog-integrate.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = injectCs.code();
        inject = build(context, compute, "Create fog lighting");
        compute.CS = temporalCs.code();
        temporal = build(context, compute, "Create fog history");
        compute.CS = integrateCs.code();
        integrate = build(context, compute, "Create fog integration");
        // The background: a triangle on the far plane, drawn where the depth was never written.
        const Shader vs(directory / "fog-sky-vs.dxil"), ps(directory / "fog-sky-ps.dxil");
        auto desc = graphics(&mesh, vs, ps.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& over = desc.BlendState.RenderTarget[0]; // Over a sky picture.
        over.BlendEnable = TRUE;
        over.SrcBlend = over.SrcBlendAlpha = D3D12_BLEND_ONE;
        over.DestBlend = over.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        over.BlendOp = over.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
        desc.SampleDesc.Count = samples;
        desc.RasterizerState.MultisampleEnable = samples > 1;
        sky = build(context, desc);
        views.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    struct Inputs {
        D3D12_GPU_VIRTUAL_ADDRESS frame = 0, lights = 0, pageTable = 0;
        D3D12_GPU_DESCRIPTOR_HANDLE sunMap{}, pageAtlas{};
        std::vector<ID3D12Resource*> textures; // In the pixel-read state. Readable by compute meanwhile.
        const void* owner = nullptr;           // The command slot. Its upload is reused after it waited.
        glm::vec3 ambient{0};
        float gain = 1;
        bool cut = false;
        GpuAddress volume = 0;            // Open for unordered writes, with room for froxelBytes and the parts behind them.
        std::uint32_t parts = 0;          // Bits of those, AirTable::bits.
        ID3D12Resource* around = nullptr; // Gives the ambient light in 12 bytes, unless null. A copy source.
        UINT64 aroundAt = 0;
        detail::WeatherAirFrame weather{}; // Joins the fog where its last value is above zero.
    };

    // Of the froxels in the volume of a view, without the header.
    [[nodiscard]] UINT64 froxelBytes(glm::uvec2 size) const { return detail::fogVolumeBytes(detail::fogGrid(size.x, size.y, tile, slices)); }

    // The disabled draw records no compute work.
    // Invalidate only this view, keeping in-flight allocations alive.
    void disable(UINT slot) { views.at(slot).memory.valid = false; }

    // Before the scene pass, with the view's descriptor heap bound.
    void record(Context& context, List& list, UINT slot, const Fog& fog, const render::Perspective& camera, glm::uvec2 size,
                const Inputs& in) {
        auto& view = views.at(slot);
        const auto grid = detail::fogGrid(size.x, size.y, tile, slices);
        const auto bytes = detail::fogVolumeBytes(grid);
        const auto basis = detail::fogBasis(camera);
        view.cut = detail::fogCut(view.memory, in.cut, size, basis, fog, in.gain);
        if (view.cut)
            view.frames = 0; // The frame after a cut draws what a new view would.
        if (view.grid != grid && view.scatter[0]) {
            context.drain(); // A submitted frame may still read the old froxels.
            view.scatter = {};
            view.stored = false;
        }
        // History is made on the first frame that can keep it for the next: a view drawn once,
        // or cut every frame, never holds it.
        if (!view.cut && !view.scatter[0]) {
            for (auto& buffer : view.scatter)
                buffer = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Fog froxels",
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            view.grid = grid;
            view.stored = false;
        }
        const bool keeping = view.scatter[0] != nullptr;
        if (!raw || raw->GetDesc().Width < bytes) {
            if (raw)
                context.drain();
            raw = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Fog samples",
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        const bool history = !view.cut && view.stored;
        auto constants = detail::fogFrame(fog, grid, tile, size, camera, history ? &view.memory.basis : nullptr,
                                                in.ambient, history ? in.gain / view.memory.gain : 1.f, view.frames, in.parts);
        constants.weather = in.weather;
        auto& upload = uploads[in.owner];
        if (!upload)
            upload = context.buffer(sizeof(constants), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                    L"Fog constants");
        {
            const Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), &constants, sizeof(constants));
        }
        auto from = upload->GetGPUVirtualAddress();
        if (in.around) { // Only the graphics card knows this light.
            if (!own)
                own = context.buffer(sizeof(constants), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Fog constants under a sky");
            transition(list, *own.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list.CopyBufferRegion(own.Get(), 0, upload.Get(), 0, sizeof(constants));
            list.CopyBufferRegion(own.Get(), offsetof(detail::FogFrame, ambient), in.around, in.aroundAt, 12);
            transition(list, *own.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            from = own->GetGPUVirtualAddress();
        }
        constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        ID3D12Resource* current = keeping ? view.scatter[view.parity].Get() : nullptr;
        ID3D12Resource* previous = keeping ? view.scatter[1 - view.parity].Get() : nullptr;
        for (auto* texture : in.textures)
            transition(list, *texture, pixel, pixel | compute);
        transition(list, *raw.Get(), D3D12_RESOURCE_STATE_COMMON, uav);
        if (keeping) {
            transition(list, *previous, D3D12_RESOURCE_STATE_COMMON, compute);
            transition(list, *current, D3D12_RESOURCE_STATE_COMMON, uav);
        }
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(0, in.frame);
        list.SetComputeRootConstantBufferView(1, from);
        list.SetComputeRootShaderResourceView(2, in.lights);
        if (in.pageTable) {
            list.SetComputeRootShaderResourceView(3, in.pageTable);
            list.SetComputeRootDescriptorTable(4, in.pageAtlas);
        }
        list.SetComputeRootDescriptorTable(5, in.sunMap);
        list.SetComputeRootUnorderedAccessView(7, raw->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(11, in.volume); // For the shadow of clouds.
        list.SetPipelineState(inject.Get());
        list.Dispatch((grid.x + 7) / 8, (grid.y + 7) / 8, grid.z);
        transition(list, *raw.Get(), uav, compute);
        ID3D12Resource* lit = raw.Get();
        if (keeping) { // Without history buffers the samples go straight to the integration.
            list.SetComputeRootShaderResourceView(6, previous->GetGPUVirtualAddress());
            list.SetComputeRootShaderResourceView(8, raw->GetGPUVirtualAddress());
            list.SetComputeRootUnorderedAccessView(9, current->GetGPUVirtualAddress());
            list.SetPipelineState(temporal.Get());
            list.Dispatch((grid.x + 7) / 8, (grid.y + 7) / 8, grid.z);
            transition(list, *current, uav, compute);
            lit = current;
        }
        list.SetComputeRootShaderResourceView(10, lit->GetGPUVirtualAddress());
        list.SetPipelineState(integrate.Get());
        list.Dispatch((grid.x + 7) / 8, (grid.y + 7) / 8, 1);
        for (auto* texture : in.textures)
            transition(list, *texture, pixel | compute, pixel);
        if (keeping)
            view.parity = 1 - view.parity;
        view.stored = keeping;
        view.memory = {true, size, basis, fog, in.gain};
        ++view.frames;
    }

    // After the opaque draws, with the mesh root signature and the volume bound.
    void background(List& list, UINT constant, bool reversed) const {
        list.SetPipelineState(sky.Get());
        list.SetGraphicsRoot32BitConstant(constant, reversed, 0);
        list.DrawInstanced(3, 1, 0, 0);
    }

    // Only while no submitted list can read the view's buffers.
    void release(UINT slot) { views.at(slot) = {}; }
    // Why the latest frame of a view started its fog again: detail::FogCut bits, zero if it kept history.
    [[nodiscard]] unsigned lastCut(UINT slot) const { return views.at(slot).cut; }
    // Bytes held for one view's history, and the shared volume.
    [[nodiscard]] UINT64 historyBytes(UINT slot) const {
        const auto& view = views.at(slot);
        return view.scatter[0] ? 2 * view.scatter[0]->GetDesc().Width : 0;
    }
    // Bytes shared by every view: the samples of this frame.
    [[nodiscard]] UINT64 volumeBytes() const { return raw ? raw->GetDesc().Width : 0; }

  private:
    struct View {
        std::array<Resource, 2> scatter;
        glm::uvec3 grid{0}; // Of the history buffers.
        detail::FogMemory memory;
        std::uint64_t frames = 0;
        unsigned parity = 0, cut = 0;
        bool stored = false; // The last frame wrote its result to the history buffers.
    };
    ComPtr<ID3D12RootSignature> root;
    Pipeline inject, temporal, integrate, sky;
    std::vector<View> views;
    Resource raw, own;
    std::unordered_map<const void*, Resource> uploads;
    unsigned tile = 0, slices = 0;
};

} // namespace engine::gpu::d3d12
