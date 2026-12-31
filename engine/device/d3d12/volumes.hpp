#pragma once
// Live fire and smoke of the D3D12 Pipeline. The plan of the frame is ../volume.hpp and the programs are
// volume-step.slang, volume-light.slang and volume-draw.slang. Everything here exists only with
// Quality::volumes. See docs/volumes.md.

#include "../hud.hpp"
#include "../passes/volume.hpp"
#include "effects.hpp"
#include "pipeline.hpp"
#include <array>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {

class VolumePass {
  public:
    static constexpr UINT VIEWS = 1 + UINT(maxTargets);
    static constexpr DXGI_FORMAT PRESSURE = DXGI_FORMAT_R32G32_FLOAT, BEND = DXGI_FORMAT_R16G16_FLOAT,
                                 SOLIDS = DXGI_FORMAT_R16G16_FLOAT;
    static constexpr auto READS = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto WRITES = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

    // volume-step.slang writes only x (distance) and y (burn feed) through a write-only 4-channel typed UAV and reads
    // only those channels through an SRV. Use native two-channel FP16 storage whenever the device reports 3D texture,
    // SRV load/sample and typed UAV store support; fall back to HDR_FORMAT otherwise.
    [[nodiscard]] static DXGI_FORMAT solidsFormat(D3D12_FORMAT_SUPPORT1 one, D3D12_FORMAT_SUPPORT2 two) noexcept {
        const UINT needed = UINT(D3D12_FORMAT_SUPPORT1_TEXTURE3D) | UINT(D3D12_FORMAT_SUPPORT1_SHADER_LOAD) |
                            UINT(D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) |
                            UINT(D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW);
        return (UINT(one) & needed) == needed && (UINT(two) & UINT(D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE)) != 0
                   ? SOLIDS
                   : HDR_FORMAT;
    }
    [[nodiscard]] static DXGI_FORMAT solidsFormat(ID3D12Device& gpu) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{SOLIDS, D3D12_FORMAT_SUPPORT1_NONE, D3D12_FORMAT_SUPPORT2_NONE};
        if (FAILED(gpu.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
            return HDR_FORMAT;
        return solidsFormat(support.Support1, support.Support2);
    }
    [[nodiscard]] static std::uint64_t slotBytes(glm::uvec3 n, DXGI_FORMAT format) noexcept {
        const std::uint64_t cells = std::uint64_t(n.x) * n.y * n.z;
        return detail::volumeBytes(n) - (format == SOLIDS ? cells * 4 : 0);
    }

    // `air`: the prefix of the programs that stand in the air of the open sky or of weather, or nothing.
    void create(Context& context, const std::filesystem::path& directory, const std::string& air, bool pages, UINT sceneSamples, unsigned count) {
        samples = sceneSamples;
        const auto range = [](D3D12_DESCRIPTOR_RANGE_TYPE type, UINT number, UINT first, UINT offset, UINT space = 0) {
            return D3D12_DESCRIPTOR_RANGE{type, number, first, space, offset};
        };
        constexpr auto srv = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        constexpr auto uav = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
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
        constexpr auto CBV = D3D12_ROOT_PARAMETER_TYPE_CBV, SRV = D3D12_ROOT_PARAMETER_TYPE_SRV, UAV = D3D12_ROOT_PARAMETER_TYPE_UAV;
        const auto smooth = [](UINT slot) { return sampler(slot, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP); };
        auto& gpu = *context.gpu.Get();
        solidsKind = solidsFormat(gpu);
        {
            const std::array ranges{range(srv, 3, 0, 0), range(uav, 2, 0, 3)};
            const std::array params{root(CBV, 0), tables(ranges), root(UAV, 2)};
            const std::array samplers{smooth(0), sampler(1, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
            stepRoot = signature(gpu, params, samplers);
        }
        {
            const std::array own{range(srv, 1, 10, 0), range(uav, 2, 0, 1)};
            const std::array shared{range(srv, 1, 4, 0), range(srv, 1, 3, 1, 1)};
            const std::array params{root(CBV, 0), root(CBV, 1), root(SRV, 0, 1), root(SRV, 2, 1), tables(shared), tables(own), root(SRV, 11), root(SRV, 12)};
            auto compare = sampler(1, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
            compare.ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP), compare,
                                      sampler(2, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP), smooth(3)};
            lightRoot = signature(gpu, params, samplers);
        }
        {
            const std::array gas{range(srv, 1, 10, 0)};
            const std::array params{root(CBV, 1), tables(gas), root(UAV, 0), root(UAV, 1)};
            sumRoot = signature(gpu, params, std::array{smooth(3)});
        }
        {
            const std::array params{root(CBV, 1), root(SRV, 10), root(UAV, 0)};
            followRoot = signature(gpu, params, {});
        }
        {
            const std::array first{range(srv, 1, 10, 0)};
            const std::array rest{range(srv, 4, 11, 0)};
            const std::array params{root(CBV, 0), root(CBV, 1), root(SRV, 8, 1), tables(first), tables(rest), root(SRV, 15)};
            drawRoot = signature(gpu, params, std::array{smooth(3)});
        }
        const auto compute = [&](const ComPtr<ID3D12RootSignature>& with, const char* name, const std::string& prefix = {}) {
            const Shader code(directory / (prefix + "volume-" + name + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = with.Get();
            desc.CS = code.code();
            return build(context, desc, "Create fire and smoke");
        };
        voxels = compute(stepRoot, "voxels");
        advect = compute(stepRoot, "advect");
        diverge = compute(stepRoot, "diverge");
        press = compute(stepRoot, "pressure");
        project = compute(stepRoot, "project");
        fly = compute(stepRoot, "sparks");
        measure = compute(sumRoot, "measure");
        settle = compute(sumRoot, "settle");
        followLamps = compute(followRoot, "follow");
        light = compute(lightRoot, pages ? "light-pages" : "light", air);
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
        slots.resize(count);
        heap.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, sharedBase() + SHARED + VIEWS * FRAME_COUNT * PER_VIEW);
        targets.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4);
        noFog = context.buffer(64, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"No fog");
        const Mapping mapped(*noFog.Get());
        std::memset(mapped.data(), 0, 64);
    }
    [[nodiscard]] bool ready() const { return stepRoot != nullptr; }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t sum = 0;
        for (const auto& s : slots)
            sum += s.velocity[0] ? slotBytes(s.cells, s.solidsFormat) : 0;
        return sum + std::uint64_t(layerSize.x) * layerSize.y * 16 + std::uint64_t(copySize.x) * copySize.y * 8;
    }

    // Makes what the jobs need. False when the graphics card has no room: nothing is kept and the plan has to
    // shrink. Waits for the card when it replaces something.
    bool reserve(Context& context, const detail::VolumeFrame& frame, std::size_t lamps) {
        schedule.prepare(frame, slots.size(), lamps);
        for (const auto& job : frame.jobs) {
            auto& s = slots[job.slot];
            if (!job.renew || s.cells == job.cells)
                continue;
            if (s.velocity[0])
                context.drain();
            s = {};
            if (!allocate(context, job)) {
                context.drain();
                for (auto& each : slots)
                    each = {};
                return false;
            }
        }
        return true;
    }

    // A frame never reached the graphics card, and nothing is on its way any more. The plan makes the gas again.
    void lost() {
        for (auto& s : slots)
            s.pattern.Reset(); // Its texels may not have come.
        waiting.clear();
    }

    struct Inputs {
        GpuAddress frame = 0; // The constants of the view.
        ID3D12Resource* lights = nullptr; // Rests as a buffer of a shared effect.
        GpuAddress pageTable = 0;
        ID3D12Resource* sunMap = nullptr; // Read by pixel shaders. Left so.
        ID3D12Resource* pageAtlas = nullptr;
        ID3D12Resource* clouds = nullptr; // What clouds leave of the sun, or nothing.
        UINT pages = 0;
        const void* owner = nullptr; // The command slot, whose upload is free again.
        UINT view = 0, flight = 0;
    };

    // The steps of the gas and the lamps that follow it. After the lights are uploaded and before anything reads them.
    void step(Context& context, List& list, const detail::VolumeFrame& frame, detail::VolumePlan& plan,
              const Inputs& in, passes::volume::Pending& pending) {
        upload(context, frame, in.owner);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        for (const auto& job : frame.jobs)
            if (job.voxels && !job.steps.empty())
                paint(context, list, job.slot, plan);
        list.SetComputeRootSignature(stepRoot.Get());
        using passes::volume::Pass;
        for (const auto& batch : schedule.simulation()) {
            const auto run = [&](const Pipeline& program, auto table, auto outputs) {
                const auto change = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
                    batch.each(frame, [&](unsigned, const auto& job) {
                        outputs(slots[job.slot], [&](ID3D12Resource* resource) { barrier(resource, from, to); });
                    });
                    flush(list);
                };
                change(READS, WRITES);
                list.SetPipelineState(program.Get());
                batch.each(frame, [&](unsigned j, const auto& job) {
                    auto& s = slots[job.slot];
                    list.SetComputeRootConstantBufferView(0, addresses[j].steps + batch.constants(job) * STEP);
                    list.SetComputeRootDescriptorTable(1, heap.gpu(job.slot * PER_SLOT + 5 * table(s, job)));
                    if (batch.pass == Pass::fly)
                        list.SetComputeRootUnorderedAccessView(2, s.sparks->GetGPUVirtualAddress());
                    const auto n = batch.groups(job);
                    list.Dispatch(n.x, n.y, n.z);
                });
                change(WRITES, READS);
            };
            const auto pressure = [&](Slot& s, auto each) { each(s.pressure[batch.target].Get()); };
            switch (batch.pass) {
            case Pass::voxels:
                run(voxels, [](Slot&, const auto&) { return 0u; }, [](Slot& s, auto each) { each(s.solids.Get()); });
                break;
            case Pass::advect:
                run(advect, [&](Slot& s, const auto&) { return 1 + batch.gas(s.now); },
                    [&](Slot& s, auto each) { each(s.velocity[1].Get()), each(s.gas[1 - batch.gas(s.now)].Get()); });
                break;
            case Pass::diverge:
                run(diverge, [&](Slot& s, const auto&) { return 3 + batch.gas(s.now); }, pressure);
                break;
            case Pass::pressure:
                run(press, [&](Slot&, const auto&) { return 5 + batch.target; }, pressure);
                break;
            case Pass::project:
                run(project, [](Slot&, const auto&) { return 7u; }, [](Slot& s, auto each) { each(s.velocity[0].Get()); });
                break;
            case Pass::fly:
                run(fly, [](Slot& s, const auto& job) { return 1 + passes::volume::latest(job, s.now); },
                    [](Slot& s, auto each) { each(s.sparks.Get()); });
                break;
            case Pass::measure:
            case Pass::settle: {
                const bool settles = batch.pass == Pass::settle;
                if (!settles)
                    list.SetComputeRootSignature(sumRoot.Get());
                list.SetPipelineState((settles ? settle : measure).Get());
                batch.each(frame, [&](unsigned j, const auto& job) {
                    auto& s = slots[job.slot];
                    list.SetComputeRootConstantBufferView(0, addresses[j].view);
                    list.SetComputeRootDescriptorTable(1, heap.gpu(job.slot * PER_SLOT + LIT + 3 * passes::volume::latest(job, s.now)));
                    list.SetComputeRootUnorderedAccessView(2, s.sums->GetGPUVirtualAddress());
                    if (settles) {
                        barrier(s.flames.Get(), READS, WRITES);
                        flush(list);
                        list.SetComputeRootUnorderedAccessView(3, s.flames->GetGPUVirtualAddress());
                    }
                    const auto n = batch.groups(job);
                    list.Dispatch(n.x, n.y, n.z);
                    barrier(s.sums.Get());
                    if (settles)
                        barrier(s.flames.Get(), WRITES, READS);
                });
                flush(list);
                break;
            }
            case Pass::follow: {
                transition(list, *in.lights, EffectContext::RESTS, WRITES);
                list.SetComputeRootSignature(followRoot.Get());
                list.SetPipelineState(followLamps.Get());
                bool previous = false;
                batch.each(frame, [&](unsigned j, const auto& job) {
                    if (previous) { // Multiple volumes can write the same lamp.
                        barrier(in.lights);
                        flush(list);
                    }
                    previous = true;
                    list.SetComputeRootConstantBufferView(0, addresses[j].view);
                    list.SetComputeRootShaderResourceView(1, slots[job.slot].flames->GetGPUVirtualAddress());
                    list.SetComputeRootUnorderedAccessView(2, in.lights->GetGPUVirtualAddress());
                    list.Dispatch(1, 1, 1);
                });
                transition(list, *in.lights, WRITES, EffectContext::RESTS);
                break;
            }
            }
        }
        pending.encoded(plan, frame, [&](unsigned slot) -> unsigned& { return slots[slot].now; });
    }

