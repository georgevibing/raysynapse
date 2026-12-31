#pragma once
// Live fire and smoke of the D3D12 Pipeline. The plan of the frame is ../volume.hpp, the gas and its light are
// ../passes/smoke.hpp, and volume-draw.slang puts them over the scene here. Everything here exists only with
// Quality::volumes. See docs/volumes.md.

#include "../hud.hpp"
#include "../passes/smoke.hpp"
#include "effects.hpp"
#include "pipeline.hpp"
#include <array>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

class VolumePass {
  public:
    static constexpr UINT VIEWS = 1 + UINT(maxTargets);
    static constexpr DXGI_FORMAT BEND = DXGI_FORMAT_R16G16_FLOAT;

    passes::volume::SmokePass<EffectContext> gas;

    // `air`: the prefix of the programs that stand in the air of the open sky or of weather, or nothing.
    void create(Context& context, EffectContext& effects, const std::filesystem::path& directory, const std::string& air, bool pages, UINT sceneSamples, unsigned count) {
        samples = sceneSamples, shared = &effects;
        gas.create(effects, VIEWS, count, air, pages);
        const auto range = [](D3D12_DESCRIPTOR_RANGE_TYPE type, UINT number, UINT first, UINT offset, UINT space = 0) {
            return D3D12_DESCRIPTOR_RANGE{type, number, first, space, offset};
        };
        constexpr auto srv = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        const auto tables = [](std::span<const D3D12_DESCRIPTOR_RANGE> ranges) {
            D3D12_ROOT_PARAMETER p{};
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable = {UINT(ranges.size()), ranges.data()};
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            return p;
        };
        const auto root = [](D3D12_ROOT_PARAMETER_TYPE type, UINT slot, UINT space = 0) {
            auto p = descriptor(type, slot);
            p.Descriptor.RegisterSpace = space;
            return p;
        };
        constexpr auto CBV = D3D12_ROOT_PARAMETER_TYPE_CBV, SRV = D3D12_ROOT_PARAMETER_TYPE_SRV;
        const auto smooth = [](UINT slot) { return sampler(slot, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP); };
        auto& gpu = *context.gpu.Get();
        {
            const std::array first{range(srv, 1, 10, 0)};
            const std::array rest{range(srv, 4, 11, 0)};
            const std::array params{root(CBV, 0), root(CBV, 1), root(SRV, 8, 1), tables(first), tables(rest), root(SRV, 15)};
            drawRoot = signature(gpu, params, std::array{smooth(3)});
        }
        const std::string four = samples == 4 ? "4" : "";
        const Shader vs(directory / "volume-vs.dxil");
        const Shader sparkVs(directory / "volume-spark-vs.dxil");
        const auto screen = [&](const std::string& name, std::initializer_list<DXGI_FORMAT> formats, UINT count, auto&& blend, bool spark = false) {
            const bool flies = spark || name == "march";
            const Shader ps(directory / ((flies ? air : "") + "volume-" + name + ".dxil"));
            auto desc = graphics(drawRoot.Get(), spark ? sparkVs : vs, ps.code(), true, true);
            desc.NumRenderTargets = UINT(formats.size());
            for (UINT i = 0; i < 8; ++i)
                desc.RTVFormats[i] = i < formats.size() ? formats.begin()[i] : DXGI_FORMAT_UNKNOWN;
            desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
            desc.DepthStencilState.DepthEnable = FALSE;
            desc.SampleDesc.Count = count;
            desc.RasterizerState.MultisampleEnable = count > 1;
            blend(desc.BlendState);
            return build(context, desc);
        };
        const auto plain = [](D3D12_BLEND_DESC&) {};
        layerState = screen("layer" + four, {DXGI_FORMAT_R32_FLOAT}, 1, plain);
        sceneState = screen("scene" + four, {HDR_FORMAT}, 1, plain);
        marchState = screen("march", {HDR_FORMAT, BEND}, 1, [](D3D12_BLEND_DESC& b) {
            b.IndependentBlendEnable = TRUE;
            auto& over = b.RenderTarget[0]; // Light and transparency of what lies in front.
            over.BlendEnable = TRUE;
            over.SrcBlend = D3D12_BLEND_ONE;
            over.DestBlend = D3D12_BLEND_SRC_ALPHA;
            over.SrcBlendAlpha = D3D12_BLEND_ZERO;
            over.DestBlendAlpha = D3D12_BLEND_SRC_ALPHA;
            over.BlendOp = over.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            over.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            auto& sum = b.RenderTarget[1];
            sum = over;
            sum.DestBlend = sum.SrcBlendAlpha = sum.DestBlendAlpha = D3D12_BLEND_ONE;
        });
        const auto cover = [](D3D12_BLEND_DESC& b) {
            auto& over = b.RenderTarget[0];
            over.BlendEnable = TRUE;
            over.SrcBlend = over.SrcBlendAlpha = D3D12_BLEND_ONE;
            over.DestBlend = over.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            over.BlendOp = over.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            over.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        };
        joinState = screen("join" + four, {HDR_FORMAT}, samples, cover);
        sparkState = screen("spark-ps" + four, {HDR_FORMAT}, samples, cover, true);
        perView = OWN + DRAWN * count;
        heap.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SHARED + VIEWS * FRAME_COUNT * perView);
        targets.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4);
        noFog = context.buffer(64, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"No fog");
        const Mapping mapped(*noFog.Get());
        std::memset(mapped.data(), 0, 64);
    }
    [[nodiscard]] bool ready() const { return gas.ready(); }
    [[nodiscard]] std::uint64_t bytes() const {
        return gas.bytes() + std::uint64_t(layerSize.x) * layerSize.y * 16 + std::uint64_t(copySize.x) * copySize.y * 8;
    }

    // A frame never reached the graphics card.
    void lost() { waiting.clear(); }
    void release(UINT view) { gas.release(view); }

    struct Inputs {
        GpuAddress frame = 0; // The constants of the view.
        UINT view = 0, flight = 0;
    };

    struct Scene {
        ID3D12Resource* colour = nullptr; // A render target now. Left so.
        ID3D12Resource* depth = nullptr;  // Written now. Left so.
        D3D12_CPU_DESCRIPTOR_HANDLE target{};
        GpuAddress fog = 0;               // Zero without volumetric fog.
        glm::uvec2 size{0};               // Scene pixels.
    };
    passes::volume::Targets attachments(const Scene& scene) const {
        const auto id = [](ID3D12Resource* resource) { return reinterpret_cast<std::uintptr_t>(resource); };
        return {id(scene.colour), id(scene.depth), id(images[0].Get()), id(images[1].Get()), id(images[2].Get()),
                id(images[3].Get()), scene.size, layerSize, copySize};
    }
    // Before the first draw() of a view.
    void open(Context& context, const detail::VolumeFrame& frame, const Inputs& in, const Scene& scene) {
        const auto layer = passes::volume::layerSize(scene.size, frame.layerScale);
        const auto copy = frame.needsSceneCopy() ? scene.size : glm::uvec2(0);
        if (layer.x > layerSize.x || layer.y > layerSize.y || copy.x > copySize.x || copy.y > copySize.y)
            resize(context, glm::max(layer, layerSize), glm::max(copy, copySize));
        composition.open(frame, attachments(scene), [&](unsigned slot) { return gas.now(slot); });
        const UINT first = viewBase(in);
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples != 4)
            z.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(scene.depth, &z, heap.cpu(first));
        context.gpu->CreateShaderResourceView(scene.colour, nullptr, heap.cpu(first + 1));
        for (const auto& job : frame.jobs)
            if (UINT at = first + OWN + DRAWN * job.slot; job.visible)
                for (const auto* each : {&gas.gas(job.slot, passes::volume::latest(job, gas.now(job.slot))), &gas.flow(job.slot), &gas.lit(job.slot, 0), &gas.lit(job.slot, 1)})
                    context.gpu->CreateShaderResourceView(each->resource.Get(), nullptr, heap.cpu(at++));
    }
    // Opaque background readers can write depth between two groups of smoke.
    void depthChanged() noexcept { composition.depthChanged(); }

    // Puts jobs [begin, end) of the frame over the scene. The caller binds its own state again afterwards.
    void draw(List& list, std::size_t begin, std::size_t end, const Inputs& in, const Scene& scene) {
        const UINT first = viewBase(in);
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto target = D3D12_RESOURCE_STATE_RENDER_TARGET;
        const auto view = [&](glm::uvec2 size) {
            const D3D12_VIEWPORT port{0, 0, float(size.x), float(size.y), 0, 1};
            list.RSSetViewports(1, &port);
        };
        const auto fill = [&](const detail::VolumeRect& r) {
            const D3D12_RECT rect{r.low.x, r.low.y, r.high.x, r.high.y};
            list.RSSetScissorRects(1, &rect);
            list.DrawInstanced(3, 1, 0, 0);
        };
        const auto layer = composition.extent();
        const auto constants = [&](unsigned slot) {
            const auto from = gas.viewOf(*shared, slot);
            list.SetGraphicsRootConstantBufferView(1, from.resource->GetGPUVirtualAddress() + from.offset);
        };
        const auto start = [&](bool refresh) {
            ID3D12DescriptorHeap* heaps[] = {heap.get()};
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootSignature(drawRoot.Get());
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list.SetGraphicsRootConstantBufferView(0, in.frame);
            list.SetGraphicsRootShaderResourceView(2, scene.fog ? scene.fog : noFog->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(4, heap.gpu(0));
            barrier(scene.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, pixel);
            if (refresh)
                barrier(images[0].Get(), pixel, target);
            barrier(images[1].Get(), pixel, target);
            barrier(images[2].Get(), pixel, target);
            flush(list);
        };
        const auto depth = [&](const passes::volume::Group& group, auto rects) {
            constants(group.plumes[group.first].slot);
            view(layer);
            const auto rtv = targets.cpu(0);
            list.OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            list.SetPipelineState(layerState.Get());
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first));
            for (const auto& r : rects)
                fill(r);
            barrier(images[0].Get(), target, pixel);
            flush(list);
        };
        const auto march = [&](const passes::volume::Group& group) {
            std::array<D3D12_RECT, maxVolumes> clears;
            UINT count = 0;
            for (const auto& r : group.here) {
                const auto o = r.over(group.scale);
                clears[count++] = {o.low.x, o.low.y, o.high.x, o.high.y};
            }
            const auto lit = targets.cpu(1);
            constexpr float nothing[4]{0, 0, 0, 1}, still[4]{};
            list.ClearRenderTargetView(lit, nothing, count, clears.data());
            list.ClearRenderTargetView(targets.cpu(2), still, count, clears.data());
            view(layer);
            list.OMSetRenderTargets(2, &lit, TRUE, nullptr);
            list.SetPipelineState(marchState.Get());
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(0)); // The layer's depth.
            group.march([&](unsigned, const auto& job, const auto& rect) {
                constants(job.slot);
                list.SetGraphicsRootDescriptorTable(4, heap.gpu(first + OWN + DRAWN * job.slot));
                fill(rect);
            });
            barrier(images[1].Get(), target, pixel);
            barrier(images[2].Get(), target, pixel);
        };
        const auto copy = [&](auto rects) {
            barrier(scene.colour, target, pixel);
            barrier(images[3].Get(), pixel, target);
            flush(list);
            view(scene.size);
            const auto copy = targets.cpu(3);
            list.OMSetRenderTargets(1, &copy, FALSE, nullptr);
            list.SetPipelineState(sceneState.Get());
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first + 1));
            for (const auto& r : rects)
                fill(r);
            barrier(scene.colour, pixel, target);
            barrier(images[3].Get(), target, pixel);
        };
        const auto join = [&](const passes::volume::Group& group) {
            flush(list);
            view(scene.size);
            list.OMSetRenderTargets(1, &scene.target, FALSE, nullptr);
            list.SetPipelineState(joinState.Get());
            constants(group.plumes[group.speaker].slot);
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first));
            list.SetGraphicsRootDescriptorTable(4, heap.gpu(group.haze ? WITH_COPY : 0));
            for (const auto& r : group.here)
                fill(r);
            if (group.streaks.jobs) {
                const D3D12_RECT whole{0, 0, LONG(scene.size.x), LONG(scene.size.y)};
                list.RSSetScissorRects(1, &whole);
                list.SetPipelineState(sparkState.Get());
                group.sparks([&](unsigned, unsigned slot, unsigned count) {
                    constants(slot);
                    list.SetGraphicsRootShaderResourceView(5, gas.sparks(slot).resource->GetGPUVirtualAddress());
                    list.DrawInstanced(6, count, 0, 0);
                });
            }
            barrier(scene.depth, pixel, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            flush(list);
        };
        composition.record(begin, end, attachments(scene), depth, march, copy, join, start);
    }

  private:
    // Two join tables: adding haze for the first time never changes a descriptor that a submitted frame may read. Then each view
    // has the depth and the colour of the scene and what the march reads of every volume.
    static constexpr UINT WITH_COPY = 4, SHARED = 8, OWN = 2, DRAWN = 4;
    [[nodiscard]] UINT viewBase(const Inputs& in) const { return SHARED + (in.view * FRAME_COUNT + in.flight) * perView; }

    void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        waiting.push_back(b);
    }
    void flush(List& list) {
        if (!waiting.empty())
            list.ResourceBarrier(UINT(waiting.size()), waiting.data());
        waiting.clear();
    }

    void resize(Context& context, glm::uvec2 layer, glm::uvec2 scene) {
        const bool layers = layer != layerSize, copy = scene != copySize;
        if ((layers && images[0]) || (copy && images[3]))
            context.drain();
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr std::array formats{DXGI_FORMAT_R32_FLOAT, HDR_FORMAT, BEND, HDR_FORMAT};
        // Release outgrown images before allocating their replacements. Zero extents retry a failed growth.
        if (layers) {
            for (UINT i = 0; i < 3; ++i)
                images[i].Reset();
            layerSize = glm::uvec2(0);
        }
        if (copy) {
            images[3].Reset();
            copySize = glm::uvec2(0);
        }
        auto next = images;
        for (UINT i = 0; i < 4; ++i) {
            if (!(i == 3 ? copy : layers))
                continue;
            const auto size = i == 3 ? scene : layer;
            const D3D12_CLEAR_VALUE clear{formats[i], {{0, 0, 0, i == 1 ? 1.f : 0.f}}};
            next[i] = context.create(imageDesc(size.x, size.y, formats[i], D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), pixel,
                                     D3D12_HEAP_TYPE_DEFAULT, i == 3 ? L"Heat haze scene" : L"Layer of smoke", &clear);
        }
        auto& gpu = *context.gpu.Get();
        if (layers) {
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Format = HDR_FORMAT;
            none.Texture2D.MipLevels = 1;
            gpu.CreateShaderResourceView(nullptr, &none, heap.cpu(3));
            for (UINT i = 0; i < 3; ++i) {
                gpu.CreateShaderResourceView(next[i].Get(), nullptr, heap.cpu(i));
                gpu.CreateShaderResourceView(next[i].Get(), nullptr, heap.cpu(WITH_COPY + i));
                gpu.CreateRenderTargetView(next[i].Get(), nullptr, targets.cpu(i));
            }
        }
        if (copy) {
            gpu.CreateShaderResourceView(next[3].Get(), nullptr, heap.cpu(WITH_COPY + 3));
            gpu.CreateRenderTargetView(next[3].Get(), nullptr, targets.cpu(3));
        }
        images = std::move(next);
        layerSize = layer;
        copySize = scene;
    }

    EffectContext* shared = nullptr;
    ComPtr<ID3D12RootSignature> drawRoot;
    Pipeline layerState, marchState, sceneState, joinState, sparkState;
    Descriptors heap, targets;
    passes::volume::Composition composition;
    std::array<Resource, 4> images; // Depth, light and bend of the layer, and the scene behind it.
    Resource noFog;
    glm::uvec2 layerSize{0}, copySize{0};
    std::vector<D3D12_RESOURCE_BARRIER> waiting;
    UINT samples = 1, perView = 0;
};

} // namespace engine::gpu::d3d12
