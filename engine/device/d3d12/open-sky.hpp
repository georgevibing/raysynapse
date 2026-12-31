#pragma once
#include "../upscaling/cloud-inputs.hpp"
// Quality::openSky of the D3D12 Pipeline: the tables of the air, the light that the sky gives to surfaces and the
// picture on the far plane. Mirrors webgpu/open-sky.hpp. The views of a frame share the textures. Each view is a list
// of its own that ends before the next one begins, so none reads what another one writes. Everything here exists only
// with Quality::openSky. See docs/open-sky.md.

#include "../hud.hpp"
#include "../passes/sky.hpp"
#include "../passes/sky-graph.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <unordered_map>
#include <vector>

namespace engine::gpu::d3d12 {

class OpenSkyPass {
  public:
    using Inputs = detail::SkyWork::Inputs;
    static constexpr auto READS = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto WRITES = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    UINT srv = 0; // Of the atlas in each view's heap.

    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `backwards`: the scene has reversed depth.
    void create(Context& context, EffectContext& shared, const std::filesystem::path& directory, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) {
        auto& gpu = *context.gpu.Get();
        effects = &shared;
        work.tile = tile = side;
        bytes = 0;
        // Programs that read the sky by direction have the sampler that turns around first. The others have it second.
        const auto samplers = [](bool turnsFirst) {
            const auto smooth = sampler(turnsFirst, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
            auto around = sampler(!turnsFirst, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
            around.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            return std::array{smooth, around};
        };
        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, SRVS, 0, 0, 0}, writes{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UAVS, 0, 0, 0};
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 1), table(reads), table(writes)};
        for (const bool turnsFirst : {false, true})
            roots[turnsFirst] = signature(gpu, params, samplers(turnsFirst));
        const auto compute = [&](const char* name, bool turnsFirst = false) {
            const Shader code(directory / (std::string("open-sky-") + name + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = roots[turnsFirst].Get();
            desc.CS = code.code();
            return build(context, desc, "Create the open sky");
        };
        runs.through = compute("through");
        runs.again = compute("again");
        runs.view = compute("view");
        runs.galaxy = compute("galaxy");
        runs.air = compute("far");
        runs.whole = compute("whole", true);
        runs.smaller = compute("smaller");
        runs.tile = compute("tile");
        runs.table = compute("table");
        runs.lobes = compute("lobes");
        runs.blend = compute("blend");
        runs.shine = compute("shine");

        const auto plain = [&](glm::uvec2 size, const wchar_t* name) { return texture(context, size, 1, 1, name); };
        through = plain(detail::skyThroughSize, L"Sky, light through the air");
        for (auto& each : again)
            each = plain(detail::skyAgainSize, L"Sky, repeated scattering");
        view = plain(detail::skyViewSize, L"Sky from the camera");
        haze = plain(detail::skyViewSize, L"Sky, haze from the camera");
        whole = texture(context, glm::uvec2(detail::skyCube), detail::skyCubeLevels, 6, L"Whole sky");
        for (auto& each : atlases)
            each = plain({4 * tile, 3 * tile}, L"Sky light, in work");
        shown = plain({4 * tile, 3 * tile * (local.empty() ? 1 : 2)}, L"Sky light");
        work.fixed = !local.empty();
        if (work.fixed) {
            const auto half = uploadAtlas(context, 4 * tile, 3 * tile, local);
            const auto allocator = context.allocator();
            const auto list = context.commandList(*allocator.Get());
            transition(*list.Get(), *shown.Get(), READS, D3D12_RESOURCE_STATE_COPY_DEST);
            transition(*list.Get(), *half.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION from{half.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, to{shown.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            list->CopyTextureRegion(&to, 0, 3 * tile, 0, &from, nullptr);
            transition(*list.Get(), *shown.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READS);
            context.wait(context.submit(*list.Get()));
        }
        const auto buffer = [&](UINT64 size, const wchar_t* name) {
            bytes += size;
            return context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        };
        lobes = buffer(12 * 16, L"Sky light for probes, in work");
        distant = buffer(6 * 16, L"Sky light for probes");
        tables(gpu);

        // The picture on the far plane, where nothing wrote depth. The stars are added to it.
        const D3D12_DESCRIPTOR_RANGE pictures{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, SRVS, 1, 0, 0};
        D3D12_ROOT_PARAMETER reversed{};
        reversed.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        reversed.Constants = {1, 0, 1};
        const std::array sees{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2), table(pictures),
                              descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3)};
        pictureRoot = signature(gpu, sees, samplers(true));
        const Shader vs(directory / "open-sky-vs.dxil"), ps(directory / "open-sky-ps.dxil"), starVs(directory / "open-sky-stars-vs.dxil"),
            starPs(directory / "open-sky-stars-ps.dxil");
        auto picture = screen(*pictureRoot.Get(), vs, ps), spots = screen(*pictureRoot.Get(), starVs, starPs);
        adding(spots);
        for (const unsigned count : samples)
            for (auto [desc, to] : {std::pair{&picture, &paints}, std::pair{&spots, &stars}}) {
                desc->SampleDesc.Count = count;
                desc->RasterizerState.MultisampleEnable = count > 1;
                (*to)[count == 4] = build(context, *desc);
            }
        // The clouds over all that, and lightning over them.
        auto air = descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 8);
        air.Descriptor.RegisterSpace = 1;
        const D3D12_DESCRIPTOR_RANGE clouded{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 1, 0, 0}, held{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 1, 0, 0};
        const std::array lays{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2),
                              descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3), table(clouded), air},
            casts{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2),
                  descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3), table(held), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3)};
        overRoot = signature(gpu, lays, samplers(true));
        boltRoot = signature(gpu, casts, samplers(true));
        covers = std::make_shared<Covers>();
        cover = [to = covers, over = overRoot, bolt = boltRoot, counts = std::vector<unsigned>(samples), folder = directory, backwards](ID3D12Device& device) {
            makeCovers(device, folder, *over.Get(), *bolt.Get(), counts, backwards, *to);
        };
        for (const auto& program : detail::clouds::programs) // A game that forgot to stage them hears it now, not with its first cloud.
            if (std::string name = std::string(program.name) + ".dxil"; !std::filesystem::exists(directory / name))
                throw std::runtime_error("Missing or invalid DXIL file: " + name);
        graph.give(detail::CLOUD_THROUGH, {through});
        graph.give(detail::CLOUD_VIEW, {view});
        graph.give(detail::CLOUD_HAZE, {haze});
        work.clouds = detail::CloudWork(1 + unsigned(maxTargets));
        work.track = detail::SkyTrack(1 + unsigned(maxTargets));
        blank = first = true;
    }
    [[nodiscard]] bool ready() const { return shown != nullptr; }
    // The atlas that surfaces read while the sky is on.
    void views(ID3D12Device& gpu, const Descriptors& table) const {
        if (ready())
            gpu.CreateShaderResourceView(shown.Get(), nullptr, table.cpu(srv));
    }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then
    // the light from everywhere in the unit of the scene, plain and for fog. A copy source after encode().
    [[nodiscard]] ID3D12Resource& shares() const { return *distant.Get(); }
    static constexpr UINT64 EVERYWHERE = 64, FOG = 80;
    // The atlas holds light times this.
    [[nodiscard]] float scale() const { return work.stored; }
    [[nodiscard]] std::uint64_t memory() const { return bytes + graph.memory(); }
    // The light of a flash at this moment around the camera, from everywhere, for drops. Fog, smoke and haze have it in shares().
    [[nodiscard]] glm::vec3 lightning() const { return work.lightning(); }
    // A bolt may strike at any moment.
    [[nodiscard]] bool mayFlash() const { return work.clouds.mayFlash; }
    // The channel of a bolt below the cloud.
    [[nodiscard]] detail::FlashHead strike() const { return detail::flashHead(work.clouds.lightning); }
    // The map of what the clouds leave of the sun, as fog.slang reads it, or nothing without clouds. Compute programs
    // and copies can read it after encode().
    [[nodiscard]] ID3D12Resource* shadow() const { return work.clouds.on ? graph.buffer(detail::CLOUD_SHADOW).resource.Get() : nullptr; }
    // This view has clouds of its own, which over() draws after its surfaces.
    [[nodiscard]] bool marched() const { return work.clouds.marched; }
    [[nodiscard]] glm::vec2 carried() const { return work.clouds.carried(); }
    // Clouds are in the picture, also those that the game took away a moment ago.
    [[nodiscard]] bool cloudy() const { return work.clouds.on; }
    // Clouds are wanted, and what draws them is still on its way.
    [[nodiscard]] bool waits() const { return work.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const { return work.clouds.arrives(slot); }
    [[nodiscard]] std::string fault() const { return !waits() ? std::string() : graph.fault().empty() ? why : graph.fault(); }
    [[nodiscard]] unsigned age() const { return work.track.age(); }
    using CloudInputs = upscaling::CloudInputs<ID3D12Resource*, GpuAddress>;
    [[nodiscard]] CloudInputs cloudInputs() const {
        const auto& c = work.clouds;
        CloudInputs in;
        if (!c.on || !c.own || c.high == detail::CLOUD_NOTHING) return in;
        in.active = true; in.sky = frames; in.high = &c.highConstants; in.used = glm::vec2(c.over.used);
        const std::array<std::uint32_t, CloudInputs::count> ids{c.high, detail::HIGH_AIR, detail::HIGH_FIBRES,
            detail::HIGH_CELLS, detail::HIGH_WIDE, detail::HIGH_OPTICS};
        for (unsigned i = 0; i != ids.size(); ++i) in.images[i] = graph.image(ids[i]).resource.Get();
        return in;
    }
    void release(unsigned slot) {
        work.release(slot);
        graph.release(slot);
    }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(Context& context, unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) {
        before.work = work, before.galaxy = galaxy, before.size = galaxySize, before.newest = newest, before.blank = blank, before.first = first;
        graph.next(*effects);
        current = slot;
        schedule.plan(work, slot, sky, camera, in, newest, blank, [&] { return want(context); });
    }

    // The frame of plan() never reached the graphics card, and nothing is on its way any more. The sky goes on from the one before.
    void lost(ID3D12Device& gpu) {
        work = before.work, newest = before.newest, blank = before.blank, first = before.first;
        if (before.galaxy && galaxy != before.galaxy)
            milkyWay(gpu, before.galaxy, before.size);
        graph.lost();
    }

    // First in the frame of a view: whatever else reads the light of the sky comes after it. The caller binds its own
    // heap again. `owner`: the command slot, whose upload is free again.
    void encode(Context& context, List& list, const void* owner) {
        const auto& now = work.now;
        const auto& shine = now.shine;
        auto& upload = uploads[owner];
        if (!upload)
            upload = context.buffer(OVER + STEP + CONSTANT_REACH, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Sky constants");
        {
            const Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), &now.frame, sizeof(now.frame));
            for (std::size_t i = 0; i < work.light.size(); ++i)
                std::memcpy(mapped.data() + STEPS + i * STEP, &work.light[i], sizeof(work.light[i]));
            std::memcpy(mapped.data() + OVER, &work.clouds.over, sizeof(work.clouds.over));
        }
        frames = upload->GetGPUVirtualAddress();
        const TimedPass pass(list, "Open sky");
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        const auto with = [&](bool turnsFirst) {
            list.SetDescriptorHeaps(1, heaps);
            list.SetComputeRootSignature(roots[turnsFirst].Get());
            list.SetComputeRootConstantBufferView(0, frames);
        };
        with(false);
        const auto run = [&](const Pipeline& program, UINT at, glm::uvec3 groups) {
            list.SetPipelineState(program.Get());
            list.SetComputeRootDescriptorTable(2, heap.gpu(at * PER_TABLE));
            list.SetComputeRootDescriptorTable(3, heap.gpu(at * PER_TABLE + SRVS));
            list.Dispatch(groups.x, groups.y, groups.z);
        };
        const auto step = [&](const Pipeline& program, UINT at, UINT which, glm::uvec3 groups) {
            list.SetComputeRootConstantBufferView(1, frames + STEPS + which * STEP);
            run(program, at, groups);
        };
        const auto turn = [&](std::initializer_list<ID3D12Resource*> which, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            for (auto* r : which)
                barrier(*r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to);
            flush(list);
        };
        const auto turnLevel = [&](UINT level, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            for (UINT face = 0; face < 6; ++face)
                barrier(*whole.Get(), level + face * detail::skyCubeLevels, from, to);
            flush(list);
        };
        using passes::sky::Air;
        using passes::sky::Light;
        for (const auto& op : schedule.atmosphere()) {
            switch (op.pass) {
            case Air::through:
                turn({through.Get()}, READS, WRITES);
                run(runs.through, THROUGH, op.groups);
                turn({through.Get()}, WRITES, READS);
                break;
            case Air::scatter:
                turn({again[op.target].Get()}, READS, WRITES);
                // The first dispatch reads zeros instead of an uninitialized block.
                run(runs.again, first ? AGAIN_FIRST : AGAIN + op.source, op.groups);
                turn({again[op.target].Get()}, WRITES, READS);
                first = false;
                break;
            case Air::galaxy:
                if (galaxySize != now.galaxy) {
                    if (galaxy)
                        context.drain(); // A submitted frame may still read the old picture.
                    milkyWay(*context.gpu.Get(), texture(context, now.galaxy, 1, 1, L"Milky way", DXGI_FORMAT_R8G8B8A8_UNORM), now.galaxy);
                }
                turn({galaxy.Get()}, READS, WRITES);
                run(runs.galaxy, GALAXY, op.groups);
                turn({galaxy.Get()}, WRITES, READS);
                break;
            case Air::view:
                turn({view.Get(), haze.Get()}, READS, WRITES);
                run(runs.view, VIEW + op.source, op.groups);
                turn({view.Get(), haze.Get()}, WRITES, READS);
                break;
            }
        }
        newest = schedule.newest();
        const auto& clouds = work.clouds;
        graph.give(detail::CLOUD_AGAIN, {again[newest]});
        graph.begin(*effects, current, clouds.items, clouds.list);
        board = &boards[owner], drawn = 0;
        if (clouds.on && !board->count())
            board->create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DRAWS * SRVS);
        if (!clouds.list.before.empty()) { // The maps are made before there is anything to show.
            EffectContext::Recorder recorder(list, *effects);
            graph.run(*effects, recorder, clouds.list.before, "Clouds and their light");
            with(false);
        } else if (!clouds.on && !clouds.items[detail::CLOUD_WHOLE].wanted()) {
            followed = {}; // No frame has read these for a long time.
        }
        // Buffers are back in the common state at the start of each list.
        constexpr auto common = D3D12_RESOURCE_STATE_COMMON, compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (!shine.whole)
            turn({lobes.Get()}, common, compute);
        for (const auto& op : schedule.lighting()) {
            switch (op.pass) {
            case Light::table:
                if (op.first)
                    turn({atlases[0].Get(), atlases[1].Get(), atlases[2].Get()}, READS, WRITES);
                step(runs.table, TILE + op.output, op.snapshot, op.groups);
                if (op.last) {
                    turn({atlases[0].Get(), atlases[1].Get(), atlases[2].Get()}, WRITES, READS);
                    blank = false;
                }
                break;
            case Light::whole: {
                with(true);
                turnLevel(0, READS, WRITES);
                const UINT at = WHOLE + (galaxy ? WHOLES : 0) + (clouds.on ? 1 + clouds.whole[1] - detail::CLOUD_WHOLE : 0);
                if (clouds.on)
                    follow(context);
                step(runs.whole, at, op.snapshot, op.groups);
                turnLevel(0, WRITES, READS);
                with(false);
                break;
            }
            case Light::smaller:
                turnLevel(op.output, READS, WRITES);
                run(runs.smaller, SMALLER + op.input, op.groups);
                turnLevel(op.output, WRITES, READS);
                break;
            case Light::tile:
                if (op.first)
                    turn({atlases[op.output].Get()}, READS, WRITES);
                step(runs.tile, TILE + op.output, op.snapshot, op.groups);
                if (op.last)
                    turn({atlases[op.output].Get()}, WRITES, READS);
                break;
            case Light::lobes:
                turn({lobes.Get()}, common, WRITES);
                step(runs.lobes, LOBES, op.snapshot, op.groups);
                turn({lobes.Get()}, WRITES, compute);
                break;
            case Light::blend:
                turn({shown.Get()}, READS, WRITES);
                step(runs.blend, BLEND + 3 * shine.older + shine.newer, op.snapshot, op.groups);
                turn({shown.Get()}, WRITES, READS);
                break;
            case Light::shine:
                turn({distant.Get()}, common, WRITES);
                step(runs.shine, SHINE, op.snapshot, op.groups);
                turn({distant.Get()}, WRITES, D3D12_RESOURCE_STATE_COPY_SOURCE);
                break;
            }
        }
    }
    // The clear air of the view that encode() started, behind the froxels of `air`, which is open for unordered writes.
    // The caller binds its own heap again.
    void farAir(Context& context, List& list, ID3D12Resource& air, const detail::AirTable& table, const void* owner) {
        auto& upload = farUploads[owner];
        if (!upload)
            upload = context.buffer(sizeof(detail::AirFarFrame) + CONSTANT_REACH, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Far air constants");
        {
            const auto frame = detail::airFarFrame(table);
            const Mapping mapped(*upload.Get());
            std::memcpy(mapped.data(), &frame, sizeof(frame));
        }
        if (volume.Get() != &air) { // The device was idle when it grew, so no list still reads the old descriptors.
            volume = &air;
            for (const UINT at : {FAR_AIR, FAR_AIR + 1})
                writeBuffer(*context.gpu.Get(), at, air, UINT(air.GetDesc().Width / 8), 8);
        }
        const TimedPass pass(list, "Far air");
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(roots[0].Get());
        list.SetComputeRootConstantBufferView(0, frames);
        list.SetComputeRootConstantBufferView(1, upload->GetGPUVirtualAddress());
        list.SetComputeRootDescriptorTable(2, heap.gpu((FAR_AIR + newest) * PER_TABLE));
        list.SetComputeRootDescriptorTable(3, heap.gpu((FAR_AIR + newest) * PER_TABLE + SRVS));
        list.SetPipelineState(runs.air.Get());
        list.Dispatch(detail::airAcross / 8, detail::airAcross / 8, 1);
    }
    // After the opaque draws, with the targets of the scene set. `frame`: the constants of the scene. The caller binds
    // its own heap and root signature again. `plain`: a view that has no clouds of its own, such as the one in a mirror,
    // shows those of the whole sky.
    void draw(List& list, GpuAddress frame, unsigned samples, bool reversed, bool plain) {
        const auto& clouds = work.clouds;
        const bool own = clouds.on && clouds.own && !plain;
        ID3D12DescriptorHeap* heaps[] = {own ? board->get() : heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(pictureRoot.Get());
        list.SetGraphicsRootConstantBufferView(0, frame);
        list.SetGraphicsRoot32BitConstant(1, reversed, 0);
        list.SetGraphicsRootConstantBufferView(2, frames);
        list.SetGraphicsRootDescriptorTable(3, own ? seen({{through}, {view}, {haze}, {galaxy}, cloud(clouds.high), cloud(clouds.shafts)})
                                                   : heap.gpu((galaxy ? NIGHT : DAY) * PER_TABLE));
        list.SetGraphicsRootConstantBufferView(4, frames + OVER);
        list.SetPipelineState(paints[samples == 4].Get());
        list.DrawInstanced(3, 1, 0, 0);
        if (work.stars) {
            list.SetPipelineState(stars[samples == 4].Get());
            list.DrawInstanced(3, work.stars, 0, 0);
        }
        if (clouds.on && !own) {
            layer(list, frame, 0, reversed, seen({cloud(clouds.whole[0]), cloud(clouds.whole[1])}));
            list.SetPipelineState(covers->wholes[samples == 4].Get());
            list.DrawInstanced(3, 1, 0, 0);
        }
    }
    struct Scene {
        ID3D12Resource* depth = nullptr;                     // Written now. Left so.
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> colors{}; // Render targets now. Left so.
        GpuAddress frame = 0, air = 0;
        unsigned samples = 1;
        bool reversed = false;
    };
    // The clouds of this view, once its surfaces have written their depth. The viewport stays. The caller binds its own
    // targets, heap and root signature again.
    void over(Context& context, List& list, const Scene& scene, const void* owner) {
        const auto& clouds = work.clouds;
        const bool many = scene.samples == 4;
        const auto z = EffectContext::depth(*scene.depth);
        graph.give(detail::CLOUD_DEPTH, z);
        auto& surfaces = depths[owner];
        if (!surfaces.count())
            surfaces.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{DEPTH_FORMAT, many ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D,
                                          D3D12_DSV_FLAG_READ_ONLY_DEPTH, {}};
        context.gpu->CreateDepthStencilView(scene.depth, &dsv, surfaces.cpu(0));
        constexpr auto reads = READS | D3D12_RESOURCE_STATE_DEPTH_READ;
        transition(list, *scene.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, reads);
        {
            EffectContext::Recorder recorder(list, *effects);
            graph.run(*effects, recorder, clouds.list.after, "Clouds");
        }
        const TimedPass pass(list, "Clouds over the view");
        ID3D12DescriptorHeap* heaps[] = {board->get()};
        list.SetDescriptorHeaps(1, heaps);
        const auto tested = surfaces.cpu(0);
        list.OMSetRenderTargets(UINT(scene.colors.size()), scene.colors.data(), FALSE, &tested);
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        layer(list, scene.frame, scene.air, scene.reversed,
              seen({cloud(clouds.picture[0]), cloud(clouds.distances[0]), z, cloud(clouds.picture[1]), cloud(clouds.distances[1])}));
        for (const auto* program : {&covers->planes, &covers->nears}) {
            list.SetPipelineState((*program)[many].Get());
            list.DrawInstanced(3, 1, 0, 0);
        }
        auto& pieces = channels[owner];
        if (clouds.mayFlash && !pieces) { // Before the first bolt, which must not wait.
            constexpr UINT64 size = detail::boltMost * sizeof(detail::BoltPiece);
            pieces = context.buffer(size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Lightning");
            bytes += size;
        }
        if (!clouds.bolts.empty()) {
            {
                const Mapping mapped(*pieces.Get());
                std::memcpy(mapped.data(), clouds.bolts.data(), clouds.bolts.size() * sizeof(detail::BoltPiece));
            }
            list.SetGraphicsRootSignature(boltRoot.Get());
            list.SetPipelineState(covers->flashes[many].Get());
            list.SetGraphicsRootConstantBufferView(0, scene.frame);
            list.SetGraphicsRoot32BitConstant(1, scene.reversed, 0);
            list.SetGraphicsRootConstantBufferView(2, frames);
            list.SetGraphicsRootConstantBufferView(3, frames + OVER);
            list.SetGraphicsRootDescriptorTable(4, seen({cloud(clouds.picture[clouds.flashes]), cloud(clouds.distances[clouds.flashes])}));
            list.SetGraphicsRootShaderResourceView(5, pieces->GetGPUVirtualAddress());
            list.DrawInstanced(6, UINT(clouds.bolts.size()), 0, 0);
        }
        transition(list, *scene.depth, reads, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    // The programs of the clouds and what draws them, made beside the frames the first time that something needs them.
    [[nodiscard]] bool want(Context& context) {
        if (cover)
            coming = std::async(std::launch::async, [device = context.gpu, make = std::exchange(cover, nullptr)] {
                try {
                    make(*device.Get());
                } catch (const std::exception& e) { // The sky goes on without them and says why.
                    return std::string(e.what());
                }
                return std::string();
            });
        const bool made = graph.want(*effects);
        if (coming.valid() && coming.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            why = coming.get();
            context.diagnostics();
        }
        return made && !coming.valid() && why.empty();
    }
    [[nodiscard]] EffectContext::Source cloud(std::uint32_t id) const { return graph.source(*effects, id); }
    // A table for a draw of this view: its first descriptors read these. No list that is on its way reads it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE seen(std::initializer_list<EffectContext::Source> each) {
        if (drawn == DRAWS)
            throw std::logic_error("The sky has no room for another table of descriptors");
        const UINT at = drawn++ * SRVS;
        for (UINT i = 0; i < SRVS; ++i)
            effects->show(i < each.size() ? each.begin()[i] : EffectContext::Source(), board->cpu(at + i));
        return board->gpu(at);
    }
    // Adds to what is there and leaves the motion alone.
    static void adding(D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& adds = desc.BlendState.RenderTarget[0];
        adds.BlendEnable = TRUE;
        adds.SrcBlend = adds.DestBlend = adds.DestBlendAlpha = D3D12_BLEND_ONE;
        adds.SrcBlendAlpha = D3D12_BLEND_ZERO;
        adds.BlendOp = adds.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
    }
    // Colour and motion, tested against a depth that stays.
    static D3D12_GRAPHICS_PIPELINE_STATE_DESC screen(ID3D12RootSignature& root, const Shader& vertex, const Shader& pixel) {
        auto desc = graphics(&root, vertex, pixel.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
        return desc;
    }
    // What draws the clouds and lightning over a picture, for 1 and 4 samples. Only a sky with clouds needs it, so it
    // comes with their programs, from their thread.
    struct Covers {
        std::array<Pipeline, 2> wholes, planes, nears, flashes;
    };
    static void makeCovers(ID3D12Device& device, const std::filesystem::path& folder, ID3D12RootSignature& over, ID3D12RootSignature& bolt,
                           std::span<const unsigned> counts, bool backwards, Covers& to) {
        const Shader vs(folder / "open-sky-vs.dxil"), boltVs(folder / "open-sky-bolts-vs.dxil"), boltPs(folder / "open-sky-bolts-ps.dxil");
        const auto make = [&](std::array<Pipeline, 2>& made, unsigned count, D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const char* name) {
            desc.SampleDesc.Count = count;
            desc.RasterizerState.MultisampleEnable = count > 1;
            if (const HRESULT hr = device.CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&made[count == 4])); FAILED(hr))
                throw std::runtime_error(std::format("open-sky-{}: 0x{:08X}", name, static_cast<unsigned>(hr)));
        };
        const auto lay = [&](std::array<Pipeline, 2>& made, unsigned count, const char* name, D3D12_COMPARISON_FUNC where, bool moves) {
            const Shader paint(folder / (std::string("open-sky-") + name + ".dxil"));
            auto desc = screen(over, vs, paint);
            desc.DepthStencilState.DepthFunc = where;
            desc.BlendState.IndependentBlendEnable = TRUE;
            auto& blend = desc.BlendState.RenderTarget[0]; // What is there already counts by their alpha.
            blend.BlendEnable = TRUE;
            blend.SrcBlend = blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_SRC_ALPHA;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            if (!moves)
                desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            make(made, count, desc, name);
        };
        for (const unsigned count : counts) {
            lay(to.wholes, count, "over-whole", D3D12_COMPARISON_FUNC_EQUAL, false);
            lay(to.planes, count, "over-plane", D3D12_COMPARISON_FUNC_EQUAL, true);
            lay(to.nears, count, count == 4 ? "over-near-many" : "over-near", D3D12_COMPARISON_FUNC_NOT_EQUAL, false);
            // Lines of light, tested against the scene.
            auto lines = screen(bolt, boltVs, boltPs);
            adding(lines);
            lines.DepthStencilState.DepthFunc = backwards ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_LESS_EQUAL;
            make(to.flashes, count, lines, "bolts");
        }
    }
    // Descriptor tables, one for each use of a program. Two where a program reads one of the two textures in `again`.
    static constexpr UINT THROUGH = 0, AGAIN = 1, AGAIN_FIRST = AGAIN + 2, VIEW = AGAIN_FIRST + 1, FAR_AIR = VIEW + 2, GALAXY = FAR_AIR + 2,
                          // Without clouds and with each of their three pictures, before there is a milky way and after.
                          WHOLES = 4, WHOLE = GALAXY + 1, SMALLER = WHOLE + 2 * WHOLES, TILE = SMALLER + detail::skyCubeLevels - 1, LOBES = TILE + 3,
                          BLEND = LOBES + 1, SHINE = BLEND + 9, DAY = SHINE + 1, NIGHT = DAY + 1, TABLES = NIGHT + 1;
    static constexpr UINT SRVS = 6, UAVS = 2, PER_TABLE = SRVS + UAVS;
    static constexpr UINT DRAWS = 5; // Tables for the view, its mirrors, what lies over it and lightning.
    static constexpr UINT64 STEP = 256, STEPS = (sizeof(detail::SkyFrame) + 255) / 256 * 256, // Where the steps begin.
        OVER = STEPS + STEP * detail::SkyWork::STEPS;

    // Without `air` the programs that read it must not run.
    void layer(List& list, GpuAddress frame, GpuAddress air, bool reversed, D3D12_GPU_DESCRIPTOR_HANDLE pictures) const {
        ID3D12DescriptorHeap* heaps[] = {board->get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(overRoot.Get());
        list.SetGraphicsRootConstantBufferView(0, frame);
        list.SetGraphicsRoot32BitConstant(1, reversed, 0);
        list.SetGraphicsRootConstantBufferView(2, frames);
        list.SetGraphicsRootConstantBufferView(3, frames + OVER);
        list.SetGraphicsRootDescriptorTable(4, pictures);
        list.SetGraphicsRootShaderResourceView(5, air ? air : frame);
    }
    // The tables of the whole sky with each of the three pictures of the clouds, and the one before it, from which it takes over.
    // All three are made together, so no table that a frame may still read is written later.
    void follow(Context& context) {
        const auto picture = [&](UINT i) { return graph.image(detail::CLOUD_WHOLE + i).resource.Get(); };
        if (followed[0].Get() == picture(0))
            return;
        if (followed[0])
            context.drain();
        for (UINT i = 0; i < 3; ++i) {
            followed[i] = picture(i);
            for (const UINT night : {0u, WHOLES}) {
                context.gpu->CreateShaderResourceView(picture(i), nullptr, heap.cpu((WHOLE + night + 1 + i) * PER_TABLE + 3));
                context.gpu->CreateShaderResourceView(picture((i + 2) % 3), nullptr, heap.cpu((WHOLE + night + 1 + i) * PER_TABLE + 4));
            }
        }
    }

    void milkyWay(ID3D12Device& gpu, Resource picture, glm::uvec2 size) {
        bytes += 4ull * size.x * size.y - 4ull * galaxySize.x * galaxySize.y;
        galaxy = std::move(picture), galaxySize = size;
        gpu.CreateUnorderedAccessView(galaxy.Get(), nullptr, nullptr, heap.cpu(GALAXY * PER_TABLE + SRVS));
        gpu.CreateShaderResourceView(galaxy.Get(), nullptr, heap.cpu(NIGHT * PER_TABLE + 3));
        for (UINT i = 0; i < WHOLES; ++i)
            gpu.CreateShaderResourceView(galaxy.Get(), nullptr, heap.cpu((WHOLE + WHOLES + i) * PER_TABLE + 5));
    }

    // Nothing here is ever made again, so each table is written once. Only that of the far air follows its volume.
    void tables(ID3D12Device& gpu) {
        heap.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, TABLES * PER_TABLE);
        D3D12_SHADER_RESOURCE_VIEW_DESC none{HDR_FORMAT, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
        none.Texture2D.MipLevels = 1;
        const D3D12_UNORDERED_ACCESS_VIEW_DESC nowhere{HDR_FORMAT, D3D12_UAV_DIMENSION_TEXTURE2D, {}};
        for (UINT i = 0; i < TABLES; ++i) {
            for (UINT k = 0; k < SRVS; ++k)
                gpu.CreateShaderResourceView(nullptr, &none, heap.cpu(i * PER_TABLE + k));
            for (UINT k = 0; k < UAVS; ++k)
                gpu.CreateUnorderedAccessView(nullptr, nullptr, &nowhere, heap.cpu(i * PER_TABLE + SRVS + k));
        }
        const auto read = [&](UINT at, std::initializer_list<ID3D12Resource*> each) {
            for (UINT place = at * PER_TABLE; auto* r : each)
                gpu.CreateShaderResourceView(r, nullptr, heap.cpu(place++));
        };
        const auto write = [&](UINT at, std::initializer_list<ID3D12Resource*> each) {
            for (UINT place = at * PER_TABLE + SRVS; auto* r : each)
                gpu.CreateUnorderedAccessView(r, nullptr, nullptr, heap.cpu(place++));
        };
        const auto readLevel = [&](UINT at, UINT level) {
            D3D12_SHADER_RESOURCE_VIEW_DESC desc{HDR_FORMAT, D3D12_SRV_DIMENSION_TEXTURE2DARRAY, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
            desc.Texture2DArray = {level, 1, 0, 6, 0, 0};
            gpu.CreateShaderResourceView(whole.Get(), &desc, heap.cpu(at * PER_TABLE));
        };
        const auto writeLevel = [&](UINT at, UINT level) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC desc{HDR_FORMAT, D3D12_UAV_DIMENSION_TEXTURE2DARRAY, {}};
            desc.Texture2DArray = {level, 0, 6, 0};
            gpu.CreateUnorderedAccessView(whole.Get(), nullptr, &desc, heap.cpu(at * PER_TABLE + SRVS));
        };
        write(THROUGH, {through.Get()});
        read(AGAIN_FIRST, {through.Get()}); // The result of the last turn stays a null descriptor, which reads zero.
        write(AGAIN_FIRST, {again[1].Get()});
        for (UINT i = 0; i < 2; ++i) {
            read(AGAIN + i, {through.Get(), again[i].Get()});
            write(AGAIN + i, {again[1 - i].Get()});
            read(VIEW + i, {through.Get(), again[i].Get()});
            write(VIEW + i, {view.Get(), haze.Get()});
            read(FAR_AIR + i, {through.Get(), again[i].Get()});
        }
        for (UINT at = WHOLE; at < SMALLER; ++at) {
            read(at, {view.Get(), haze.Get(), through.Get()});
            writeLevel(at, 0);
        }
        followed = {};
        for (UINT level = 1; level < detail::skyCubeLevels; ++level) {
            readLevel(SMALLER + level - 1, level - 1);
            writeLevel(SMALLER + level - 1, level);
        }
        for (UINT i = 0; i < 3; ++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC cube{HDR_FORMAT, D3D12_SRV_DIMENSION_TEXTURECUBE, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
            cube.TextureCube = {0, detail::skyCubeLevels, 0};
            gpu.CreateShaderResourceView(whole.Get(), &cube, heap.cpu((TILE + i) * PER_TABLE));
            write(TILE + i, {atlases[i].Get()});
            for (UINT k = 0; k < 3; ++k) {
                read(BLEND + 3 * i + k, {atlases[i].Get(), atlases[k].Get()});
                write(BLEND + 3 * i + k, {shown.Get()});
            }
        }
        readLevel(LOBES, 4);
        writeBuffer(gpu, LOBES, *lobes.Get(), 12, 16);
        D3D12_SHADER_RESOURCE_VIEW_DESC values{DXGI_FORMAT_UNKNOWN, D3D12_SRV_DIMENSION_BUFFER, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
        values.Buffer = {0, 12, 16, D3D12_BUFFER_SRV_FLAG_NONE};
        gpu.CreateShaderResourceView(lobes.Get(), &values, heap.cpu(SHINE * PER_TABLE));
        writeBuffer(gpu, SHINE, *distant.Get(), 6, 16);
        for (const UINT at : {DAY, NIGHT})
            read(at, {through.Get(), view.Get(), haze.Get()});
    }
    void writeBuffer(ID3D12Device& gpu, UINT at, ID3D12Resource& r, UINT count, UINT stride) const {
        D3D12_UNORDERED_ACCESS_VIEW_DESC desc{DXGI_FORMAT_UNKNOWN, D3D12_UAV_DIMENSION_BUFFER, {}};
        desc.Buffer = {0, count, stride, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        gpu.CreateUnorderedAccessView(&r, nullptr, &desc, heap.cpu(at * PER_TABLE + SRVS));
    }
    Resource texture(Context& context, glm::uvec2 size, UINT levels, UINT layers, const wchar_t* name, DXGI_FORMAT format = HDR_FORMAT) {
        for (UINT level = 0; level < levels && format == HDR_FORMAT; ++level) // milkyWay() counts the other one.
            bytes += 8ull * std::max(1u, size.x >> level) * std::max(1u, size.y >> level) * layers;
        return context.create(imageDesc(size.x, size.y, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, UINT16(levels), UINT16(layers)),
                              READS, D3D12_HEAP_TYPE_DEFAULT, name);
    }
    void barrier(ID3D12Resource& r, UINT part, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {&r, part, from, to};
        waiting.push_back(b);
    }
    void flush(List& list) {
        list.ResourceBarrier(UINT(waiting.size()), waiting.data());
        waiting.clear();
    }

    std::array<ComPtr<ID3D12RootSignature>, 2> roots;
    ComPtr<ID3D12RootSignature> pictureRoot, overRoot, boltRoot;
    struct {
        Pipeline through, again, view, galaxy, air, whole, smaller, tile, table, lobes, blend, shine;
    } runs;
    std::array<Pipeline, 2> paints, stars; // For 1 and 4 samples.
    std::shared_ptr<Covers> covers;
    std::function<void(ID3D12Device&)> cover; // Makes them, once.
    std::future<std::string> coming;          // Says what went wrong.
    std::string why;                          // They never come.
    EffectContext* effects = nullptr;
    passes::sky::Graph<EffectContext> graph{detail::clouds::programs, detail::CLOUD_GIVEN};
    std::unordered_map<const void*, Descriptors> boards; // What the draws of a command slot read.
    Descriptors* board = nullptr;                        // The one that records.
    UINT drawn = 0;                                       // Tables of it that have been used.
    std::array<Resource, 3> followed; // Pictures of the clouds in the tables of the whole sky.
    std::unordered_map<const void*, Descriptors> depths;
    Descriptors heap;
    Resource through, view, haze, whole, shown, galaxy, lobes, distant;
    glm::uvec2 galaxySize{0}; // Texels of the milky way, once it has its texture.
    std::array<Resource, 2> again; // Each comes from the other.
    std::array<Resource, 3> atlases;
    Resource volume; // The one in the tables of the far air. Held, so that a new one never has its address.
    std::unordered_map<const void*, Resource> uploads, farUploads, channels; // The last one holds the pieces of a bolt.
    std::vector<D3D12_RESOURCE_BARRIER> waiting;
    detail::SkyWork work;
    passes::sky::Schedule schedule;
    GpuAddress frames = 0; // The constants of the view being recorded.
    std::uint64_t bytes = 0;
    unsigned tile = 0, newest = 0, current = 0; // The last one: the view of this frame.
    bool blank = false; // The atlases have no table yet.
    bool first = false; // Repeated scattering has never been worked out.
    struct {
        detail::SkyWork work;
        Resource galaxy;
        glm::uvec2 size{0};
        unsigned newest = 0;
        bool blank = false, first = false;
    } before; // All that a frame notes, as it was when the frame was planned.
};

} // namespace engine::gpu::d3d12