    // Takes the light from everywhere from 12 bytes of a buffer, a copy source. After step() and before shine().
    void around(Context& context, List& list, const detail::VolumeFrame& frame, const Inputs& in, ID3D12Resource& everywhere, UINT64 at) {
        auto& from = *uploads.at(in.owner).Get();
        const auto base = from.GetGPUVirtualAddress();
        if (!views || views->GetDesc().Width < frame.jobs.size() * VIEW) {
            if (views)
                context.drain();
            views = context.buffer(std::max(frame.jobs.size(), slots.size()) * VIEW, D3D12_RESOURCE_STATE_COMMON,
                                   D3D12_HEAP_TYPE_DEFAULT, L"Volume constants under a sky");
        }
        barrier(views.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        flush(list);
        for (std::size_t j = 0; j < frame.jobs.size(); ++j) {
            list.CopyBufferRegion(views.Get(), j * VIEW, &from, addresses[j].view - base, sizeof(detail::VolumeView));
            list.CopyBufferRegion(views.Get(), j * VIEW + offsetof(detail::VolumeView, ambient), &everywhere, at, 12);
            addresses[j].view = views->GetGPUVirtualAddress() + j * VIEW;
        }
        barrier(views.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        flush(list);
    }

    // Light on the smoke that is in sight. After the shadows and before the scene pass.
    void shine(Context& context, List& list, const detail::VolumeFrame& frame, const Inputs& in) {
        if (!frame.any())
            return;
        const UINT first = viewBase(in);
        context.gpu->CreateShaderResourceView(in.sunMap, nullptr, heap.cpu(first));
        D3D12_SHADER_RESOURCE_VIEW_DESC pages{};
        pages.Format = DXGI_FORMAT_R32_FLOAT;
        pages.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        pages.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        pages.Texture2DArray.MipLevels = 1;
        pages.Texture2DArray.ArraySize = std::max(1u, in.pages);
        context.gpu->CreateShaderResourceView(in.pageAtlas, &pages, heap.cpu(first + 1));
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier(in.sunMap, pixel, READS);
        if (in.pageAtlas)
            barrier(in.pageAtlas, pixel, READS);
        const auto lit = [&](auto&& each) {
            schedule.lighting().each(frame, [&](unsigned j, const auto& job) { each(j, job, slots[job.slot]); });
        };
        lit([&](std::size_t, const auto&, Slot& s) {
            for (auto& t : s.light)
                barrier(t.Get(), READS, WRITES);
        });
        flush(list);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(lightRoot.Get());
        list.SetPipelineState(light.Get());
        list.SetComputeRootConstantBufferView(0, in.frame);
        list.SetComputeRootShaderResourceView(2, in.lights->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, in.pageTable ? in.pageTable : in.lights->GetGPUVirtualAddress());
        list.SetComputeRootDescriptorTable(4, heap.gpu(first));
        list.SetComputeRootShaderResourceView(7, (in.clouds ? in.clouds : noFog.Get())->GetGPUVirtualAddress());
        lit([&](std::size_t j, const auto& job, Slot& s) {
            list.SetComputeRootConstantBufferView(1, addresses[j].view);
            list.SetComputeRootDescriptorTable(5, heap.gpu(job.slot * PER_SLOT + LIT + 3 * passes::volume::latest(job, s.now)));
            list.SetComputeRootShaderResourceView(6, s.flames->GetGPUVirtualAddress());
            const auto n = schedule.lighting().groups(job);
            list.Dispatch(n.x, n.y, n.z);
        });
        lit([&](std::size_t, const auto&, Slot& s) {
            for (auto& t : s.light)
                barrier(t.Get(), WRITES, READS);
        });
        barrier(in.sunMap, READS, pixel);
        if (in.pageAtlas)
            barrier(in.pageAtlas, READS, pixel);
        flush(list);
    }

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
        composition.open(frame, attachments(scene), [&](unsigned slot) { return slots.at(slot).now; });
        const UINT first = viewBase(in);
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples != 4)
            z.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(scene.depth, &z, heap.cpu(first + 2));
        context.gpu->CreateShaderResourceView(scene.colour, nullptr, heap.cpu(first + 3));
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
        const auto start = [&](bool refresh) {
            ID3D12DescriptorHeap* heaps[] = {heap.get()};
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootSignature(drawRoot.Get());
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list.SetGraphicsRootConstantBufferView(0, in.frame);
            list.SetGraphicsRootShaderResourceView(2, scene.fog ? scene.fog : noFog->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(4, heap.gpu(sharedBase()));
            barrier(scene.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, pixel);
            if (refresh)
                barrier(images[0].Get(), pixel, target);
            barrier(images[1].Get(), pixel, target);
            barrier(images[2].Get(), pixel, target);
            flush(list);
        };
        const auto depth = [&](const passes::volume::Group& group, auto rects) {
            list.SetGraphicsRootConstantBufferView(1, addresses[group.first].view);
            view(layer);
            const auto rtv = targets.cpu(0);
            list.OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            list.SetPipelineState(layerState.Get());
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first + 2));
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
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(sharedBase())); // The layer's depth.
            group.march([&](unsigned j, const auto& job, const auto& rect) {
                list.SetGraphicsRootConstantBufferView(1, addresses[j].view);
                list.SetGraphicsRootDescriptorTable(4, heap.gpu(job.slot * PER_SLOT + DRAWN + 4 * job.gas));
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
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first + 3));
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
            list.SetGraphicsRootConstantBufferView(1, addresses[group.speaker].view);
            list.SetGraphicsRootDescriptorTable(3, heap.gpu(first + 2));
            list.SetGraphicsRootDescriptorTable(4, heap.gpu(sharedBase() + (group.haze ? WITH_COPY : 0)));
            for (const auto& r : group.here)
                fill(r);
            if (group.streaks.jobs) {
                const D3D12_RECT whole{0, 0, LONG(scene.size.x), LONG(scene.size.y)};
                list.RSSetScissorRects(1, &whole);
                list.SetPipelineState(sparkState.Get());
                group.sparks([&](unsigned j, unsigned slot, unsigned count) {
                    list.SetGraphicsRootConstantBufferView(1, addresses[j].view);
                    list.SetGraphicsRootShaderResourceView(5, slots[slot].sparks->GetGPUVirtualAddress());
                    list.DrawInstanced(6, count, 0, 0);
                });
            }
            barrier(scene.depth, pixel, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            flush(list);
        };
        composition.record(begin, end, attachments(scene), depth, march, copy, join, start);
    }

  private:
    // Descriptors of a volume: eight step tables of five, two of three for the light and two of four to draw.
    // Two join tables. Adding haze for the first time never changes a descriptor a submitted frame may read.
    static constexpr UINT LIT = 40, DRAWN = LIT + 6, PER_SLOT = DRAWN + 8, WITH_COPY = 4, SHARED = 8, PER_VIEW = 4;
    static constexpr UINT64 STEP = (sizeof(detail::VolumeStep) + 255) / 256 * 256, VIEW = (sizeof(detail::VolumeView) + 255) / 256 * 256;
    struct Slot {
        glm::uvec3 cells{0};
        std::array<Resource, 2> velocity, gas, pressure, light;
        Resource solids, pattern, staging, sums, flames, sparks;
        DXGI_FORMAT solidsFormat = HDR_FORMAT;
        std::uint64_t painted = ~std::uint64_t(0);
        UINT now = 0; // Which gas is the latest.
    };
    [[nodiscard]] UINT sharedBase() const { return UINT(slots.size()) * PER_SLOT; }
    [[nodiscard]] UINT viewBase(const Inputs& in) const { return sharedBase() + SHARED + (in.view * FRAME_COUNT + in.flight) * PER_VIEW; }

    void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        waiting.push_back(b);
    }
    void barrier(ID3D12Resource* r) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = r;
        waiting.push_back(b);
    }
    void flush(List& list) {
        if (!waiting.empty())
            list.ResourceBarrier(UINT(waiting.size()), waiting.data());
        waiting.clear();
    }

    // Empty when the card has no room for it.
    static Resource image(Context& context, glm::uvec3 n, DXGI_FORMAT format, const wchar_t* label) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        desc.Width = n.x;
        desc.Height = n.y;
        desc.DepthOrArraySize = UINT16(n.z);
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const D3D12_HEAP_PROPERTIES place{D3D12_HEAP_TYPE_DEFAULT};
        Resource made;
        const auto result = context.gpu->CreateCommittedResource(&place, D3D12_HEAP_FLAG_NONE, &desc, READS, nullptr, IID_PPV_ARGS(&made));
        if (result == E_OUTOFMEMORY)
            return {};
        check(result, "Create a volume of gas");
        (void)made->SetName(label);
        context.follow(*made.Get(), "Gas", render::MemoryKind::texture, context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes);
        return made;
    }
    bool allocate(Context& context, const detail::VolumeJob& job) {
        const auto format = solidsKind;
        // Leave the rest of the frame its memory. Past its budget a card moves textures over the bus each frame.
        DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
        if (SUCCEEDED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory)) && memory.Budget &&
            memory.CurrentUsage + slotBytes(job.cells, format) > memory.Budget)
            return false;
        auto& s = slots[job.slot];
        const auto n = job.cells, half = (n + 1u) / 2u;
        for (int i = 0; i < 2; ++i) {
            s.velocity[i] = image(context, n, HDR_FORMAT, L"Gas flow");
            s.gas[i] = image(context, n, HDR_FORMAT, L"Gas");
            s.pressure[i] = image(context, n, PRESSURE, L"Gas pressure");
            s.light[i] = image(context, half, HDR_FORMAT, L"Light on smoke");
            if (!s.velocity[i] || !s.gas[i] || !s.pressure[i] || !s.light[i])
                return false;
        }
        s.solids = image(context, n, format, L"Solids in gas");
        if (!s.solids)
            return false;
        s.solidsFormat = format;
        s.sums = context.tryBuffer(5 * 8 * 4, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Flame sums", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (!s.sums)
            return false;
        s.flames = context.tryBuffer(10 * 16, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Flame light", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (!s.flames)
            return false;
        s.sparks = context.tryBuffer(detail::volumeSparkBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Sparks", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        if (!s.sparks)
            return false;
        s.cells = n;
        auto& gpu = *context.gpu.Get();
        const UINT base = job.slot * PER_SLOT;
        const auto table = [&](UINT at, std::initializer_list<ID3D12Resource*> reads, UINT room, std::initializer_list<ID3D12Resource*> writes) {
            UINT i = base + at;
            for (auto* r : reads)
                gpu.CreateShaderResourceView(r, nullptr, heap.cpu(i++));
            i = base + at + room;
            for (auto* r : writes)
                gpu.CreateUnorderedAccessView(r, nullptr, nullptr, heap.cpu(i++));
        };
        table(0, {}, 3, {s.solids.Get()});
        for (UINT g = 0; g < 2; ++g) {
            table(5 * (1 + g), {s.velocity[0].Get(), s.gas[g].Get(), s.solids.Get()}, 3, {s.velocity[1].Get(), s.gas[1 - g].Get()});
            table(5 * (3 + g), {s.velocity[1].Get(), s.gas[1 - g].Get(), s.pressure[0].Get()}, 3, {s.pressure[1].Get()});
            table(5 * (5 + g), {s.pressure[1 - g].Get()}, 3, {s.pressure[g].Get()});
            table(LIT + 3 * g, {s.gas[g].Get()}, 1, {s.light[0].Get(), s.light[1].Get()});
            table(DRAWN + 4 * g, {s.gas[g].Get(), s.velocity[0].Get(), s.light[0].Get(), s.light[1].Get()}, 4, {});
        }
        table(5 * 7, {s.pressure[0].Get(), s.velocity[1].Get()}, 3, {s.velocity[0].Get()});
        return true;
    }

    // The picture of where solids let gas out. White without one, and then no shader reads it.
    void paint(Context& context, List& list, unsigned slot, const detail::VolumePlan& plan) {
        auto& s = slots[slot];
        if (s.pattern && s.painted == plan.patternVersion(slot))
            return;
        if (s.pattern)
            context.drain();
        const auto size = glm::max(plan.patternSize(slot), glm::uvec2(1));
        const auto& texels = plan.pattern(slot);
        const auto desc = imageDesc(size.x, size.y, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        s.pattern = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Vents of a solid");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
        UINT64 total = 0;
        context.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &total);
        s.staging = context.buffer(total, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Vents upload");
        {
            const Mapping mapped(*s.staging.Get());
            for (UINT y = 0; y < size.y; ++y)
                if (texels.empty())
                    std::memset(mapped.data() + layout.Offset + y * layout.Footprint.RowPitch, 255, size.x);
                else
                    std::memcpy(mapped.data() + layout.Offset + y * layout.Footprint.RowPitch, texels.data() + std::size_t(y) * size.x, size.x);
        }
        D3D12_TEXTURE_COPY_LOCATION from{s.staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, to{s.pattern.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        from.PlacedFootprint = layout;
        list.CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        transition(list, *s.pattern.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READS);
        context.gpu->CreateShaderResourceView(s.pattern.Get(), nullptr, heap.cpu(slot * PER_SLOT));
        s.painted = plan.patternVersion(slot);
    }

    void upload(Context& context, const detail::VolumeFrame& frame, const void* owner) {
        UINT64 total = 0;
        for (const auto& job : frame.jobs)
            total += VIEW + job.steps.size() * STEP;
        auto& buffer = uploads[owner];
        if (!buffer || buffer->GetDesc().Width < total) // The command slot waited for its last use.
            buffer = context.buffer(std::max(total, slots.size() * (VIEW + 2 * STEP)), D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"Volume constants");
        const Mapping mapped(*buffer.Get());
        const auto base = buffer->GetGPUVirtualAddress();
        UINT64 at = 0;
        addresses.clear();
        for (const auto& job : frame.jobs) {
            std::memcpy(mapped.data() + at, &job.view, sizeof(job.view));
            addresses.push_back({base + at, base + at + VIEW});
            at += VIEW;
            for (const auto& each : job.steps) {
                std::memcpy(mapped.data() + at, &each, sizeof(each));
                at += STEP;
            }
        }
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
            gpu.CreateShaderResourceView(nullptr, &none, heap.cpu(sharedBase() + 3));
            for (UINT i = 0; i < 3; ++i) {
                gpu.CreateShaderResourceView(next[i].Get(), nullptr, heap.cpu(sharedBase() + i));
                gpu.CreateShaderResourceView(next[i].Get(), nullptr, heap.cpu(sharedBase() + WITH_COPY + i));
                gpu.CreateRenderTargetView(next[i].Get(), nullptr, targets.cpu(i));
            }
        }
        if (copy) {
            gpu.CreateShaderResourceView(next[3].Get(), nullptr, heap.cpu(sharedBase() + WITH_COPY + 3));
            gpu.CreateRenderTargetView(next[3].Get(), nullptr, targets.cpu(3));
        }
        images = std::move(next);
        layerSize = layer;
        copySize = scene;
    }

    struct Address {
        GpuAddress view, steps;
    };
    ComPtr<ID3D12RootSignature> stepRoot, lightRoot, sumRoot, followRoot, drawRoot;
    Pipeline voxels, advect, diverge, press, project, fly, measure, settle, followLamps, light;
    Pipeline layerState, marchState, sceneState, joinState, sparkState;
    Descriptors heap, targets;
    std::vector<Slot> slots;
    passes::volume::Schedule schedule;
    passes::volume::Composition composition;
    std::array<Resource, 4> images; // Depth, light and bend of the layer, and the scene behind it.
    Resource noFog;
    glm::uvec2 layerSize{0}, copySize{0};
    std::unordered_map<const void*, Resource> uploads;
    Resource views; // The constants of the jobs, where the light comes from the graphics card.
    std::vector<Address> addresses; // Of the jobs of the frame being recorded.
    std::vector<D3D12_RESOURCE_BARRIER> waiting;
    DXGI_FORMAT solidsKind = HDR_FORMAT;
    UINT samples = 1;
};

} // namespace engine::gpu::d3d12
