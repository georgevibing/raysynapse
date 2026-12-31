#pragma once
// Rain, snow and shelter of the D3D12 Pipeline. Mirrors webgpu/weather.hpp and exists only with Quality::weather.
// See shaders/weather-rain.slang, detail::DropFrame and docs/rain-and-snow.md.

#include "../shelter.hpp"
#include "../passes/weather.hpp"
#include "air.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

class WeatherPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets);

    void create(Context& context, const std::filesystem::path& directory, bool pages, ID3D12RootSignature& mesh, UINT samples) {
        auto& gpu = *context.gpu.Get();
        paged = pages;
        const auto spaced = [](D3D12_ROOT_PARAMETER_TYPE type, UINT slot) {
            auto out = descriptor(type, slot);
            out.Descriptor.RegisterSpace = 1;
            return out;
        };
        constexpr auto SRV = D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UAV = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        const D3D12_DESCRIPTOR_RANGE above{SRV, 1, 3, 0, 0}, normals{SRV, 1, 4, 0, 0}, atlas{SRV, 1, 3, 1, 0}, scene{SRV, 1, 10, 0, 0}, shells{UAV, 1, 0, 0, 0},
            seen{SRV, 2, 10, 0, 0}; // The scene, then the light of the shells.
        auto compare = sampler(1, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        compare.ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP), compare,
                                  sampler(2, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        // In the order of Root.
        for (const bool picture : {false, true}) {
            const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2),
                                    spaced(D3D12_ROOT_PARAMETER_TYPE_SRV, 0), spaced(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 8), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 9),
                                    picture ? table(shells) : descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0), table(above), table(normals), table(atlas), table(scene)};
            roots[picture] = signature(gpu, params, samplers);
        }
        const auto compute = [&](const char* name, bool picture = false) {
            const Shader code(directory / (std::string("weather-") + name + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = roots[picture].Get();
            desc.CS = code.code();
            return build(context, desc, "Create rain and snow");
        };
        runs.pack = compute("shelter");
        runs.squares = compute("squares");
        runs.mask = compute("mask");
        runs.shade = compute("shade");
        runs.behind = compute("behind");
        runs.drops = compute(pages ? "drops-pages" : "drops");
        runs.veil = compute(pages ? "veil-pages" : "veil", true);

        const std::array sees{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 9), table(seen)};
        const std::array smooth{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        shown = signature(gpu, sees, smooth);
        const auto over = [&](const char* vertex, const char* pixel) {
            const Shader vs(directory / vertex), ps(directory / pixel);
            auto desc = graphics(shown.Get(), vs, ps.code(), true, true);
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = HDR_FORMAT;
            auto& blend = desc.BlendState.RenderTarget[0];
            blend.BlendEnable = TRUE;
            blend.SrcBlend = blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            return build(context, desc);
        };
        paint = over("weather-drops-vs.dxil", "weather-drops-ps.dxil");
        veil = over("weather-veil-vs.dxil", "weather-veil-ps.dxil");
        // The weather in front of the sky, where nothing wrote depth. The fog has the same pass for what its froxels hold.
        const Shader skyVs(directory / "weather-sky-vs.dxil"), skyPs(directory / "weather-sky-ps.dxil");
        auto desc = graphics(&mesh, skyVs, skyPs.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& dims = desc.BlendState.RenderTarget[0];
        dims.BlendEnable = TRUE;
        dims.SrcBlend = dims.SrcBlendAlpha = D3D12_BLEND_ONE;
        dims.DestBlend = dims.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        dims.BlendOp = dims.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
        desc.SampleDesc.Count = samples;
        desc.RasterizerState.MultisampleEnable = samples > 1;
        sky = build(context, desc);

        const auto& noise = detail::groundTile();
        const UINT64 size = 4 * noise.size();
        tile = context.buffer(size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Heights of the ground");
        {
            const Mapping mapped(*tile.Get());
            std::memcpy(mapped.data(), noise.data(), size);
        }
        bytes = size;
        views.clear();
        views.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return paint != nullptr; }
    [[nodiscard]] UINT64 memory() const { return bytes; }

    // Draws the map of what keeps rain away when the plan of a view asks for it. `draws(list, constants)` draws what is
    // in it with the programs of the shadow pages. Returns true when it did. The caller then binds its own descriptor
    // heap and everything the scene programs read again. `owner`: the command slot.
    template <class Draws>
    bool shelter(Context& context, List& list, UINT slot, const detail::ShelterPlan::View& plan, float packed, float time, const void* owner, Draws&& draws) {
        auto& view = views.at(slot);
        if (view.generation == plan.generation)
            return false;
        if (!depth) {
            auto desc = imageDesc(detail::shelterAcross, detail::shelterAcross, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
            D3D12_CLEAR_VALUE clear{};
            clear.Format = DEPTH_FORMAT;
            depth = context.create(desc, READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Shelter", &clear);
            targets.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
            D3D12_DEPTH_STENCIL_VIEW_DESC one{};
            one.Format = DEPTH_FORMAT;
            one.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            context.gpu->CreateDepthStencilView(depth.Get(), &one, targets.cpu(0));
            bytes += 4ull * detail::shelterAcross * detail::shelterAcross;
        }
        if (!view.heights) {
            view.heights = work(context, detail::shelterBytes, L"Shelter of a view");
            bytes += detail::shelterBytes;
        }
        auto& now = turn(context, owner);
        const detail::PageFrame frame{.matrix = detail::shelterMatrix(plan.place), .motion = {packed, time, 0, 0}};
        const auto header = detail::shelterHeader(plan.place);
        const auto constants = now.put(PAGE, &frame, sizeof(frame));
        now.put(HEIGHTS, header.data(), sizeof(header));
        {
            const TimedPass pass(list, "Shelter");
            transition(list, *depth.Get(), READABLE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            const auto target = targets.cpu(0);
            list.OMSetRenderTargets(0, nullptr, FALSE, &target);
            list.ClearDepthStencilView(target, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
            viewport(list, detail::shelterAcross, detail::shelterAcross);
            draws(list, constants);
            transition(list, *depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE);
        }
        const TimedPass pass(list, "Heights of shelter");
        auto& heights = *view.heights.Get();
        transition(list, heights, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list.CopyBufferRegion(&heights, 0, now.upload.Get(), HEIGHTS, sizeof(header));
        transition(list, heights, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        D3D12_SHADER_RESOURCE_VIEW_DESC reads{};
        reads.Format = DXGI_FORMAT_R32_FLOAT;
        reads.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        reads.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        reads.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(depth.Get(), &reads, now.heap.cpu(ABOVE));
        ID3D12DescriptorHeap* heaps[] = {now.heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(roots[0].Get());
        list.SetComputeRootDescriptorTable(ABOVE_MAP, now.heap.gpu(ABOVE));
        list.SetComputeRootUnorderedAccessView(OUTPUT, heights.GetGPUVirtualAddress());
        using passes::weather::Roof;
        for (const auto& step : passes::weather::shelter) {
            switch (step.pass) {
            case Roof::pack:
                list.SetPipelineState(runs.pack.Get());
                break;
            case Roof::squares:
                list.SetPipelineState(runs.squares.Get());
                break;
            case Roof::mask: {
                D3D12_RESOURCE_BARRIER squared{};
                squared.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                squared.UAV.pResource = &heights;
                list.ResourceBarrier(1, &squared);
                list.SetPipelineState(runs.mask.Get());
                break;
            }
            }
            list.Dispatch(step.groups.x, step.groups.y, step.groups.z);
        }
        // Buffers are back in the common state when the list ends, and go from there to any read by themselves.
        transition(list, heights, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, SHARED);
        view.generation = plan.generation;
        ++changes;
        return true;
    }

    // What keeps the light of a flash away, from the heights above. In each frame of a flash and before share(). It works
    // when the strike, the heights or the metre of the eye are new. `fresh`: shelter() ran in this list.
    void shade(Context& context, List& list, UINT slot, const std::array<std::uint32_t, 12>& header, bool fresh, const void* owner) {
        auto& view = views.at(slot);
        const detail::ShadeHeld next{header, view.generation};
        if (std::exchange(view.shade, next) == next)
            return;
        auto& heights = *view.heights.Get();
        auto& now = turn(context, owner);
        now.put(SHADE, header.data(), sizeof(header));
        const TimedPass pass(list, "Shade of lightning");
        transition(list, heights, fresh ? SHARED : D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list.CopyBufferRegion(&heights, detail::shadeAt, now.upload.Get(), SHADE, sizeof(header));
        transition(list, heights, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetComputeRootSignature(roots[0].Get());
        list.SetComputeRootUnorderedAccessView(OUTPUT, heights.GetGPUVirtualAddress());
        list.SetPipelineState(runs.shade.Get());
        list.Dispatch(passes::weather::shadeGroups, 1, 1);
        transition(list, heights, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, SHARED);
        shaded = true;
    }

    // Into the air of the view while it takes copies, where every program of the camera reads them. `around` gives the
    // light from everywhere, which an open sky knows on the graphics card alone, or null.
    void share(Context& context, List& list, UINT slot, const AirVolume& volume, const detail::AirTable& table, const detail::WeatherWork& now,
               ID3D12Resource* around, UINT64 aroundAt, const void* owner) {
        const Held next{volume.moves(), slot, views.at(slot).generation};
        const auto writes = passes::weather::uploads(table, tiled != volume.moves(), held != next, shaded);
        const auto groundAt = writes.ground, mediumAt = writes.medium;
        auto& air = volume.buffer();
        auto& mine = turn(context, owner);
        if (groundAt) {
            mine.put(GROUND, now.header.data(), sizeof(now.header));
            list.CopyBufferRegion(&air, groundAt, mine.upload.Get(), GROUND, sizeof(now.header));
            if (writes.tile) {
                list.CopyBufferRegion(&air, groundAt + sizeof(now.header), tile.Get(), 0, 4 * detail::groundTile().size());
                tiled = volume.moves();
            }
        }
        if (mediumAt) {
            mine.put(MEDIUM, &now.medium, sizeof(now.medium));
            const UINT64 skip = around ? 12 : 0;
            if (around)
                list.CopyBufferRegion(&air, mediumAt, around, aroundAt, skip);
            list.CopyBufferRegion(&air, mediumAt + skip, mine.upload.Get(), MEDIUM + skip, sizeof(now.medium) - skip);
        }
        const auto& copy = writes.heights;
        if (copy.bytes) {
            list.CopyBufferRegion(&air, copy.target, views[slot].heights.Get(), copy.source, copy.bytes);
            held = next;
        }
        shaded = false;
    }

    struct Lights {
        GpuAddress frame = 0, pageTable = 0, air = 0; // `air` holds the map of shelter and that of clouds.
        ID3D12Resource *lights = nullptr, *normals = nullptr, *pageAtlas = nullptr; // Readable by pixel shaders, and the first one by all.
        UINT pages = 0;                   // Layers of the atlas.
        ID3D12Resource* around = nullptr; // Its first 64 bytes give the light from all around, unless null.
    };
    // Over the finished light of a view, whose size is the viewport. `scene` is its picture with the distance of every
    // pixel in w, readable by pixel shaders. `target` is open for drawing. Sets its own descriptor heap.
    void drops(Context& context, List& list, const detail::DropPlan& plan, const Lights& in, ID3D12Resource& scene, D3D12_CPU_DESCRIPTOR_HANDLE target,
               const void* owner) {
        const auto count = passes::weather::checkedDrops(plan.count, plan.drops);
        if (!count)
            return;
        constexpr auto PIXEL = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, COMPUTE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto WRITES = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, COMMON = D3D12_RESOURCE_STATE_COMMON;
        auto& gpu = *context.gpu.Get();
        if (!shine) { // The last of them.
            falling = work(context, UINT64(detail::dropBytes) * detail::dropCapacity, L"Drops");
            behind = work(context, 16ull * detail::behindAcross * detail::behindDown, L"Light behind drops");
            own = context.buffer(sizeof(detail::DropFrame) + CONSTANT_REACH, COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Drop constants under a sky");
            shine = context.create(imageDesc(detail::veilAcross, detail::veilDown, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, 1, UINT16(detail::veilShells)),
                                   PIXEL, D3D12_HEAP_TYPE_DEFAULT, L"Light of distant drops");
            bytes += falling->GetDesc().Width + behind->GetDesc().Width + sizeof(detail::DropFrame) + CONSTANT_REACH + 8ull * detail::veilAcross * detail::veilDown * detail::veilShells;
        }
        auto& now = turn(context, owner);
        GpuAddress frame = now.put(DROPS, &plan.frame, sizeof(plan.frame));
        if (in.around) {
            constexpr UINT64 at = offsetof(detail::DropFrame, around), after = at + sizeof(detail::DropFrame::around);
            transition(list, *own.Get(), COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list.CopyBufferRegion(own.Get(), 0, now.upload.Get(), DROPS, at);
            list.CopyBufferRegion(own.Get(), at, in.around, 0, after - at);
            list.CopyBufferRegion(own.Get(), after, now.upload.Get(), DROPS + after, sizeof(plan.frame) - after);
            transition(list, *own.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            frame = own->GetGPUVirtualAddress();
        }
        const auto put = [&](Place place, ID3D12Resource* texture, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc = nullptr) {
            gpu.CreateShaderResourceView(texture, desc, now.heap.cpu(place));
        };
        put(NORMALS, in.normals);
        if (paged) {
            D3D12_SHADER_RESOURCE_VIEW_DESC atlas{};
            atlas.Format = DXGI_FORMAT_R32_FLOAT;
            atlas.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            atlas.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            atlas.Texture2DArray.MipLevels = 1;
            atlas.Texture2DArray.ArraySize = in.pages;
            put(ATLAS, in.pageAtlas, &atlas);
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC layers{};
        layers.Format = HDR_FORMAT;
        layers.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        layers.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        layers.Texture2DArray.MipLevels = 1;
        layers.Texture2DArray.ArraySize = detail::veilShells;
        put(SCENE, &scene);
        put(SHINE, shine.Get(), &layers);
        D3D12_UNORDERED_ACCESS_VIEW_DESC writes{};
        writes.Format = HDR_FORMAT;
        writes.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        writes.Texture2DArray.ArraySize = detail::veilShells;
        gpu.CreateUnorderedAccessView(shine.Get(), nullptr, &writes, now.heap.cpu(SHINE_OUT));

        const std::array lent{&scene, in.normals, paged ? in.pageAtlas : nullptr};
        for (auto* each : lent)
            if (each)
                transition(list, *each, PIXEL, PIXEL | COMPUTE);
        ID3D12DescriptorHeap* heaps[] = {now.heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        const auto bind = [&](bool picture) {
            list.SetComputeRootSignature(roots[picture].Get());
            list.SetComputeRootConstantBufferView(FRAME, in.frame);
            list.SetComputeRootConstantBufferView(FALLS, frame);
            list.SetComputeRootShaderResourceView(LIGHTS, in.lights->GetGPUVirtualAddress());
            if (paged) {
                list.SetComputeRootShaderResourceView(TABLE, in.pageTable);
                list.SetComputeRootDescriptorTable(PAGES, now.heap.gpu(ATLAS));
            }
            list.SetComputeRootShaderResourceView(AIR, in.air);
            list.SetComputeRootDescriptorTable(SUN_MAP, now.heap.gpu(NORMALS));
            list.SetComputeRootDescriptorTable(PICTURE, now.heap.gpu(SCENE));
        };
        {
            const TimedPass pass(list, "Move drops");
            bind(false);
            transition(list, *behind.Get(), COMMON, WRITES);
            transition(list, *falling.Get(), COMMON, WRITES);
            transition(list, *shine.Get(), PIXEL, WRITES);
            const auto sampleBehind = [&](glm::uvec3 n) {
                list.SetComputeRootUnorderedAccessView(OUTPUT, behind->GetGPUVirtualAddress());
                list.SetPipelineState(runs.behind.Get());
                list.Dispatch(n.x, n.y, n.z);
                transition(list, *behind.Get(), WRITES, COMPUTE);
            };
            const auto nearDrops = [&](glm::uvec3 n) {
                list.SetComputeRootShaderResourceView(BEHIND, behind->GetGPUVirtualAddress());
                list.SetComputeRootUnorderedAccessView(OUTPUT, falling->GetGPUVirtualAddress());
                list.SetPipelineState(runs.drops.Get());
                list.Dispatch(n.x, n.y, n.z);
            };
            const auto distant = [&](glm::uvec3 n) {
                bind(true);
                list.SetComputeRootShaderResourceView(BEHIND, behind->GetGPUVirtualAddress());
                list.SetComputeRootDescriptorTable(OUTPUT, now.heap.gpu(SHINE_OUT));
                list.SetPipelineState(runs.veil.Get());
                list.Dispatch(n.x, n.y, n.z);
            };
            passes::weather::move(count, sampleBehind, nearDrops, distant);
            transition(list, *falling.Get(), WRITES, COMPUTE);
            transition(list, *shine.Get(), WRITES, PIXEL);
        }
        for (auto* each : lent)
            if (each)
                transition(list, *each, PIXEL | COMPUTE, PIXEL);
        const TimedPass pass(list, "Drops");
        list.OMSetRenderTargets(1, &target, FALSE, nullptr);
        list.SetGraphicsRootSignature(shown.Get());
        list.SetGraphicsRootConstantBufferView(0, frame);
        list.SetGraphicsRootShaderResourceView(1, falling->GetGPUVirtualAddress());
        list.SetGraphicsRootDescriptorTable(2, now.heap.gpu(SCENE));
        passes::weather::overlay(count, [&] {
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list.SetPipelineState(veil.Get());
            list.DrawInstanced(3, 1, 0, 0);
        }, [&](unsigned instances) {
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            list.SetPipelineState(paint.Get());
            list.DrawInstanced(4, instances, 0, 0);
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        });
    }

    // After the sky, with the mesh root signature and the air bound.
    void background(List& list, UINT constant, bool reversed) const {
        list.SetPipelineState(sky.Get());
        list.SetGraphicsRoot32BitConstant(constant, reversed, 0);
        list.DrawInstanced(3, 1, 0, 0);
    }
    // Only while no submitted list can read the view's buffers.
    void release(UINT slot) {
        auto& view = views.at(slot);
        if (view.heights)
            bytes -= view.heights->GetDesc().Width;
        view = {};
        held = {};
    }
    // A list never ran, so no map in it was drawn, and the air holds nothing of it.
    void lost() {
        for (auto& view : views)
            view.generation = 0, view.shade = {};
        held = {}, tiled = 0, shaded = false;
    }
    // How often a map was drawn so far.
    [[nodiscard]] unsigned maps() const { return changes; }

  private:
    static constexpr auto READABLE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto SHARED = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE;
    enum Root : UINT { FRAME, FALLS, LIGHTS, TABLE, AIR, BEHIND, OUTPUT, ABOVE_MAP, SUN_MAP, PAGES, PICTURE };
    // Descriptors of a command slot. SHINE follows SCENE.
    enum Place : UINT { ABOVE, NORMALS, ATLAS, SCENE, SHINE, SHINE_OUT, PLACES };
    // Bytes in the upload of a command slot. Constants start at multiples of 256.
    static constexpr UINT64 PAGE = 0, HEIGHTS = 256, SHADE = 448, GROUND = 512, MEDIUM = 768, DROPS = 1024, UPLOAD = 1024 + 768;
    static_assert(sizeof(detail::PageFrame) <= 256 && sizeof(detail::WeatherMediumFrame) <= 256 && sizeof(detail::DropFrame) <= UPLOAD - DROPS);
    struct Turn {
        Resource upload;
        Descriptors heap;
        GpuAddress put(UINT64 at, const void* data, std::size_t size) const {
            const Mapping mapped(*upload.Get());
            std::memcpy(mapped.data() + at, data, size);
            return upload->GetGPUVirtualAddress() + at;
        }
    };
    Turn& turn(Context& context, const void* owner) {
        auto& out = turns[owner];
        if (!out.upload) {
            out.heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, PLACES);
            out.upload = context.buffer(UPLOAD + CONSTANT_REACH, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Weather constants");
            bytes += UPLOAD + CONSTANT_REACH;
        }
        return out;
    }
    static Resource work(Context& context, UINT64 size, const wchar_t* name) {
        return context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    struct View {
        Resource heights;
        unsigned generation = 0;
        detail::ShadeHeld shade;
    };
    struct Held {
        unsigned moves = 0;
        UINT slot = 0;
        unsigned generation = 0;
        bool operator==(const Held&) const = default;
    };
    std::array<ComPtr<ID3D12RootSignature>, 2> roots; // The second one writes a texture.
    ComPtr<ID3D12RootSignature> shown;
    struct {
        Pipeline pack, squares, mask, shade, behind, drops, veil;
    } runs;
    Pipeline paint, veil, sky;
    Descriptors targets;
    Resource depth, tile, falling, behind, own, shine;
    std::unordered_map<const void*, Turn> turns;
    std::vector<View> views;
    Held held;
    unsigned tiled = 0, changes = 0;
    UINT64 bytes = 0;
    bool paged = false;
    bool shaded = false; // In this list.
};

} // namespace engine::gpu::d3d12
