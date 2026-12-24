#pragma once
// Quality::virtualGeometry on D3D12: the meshes on the graphics card and the compute passes that pick what a
// frame draws. Lists: ../clusters.hpp. Programs: ../shaders/clusters.slang. Mirrors webgpu/clusters.hpp.

#include "../clusters.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <string>

namespace engine::gpu::d3d12 {

class ClusterPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    void create(Context& context, const std::filesystem::path& directory, bool four) {
        const D3D12_DESCRIPTOR_RANGE images{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 6, 0, 0};
        std::vector<D3D12_ROOT_PARAMETER> params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        auto& level = params.emplace_back();
        level.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        level.Constants = {1, 0, 4};
        for (UINT i = 0; i < 6; ++i)
            params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, i));
        params.push_back(table(images));
        for (UINT i = 0; i < 6; ++i)
            params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, i));
        params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 7));
        root = signature(*context.gpu.Get(), params, {});
        const auto program = [&](const char* name) {
            const Shader code(directory / ("cluster-" + std::string(name) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = root.Get();
            compute.CS = code.code();
            return build(context, compute, "Create virtual geometry");
        };
        records = program("records"), groups = program("groups"), later = program("later");
        step = program("step"), plan = program("plan"), next = program("again"), retry = program("retry"), bins = program("bins");
        write = program("indices"), draws = program("draws"), reduce = program("reduce"), first[0] = program("depth");
        if (four)
            first[1] = program("depth4");
        const auto argument = [&](D3D12_INDIRECT_ARGUMENT_TYPE type, UINT stride) {
            D3D12_INDIRECT_ARGUMENT_DESC what{};
            what.Type = type;
            const D3D12_COMMAND_SIGNATURE_DESC desc{stride, 1, &what, 0};
            ComPtr<ID3D12CommandSignature> made;
            check(context.gpu->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&made)), "Create an indirect call");
            return made;
        };
        dispatch = argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof(D3D12_DISPATCH_ARGUMENTS));
        indexed = argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    [[nodiscard]] const clusters::Room& lists() const { return room; }
    // The most objects of a first queue.
    [[nodiscard]] unsigned queue() const { return clusters::Room(growth.most).queue; }
    // Without the clusters themselves.
    [[nodiscard]] UINT64 bytes() const {
        UINT64 sum = 0;
        for (auto* r : {tree.Get(), counters.Get(), items.Get(), drawn.Get(), args.Get(), indices.Get()})
            sum += r ? r->GetDesc().Width : 0;
        for (const auto& eye : eyes)
            sum += eye.pyramid ? eye.pyramid->GetDesc().Width : 0;
        return sum;
    }

    // Upload what changed and the lists of this frame. The flight is idle. `constants` has its views. Every buffer
    // starts the list in COMMON.
    void begin(Context& context, List& list, UINT slot, UINT flight, clusters::Store& store, const clusters::Lists& lists,
               clusters::Constants& constants, glm::uvec2 pixels, unsigned samples, bool reversed, bool cut) {
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        if (now.results) {
            const Mapping mapped(*now.results.Get(), {0, sizeof(eye.last)});
            std::memcpy(eye.last.data(), mapped.data(), sizeof(eye.last));
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                if (turn != clusters::PICTURE && !now.turns[turn].seedBytes) // It did not run.
                    eye.last[turn] = {};
        }
        now.retired.clear();
        now.turns = {};
        const bool moved = fit(context, list, now, eye, store, lists, pixels);
        if (eye.pixels != pixels) {
            const clusters::Pyramid shape(pixels);
            if (eye.pyramid)
                context.drain();
            eye.shape = shape;
            eye.pyramid = context.buffer(4ull * shape.texels, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                         L"Farthest depth", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            eye.pixels = pixels;
            cut = true;
        }
        constants.mips = eye.shape.mips;
        constants.before = std::exchange(eye.before, constants.views[0].vp);

        const auto aligned = [](UINT64 n) { return (n + 255) & ~UINT64(255); };
        const auto entryBytes = lists.entries.size() * sizeof(clusters::Entry);
        UINT64 bytes = aligned(entryBytes);
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            const auto& part = lists.parts[turn];
            lists.start(start[turn], turn, turn == clusters::PICTURE ? clusters::coarser(eye.last[turn], room, part.seeds.size()) : part.error, cut);
            bytes += aligned(sizeof(constants)) + aligned(part.seeds.size() * sizeof(glm::uvec4)) + aligned(4 * start[turn].size());
        }
        for (const auto& c : store.copies)
            bytes += aligned(c.bytes.size());
        if (!now.upload || now.upload->GetDesc().Width < bytes)
            now.upload = context.buffer((std::max)(bytes, UINT64(1) << 20), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                        L"Cluster lists");
        bool pooled = moved;
        {
            const Mapping mapped(*now.upload.Get());
            UINT64 at = 0;
            const auto put = [&](const void* from, UINT64 count, UINT64 room) {
                std::memcpy(mapped.data() + at, from, count);
                return std::exchange(at, at + aligned(room));
            };
            const auto send = [&](ID3D12Resource& to, UINT64 where, const void* from, UINT64 count) {
                if (count)
                    list.CopyBufferRegion(&to, where, now.upload.Get(), put(from, count, count), count);
            };
            for (unsigned turn = 0; turn < lists.turns(); ++turn) {
                const auto& part = lists.parts[turn];
                lists.describe(constants, turn, store, room, {glm::vec2(pixels), reversed ? 1.f : 0.f, cut ? 0.f : 1.f}, samples);
                auto& from = now.turns[turn];
                from.constants = put(&constants, offsetof(clusters::Constants, views) + part.views * sizeof(clusters::View), sizeof(constants));
                from.seedBytes = part.seeds.size() * sizeof(glm::uvec4);
                from.seeds = put(part.seeds.data(), from.seedBytes, from.seedBytes);
                from.counterBytes = 4 * start[turn].size();
                from.counters = put(start[turn].data(), from.counterBytes, from.counterBytes);
                from.steps = part.steps;
            }
            for (const auto& c : store.copies) {
                send(c.pool ? *pool.Get() : *tree.Get(), c.to, c.bytes.data(), c.bytes.size());
                pooled |= c.pool;
            }
            store.copies.clear();
            send(*tree.Get(), 0, lists.entries.data(), entryBytes);
        }
        transition(list, *tree.Get(), entryBytes ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, READABLE);
        transition(list, *pool.Get(), pooled ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, READABLE);
        transition(list, *eye.pyramid.Get(), D3D12_RESOURCE_STATE_COMMON, READABLE);
        if (!now.results)
            now.results = context.buffer(sizeof(eye.last), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Cluster counts");
        opened = false;
    }
    // Pick what a turn draws. The draws of the turn before must be in the list already. The picture is the last one.
    void pick(List& list, UINT slot, UINT flight, unsigned turn, GpuAddress instances) {
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        const auto& from = now.turns[turn];
        const auto common = D3D12_RESOURCE_STATE_COMMON;
        if (opened) {
            transition(list, *items.Get(), WRITTEN, D3D12_RESOURCE_STATE_COPY_DEST);
            transition(list, *counters.Get(), READABLE, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        if (from.seedBytes)
            list.CopyBufferRegion(items.Get(), 0, now.upload.Get(), from.seeds, from.seedBytes);
        list.CopyBufferRegion(counters.Get(), 0, now.upload.Get(), from.counters, from.counterBytes);
        transition(list, *items.Get(), from.seedBytes || opened ? D3D12_RESOURCE_STATE_COPY_DEST : common, WRITTEN);
        transition(list, *counters.Get(), D3D12_RESOURCE_STATE_COPY_DEST, WRITTEN);
        transition(list, *drawn.Get(), opened ? READABLE : common, WRITTEN);
        transition(list, *indices.Get(), opened ? D3D12_RESOURCE_STATE_INDEX_BUFFER : common, WRITTEN);
        transition(list, *args.Get(), opened ? D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT : common, WRITTEN);
        opened = true;

        bind(list, eye, now, turn, instances);
        for (unsigned t = 0; t <= clusters::RETRIES; ++t) {
            if (t)
                run(list, retry);
            for (unsigned i = 0; i < from.steps; ++i)
                walk(list);
            run(list, plan);
            indirect(list, groups, clusters::GROUP_ARGS);
        }
        finish(list);
        if (turn != clusters::PICTURE)
            report(list, now, turn);
    }

    // Between the depth of what the first round picked and the colour: look at that depth, then pick what the
    // last frame hid and this one does not. The depth is in DEPTH_WRITE and comes back in it. The caller binds
    // its descriptor heap again.
    void pickAgain(Context& context, List& list, UINT slot, UINT flight, ID3D12Resource& depth, UINT samples, GpuAddress instances) {
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        const UINT at = slot * FRAME_COUNT + flight;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples != 4)
            z.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(&depth, &z, heap.cpu(at));
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE);
        transition(list, *eye.pyramid.Get(), READABLE, WRITTEN);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        bind(list, eye, now, clusters::PICTURE, instances);
        list.SetComputeRootDescriptorTable(IMAGE, heap.gpu(at));
        list.SetPipelineState(first[samples == 4].Get());
        const auto cover = [&](unsigned level) {
            list.Dispatch((eye.shape.mips[level].y + 7) / 8, (eye.shape.mips[level].z + 7) / 8, 1);
            wrote(list, {eye.pyramid.Get()});
        };
        cover(0);
        list.SetPipelineState(reduce.Get());
        for (UINT level = 0; level + 1 < eye.shape.levels; ++level) {
            list.SetComputeRoot32BitConstant(LEVEL, level, 0);
            cover(level + 1);
        }
        transition(list, *eye.pyramid.Get(), WRITTEN, READABLE);
        transition(list, depth, READABLE, D3D12_RESOURCE_STATE_DEPTH_WRITE);

        transition(list, *counters.Get(), READABLE, WRITTEN);
        transition(list, *drawn.Get(), READABLE, WRITTEN);
        transition(list, *indices.Get(), D3D12_RESOURCE_STATE_INDEX_BUFFER, WRITTEN);
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, WRITTEN);
        for (unsigned t = 0; t <= clusters::RETRIES; ++t) {
            run(list, t ? retry : next);
            indirect(list, later, clusters::LATER_ARGS);
            indirect(list, records, clusters::RECORD_ARGS);
            for (unsigned i = 1; i < now.turns[clusters::PICTURE].steps; ++i)
                walk(list);
            run(list, plan);
            indirect(list, groups, clusters::GROUP_ARGS);
        }
        finish(list);
        report(list, now, clusters::PICTURE);
    }

    // Draw one bin with the program that is set.
    void draw(List& list, unsigned bin, unsigned allBins, clusters::Current::Rounds rounds) const {
        using enum clusters::Current::Rounds;
        for (unsigned round = rounds == second; round < (rounds == first ? 1u : 2u); ++round)
            list.ExecuteIndirect(indexed.Get(), 1, args.Get(), 4ull * (clusters::DRAW_ARGS + 5ull * (round * allBins + bin)), nullptr, 0);
    }
    [[nodiscard]] D3D12_INDEX_BUFFER_VIEW indexView() const {
        return {indices->GetGPUVirtualAddress(), UINT(indices->GetDesc().Width), DXGI_FORMAT_R32_UINT};
    }
    // Root views for the vertex programs.
    [[nodiscard]] GpuAddress drawnAddress() const { return drawn->GetGPUVirtualAddress(); }
    [[nodiscard]] GpuAddress poolAddress() const { return pool->GetGPUVirtualAddress(); }
    // The counters of the last finished frame of a view.
    [[nodiscard]] const clusters::Counts& last(UINT slot) const { return eyes[slot].last; }

  private:
    enum Root : UINT { FRAME, LEVEL, SRVS, IMAGE = SRVS + 6, UAVS, NOW = UAVS + 6 };
    static constexpr auto CALLING = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto READABLE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto WRITTEN = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    struct Source { // Of one turn, in the upload buffer.
        UINT64 constants = 0, seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0;
        unsigned steps = 0;
    };
    struct Flight {
        Resource upload, results;
        std::array<Source, clusters::TURNS> turns;
        std::vector<Resource> retired; // Read by frames up to this one.
    };
    struct Eye {
        Resource pyramid;
        clusters::Pyramid shape;
        glm::uvec2 pixels{0};
        glm::mat4 before{1};
        std::array<Flight, FRAME_COUNT> flights;
        clusters::Counts last{};
    };
    // Make the buffers as long as this frame needs. Returns whether the clusters moved to a new one, which is then
    // in COPY_DEST.
    bool fit(Context& context, List& list, Flight& now, const Eye& eye, const clusters::Store& store, const clusters::Lists& lists, glm::uvec2 pixels) {
        const auto own = [&](Resource& at, UINT64 bytes, const wchar_t* name, bool written = true) {
            if (at)
                now.retired.push_back(std::move(at));
            at = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name,
                                written ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
        };
        if (!counters) {
            own(counters, 4ull * clusters::Room::counters(), L"Cluster counters");
            own(args, 4ull * clusters::Room::arguments(), L"Cluster draws");
        }
        std::size_t seeds = 0;
        for (const auto& part : lists.parts)
            seeds = (std::max)(seeds, part.seeds.size());
        auto triangles = growth.before(indices ? room.triangles : 0, seeds, lists.detail, pixels);
        if (indices)
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                triangles = (std::max)(triangles, growth.saw(eye.last[turn], room, turn));
        if (!indices || triangles > room.triangles) {
            room = clusters::Room(triangles);
            own(items, UINT64(clusters::ITEM_BYTES) * room.items(), L"Cluster queues");
            own(drawn, UINT64(clusters::DRAWN_BYTES) * room.drawn, L"Drawn clusters");
            own(indices, 12ull * room.triangles, L"Cluster triangles");
        }
        if (!tree || tree->GetDesc().Width < store.treeBytes()) // The store sends all of it again.
            own(tree, store.treeBytes(), L"Cluster trees", false);
        const auto held = pool ? pool->GetDesc().Width : 0;
        if (held >= store.poolBytes())
            return false;
        own(pool, store.poolBytes(), L"Clusters", false);
        if (held) {
            list.CopyBufferRegion(pool.Get(), 0, now.retired.back().Get(), 0, held);
            // The copies of this frame may write over parts of it.
            transition(list, *pool.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(list, *pool.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        return held != 0;
    }
    // Keep the counters of a turn for the processor.
    void report(List& list, const Flight& now, unsigned turn) const {
        transition(list, *counters.Get(), READABLE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(now.results.Get(), 4ull * clusters::BINS * turn, counters.Get(), 0, 4 * clusters::BINS);
        transition(list, *counters.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, READABLE);
    }
    void bind(List& list, const Eye& eye, const Flight& now, unsigned turn, GpuAddress instances) const {
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(FRAME, now.upload->GetGPUVirtualAddress() + now.turns[turn].constants);
        const std::array read{instances, tree->GetGPUVirtualAddress(), pool->GetGPUVirtualAddress(), eye.pyramid->GetGPUVirtualAddress(),
                              counters->GetGPUVirtualAddress(), drawn->GetGPUVirtualAddress()};
        for (UINT i = 0; i < read.size(); ++i)
            list.SetComputeRootShaderResourceView(SRVS + i, read[i]);
        const std::array written{counters.Get(), items.Get(), drawn.Get(), args.Get(), indices.Get(), eye.pyramid.Get()};
        for (UINT i = 0; i < written.size(); ++i)
            list.SetComputeRootUnorderedAccessView(UAVS + i, written[i]->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(NOW, args->GetGPUVirtualAddress());
    }
    static void wrote(List& list, std::initializer_list<ID3D12Resource*> which) {
        std::array<D3D12_RESOURCE_BARRIER, 4> barriers{};
        UINT count = 0;
        for (auto* r : which) {
            barriers[count].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barriers[count++].UAV.pResource = r;
        }
        list.ResourceBarrier(count, barriers.data());
    }
    void run(List& list, const Pipeline& program) const {
        list.SetPipelineState(program.Get());
        list.Dispatch(1, 1, 1);
        wrote(list, {counters.Get()});
    }
    void indirect(List& list, const Pipeline& program, unsigned at) const {
        transition(list, *args.Get(), WRITTEN, CALLING);
        list.SetPipelineState(program.Get());
        list.ExecuteIndirect(dispatch.Get(), 1, args.Get(), 4ull * at, nullptr, 0);
        transition(list, *args.Get(), CALLING, WRITTEN);
        wrote(list, {counters.Get(), items.Get(), drawn.Get()});
    }
    void walk(List& list) const {
        run(list, step);
        indirect(list, records, clusters::RECORD_ARGS);
    }
    // Give every bin its triangles. Leaves the lists ready for the draws.
    void finish(List& list) const {
        run(list, bins);
        transition(list, *drawn.Get(), WRITTEN, READABLE);
        transition(list, *args.Get(), WRITTEN, CALLING);
        list.SetPipelineState(write.Get());
        list.ExecuteIndirect(dispatch.Get(), 1, args.Get(), 4ull * clusters::INDEX_ARGS, nullptr, 0);
        transition(list, *args.Get(), CALLING, WRITTEN);
        wrote(list, {counters.Get()});
        run(list, draws);
        transition(list, *counters.Get(), WRITTEN, READABLE);
        transition(list, *args.Get(), WRITTEN, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        transition(list, *indices.Get(), WRITTEN, D3D12_RESOURCE_STATE_INDEX_BUFFER);
    }
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> dispatch, indexed;
    Pipeline records, groups, later, step, plan, next, retry, bins, write, draws, reduce;
    std::array<Pipeline, 2> first; // One sample, then four.
    Resource tree, pool, counters, items, drawn, args, indices;
    clusters::Room room{0};
    clusters::Growth growth;
    std::array<Eye, SLOTS> eyes;
    Descriptors heap;
    std::array<std::vector<UINT>, clusters::TURNS> start;
    bool opened = false; // The lists were used in this frame.
};

} // namespace engine::gpu::d3d12
