#pragma once
// Layered focus blur of the D3D12 Pipeline. Mirrors webgpu/focus.hpp. Exists only with
// Quality::focusBlur. Reads a view's finished linear picture and the depth in its resolved history,
// and blends the blurred layers over that picture. See shaders/focus.slang and docs/game-optics.md.

#include "../focus.hpp"
#include "pipeline.hpp"
#include <array>
#include <vector>

namespace engine::gpu::d3d12 {

class FocusPass {
  public:
    void create(Context& context, const std::filesystem::path& directory, UINT slots) {
        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, READS, 0, 0, 0};
        const D3D12_DESCRIPTOR_RANGE writes{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, WRITES, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, WORDS};
        const std::array params{constants, table(reads), table(writes)};
        const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        root = signature(*context.gpu.Get(), params, samplers);
        const auto compute = [&](const char* name) {
            const Shader code(directory / name);
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = code.code();
            return build(context, desc, "Create focus blur");
        };
        half = compute("focus-half.dxil");
        level = compute("focus-level.dxil");
        tiles = compute("focus-tiles.dxil");
        spread = compute("focus-spread.dxil");
        gather = compute("focus-gather.dxil");
        const Shader vs(directory / "output-vs.dxil"), ps(directory / "focus-ps.dxil");
        auto desc = graphics(root.Get(), vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = FORMAT;
        auto& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        draw = build(context, desc);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots * HISTORIES * PASSES * PER_PASS);
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // The images of a view and the descriptors for its picture and one of its two histories, before
    // recording. Replacing any of them drains the GPU.
    void prepare(Context& context, UINT slot, UINT turn, ID3D12Resource& picture, ID3D12Resource& depths, UINT width,
                 UINT height) {
        auto& v = views.at(slot);
        const bool resized = v.width != width || v.height != height;
        if (!resized && v.picture[turn].Get() == &picture && v.depths[turn].Get() == &depths)
            return;
        if (v.picture[turn] || (resized && v.width))
            context.drain();
        if (resized) {
            v = {};
            const auto sizes = detail::focusSizes(width, height);
            const auto image = [&](glm::uvec2 size, const wchar_t* label, DXGI_FORMAT format = FORMAT) {
                return context.create(imageDesc(size.x, size.y, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), READABLE,
                                      D3D12_HEAP_TYPE_DEFAULT, label);
            };
            for (UINT i = 0; i < detail::focusLevels; ++i)
                v.levels[i] = image(sizes.levels[i], L"Focus level");
            v.tiles = image(sizes.tiles, L"Focus tiles");
            v.spread = image(sizes.tiles, L"Focus reach");
            v.behind = image(sizes.layer, L"Focus behind");
            v.front = image(sizes.layer, L"Focus in front");
            v.shares = image(sizes.layer, L"Focus silhouettes", DXGI_FORMAT_R16G16B16A16_UINT);
            v.width = width;
            v.height = height;
        }
        // Held, so a freed image's address is never mistaken for its replacement.
        v.picture[turn] = &picture;
        v.depths[turn] = &depths;
        const auto pass = [&](UINT which, std::initializer_list<ID3D12Resource*> in, std::initializer_list<ID3D12Resource*> out) {
            // Every slot of both tables holds something, also where a program reads less.
            for (UINT k = 0; k < READS; ++k)
                context.gpu->CreateShaderResourceView(k < in.size() ? in.begin()[k] : in.begin()[0], nullptr,
                                                      heap.cpu(index(slot, turn, which, k)));
            for (UINT k = 0; k < WRITES; ++k)
                context.gpu->CreateUnorderedAccessView(k < out.size() ? out.begin()[k] : out.begin()[0], nullptr, nullptr,
                                                       heap.cpu(index(slot, turn, which, READS + k)));
        };
        pass(HALF, {&picture, &depths}, {v.levels[0].Get(), v.shares.Get()});
        for (UINT i = 1; i < detail::focusLevels; ++i)
            pass(LEVEL + i - 1, {v.levels[i - 1].Get()}, {v.levels[i].Get()});
        pass(TILES, {v.levels[0].Get()}, {v.tiles.Get()});
        pass(SPREAD, {v.tiles.Get()}, {v.spread.Get()});
        pass(GATHER, {v.levels[0].Get(), v.levels[1].Get(), v.levels[2].Get(), v.levels[3].Get(), v.spread.Get()},
             {v.behind.Get(), v.front.Get()});
        pass(DRAW, {v.behind.Get(), v.front.Get(), v.spread.Get(), &depths, v.shares.Get(), v.levels[0].Get()}, {v.levels[0].Get()});
    }
    // Only while no submitted list can read the slot's images.
    void release(UINT slot) { views.at(slot) = {}; }

    // The picture is a render target and the depths are readable by pixel shaders, and both are again
    // afterwards. Sets this pass's descriptor heap: the caller sets its own again.
    void record(List& list, UINT slot, UINT turn, const detail::FocusFrame& frame, D3D12_CPU_DESCRIPTOR_HANDLE target) {
        auto& v = views.at(slot);
        auto& picture = *v.picture[turn].Get();
        auto& depths = *v.depths[turn].Get();
        const auto sizes = detail::focusSizes(v.width, v.height);
        constexpr auto PIXEL = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        transition(list, picture, D3D12_RESOURCE_STATE_RENDER_TARGET, READABLE);
        transition(list, depths, PIXEL, READABLE);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRoot32BitConstants(0, WORDS, &frame, 0);
        const auto run = [&](UINT which, ID3D12PipelineState* program, glm::uvec2 size, std::initializer_list<ID3D12Resource*> out) {
            for (auto* image : out)
                transition(list, *image, READABLE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetPipelineState(program);
            list.SetComputeRootDescriptorTable(1, heap.gpu(index(slot, turn, which, 0)));
            list.SetComputeRootDescriptorTable(2, heap.gpu(index(slot, turn, which, READS)));
            list.Dispatch((size.x + 7) / 8, (size.y + 7) / 8, 1);
            for (auto* image : out)
                transition(list, *image, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, READABLE);
        };
        run(HALF, half.Get(), sizes.layer, {v.levels[0].Get(), v.shares.Get()});
        for (UINT i = 1; i < detail::focusLevels; ++i)
            run(LEVEL + i - 1, level.Get(), sizes.levels[i], {v.levels[i].Get()});
        run(TILES, tiles.Get(), sizes.tiles, {v.tiles.Get()});
        run(SPREAD, spread.Get(), sizes.tiles, {v.spread.Get()});
        run(GATHER, gather.Get(), sizes.layer, {v.behind.Get(), v.front.Get()});
        transition(list, picture, READABLE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list.SetGraphicsRootSignature(root.Get());
        list.SetGraphicsRoot32BitConstants(0, WORDS, &frame, 0);
        list.SetGraphicsRootDescriptorTable(1, heap.gpu(index(slot, turn, DRAW, 0)));
        list.SetGraphicsRootDescriptorTable(2, heap.gpu(index(slot, turn, DRAW, READS)));
        list.SetPipelineState(draw.Get());
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.OMSetRenderTargets(1, &target, FALSE, nullptr);
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, depths, READABLE, PIXEL);
    }

  private:
    static constexpr DXGI_FORMAT FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr UINT READS = 6, WRITES = 2, PER_PASS = READS + WRITES, HISTORIES = 2;
    static constexpr UINT WORDS = sizeof(detail::FocusFrame) / 4;
    enum Pass : UINT { HALF, LEVEL, TILES = LEVEL + detail::focusLevels - 1, SPREAD, GATHER, DRAW, PASSES };
    struct View {
        UINT width = 0, height = 0;
        std::array<Resource, detail::focusLevels> levels;
        Resource tiles, spread, behind, front, shares;
        std::array<Resource, HISTORIES> picture, depths;
    };
    [[nodiscard]] static UINT index(UINT slot, UINT turn, UINT pass, UINT k) {
        return ((slot * HISTORIES + turn) * PASSES + pass) * PER_PASS + k;
    }
    ComPtr<ID3D12RootSignature> root;
    Pipeline half, level, tiles, spread, gather, draw;
    Descriptors heap;
    std::vector<View> views;
};

} // namespace engine::gpu::d3d12
