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
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::gpu::d3d12 {

class ClusterPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    void create(Context& context, const std::filesystem::path& directory) {
        std::vector<D3D12_ROOT_PARAMETER> params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        for (UINT i = 0; i < 6; ++i)
            params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, i));
        for (UINT i = 0; i < 5; ++i)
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
        write = program("indices"), draws = program("draws");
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
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    void edited() { poolPause = listPause = 0; } // The scene changed, so there may be memory again.
    [[nodiscard]] const clusters::Room& lists() const { return room; }
    // The most objects of a first queue.
    [[nodiscard]] unsigned queue() const { return clusters::Room(growth.most).queue; }
    // Without the clusters themselves.
    [[nodiscard]] UINT64 bytes() const {
        UINT64 sum = 0;
        for (auto* r : {tree.Get(), counters.Get(), items.Get(), drawn.Get(), args.Get(), indices.Get(), longest.Get()})
            sum += r ? r->GetDesc().Width : 0;
        return sum;
    }

    // Before a view counts on clusters: memory for those of `store`, and for lists that hold up to `seeds` objects of the
    // view, whose clusters have about `detail` triangles. False when there is too little. Everything that is there stays.
    // The shadow pages may draw clusters where the view has none, so the shortest lists are always there.
    // `early` is for a frame that brings the first pieces and draws none. It makes what they need, the next one the
    // longest list, and the first one after that the rest, so that no frame pays for all of it. See begun(). Where one of
    // them finds no memory the tree and the pool stay for the next try, and the longest list goes.
    [[nodiscard]] bool reserve(Context& context, const clusters::Store& store, glm::uvec2 pixels, std::uint64_t detail, std::size_t seeds, bool early) {
        const auto fits = [&](Resource& at, UINT64 bytes, const wchar_t* name, bool written) {
            if (at && at->GetDesc().Width >= bytes)
                return true;
            auto longer = make(context, bytes, name, written);
            if (!longer)
                return false;
            replace(at, std::move(longer));
            return true;
        };
        const bool again = tree != nullptr;
        // The store sends all of a longer tree again. The next frame brings over what a pool held before.
        if (!fits(tree, store.treeBytes(), L"Cluster trees", false) || !deepen(context, store.poolBytes()))
            return false;
        const auto before = growth.before(0, seeds, detail, pixels), least = growth.least(seeds);
        if (early && !store.askBytes()) {
            if (again && !begun())
                for (const auto triangles : {before, least})
                    if (!longest)
                        longest = corners(context, triangles);
            return !again || begun();
        }
        const bool all = fits(counters, 4ull * clusters::Room::counters() + store.askBytes(), L"Cluster counters", true) &&
                         fits(args, 4ull * clusters::Room::arguments(), L"Cluster draws", true) &&
                         (indices || widen(context, before) || widen(context, least)) && lengthen(context, seeds);
        if (!all)
            longest = nullptr;
        return all;
    }
    // Whether the longest list is there, so that a frame can make the rest and draw.
    [[nodiscard]] bool begun() const { return indices || longest; }
    // After reserve(), and while the frame still chooses what draws from clusters: how many objects a first queue can
    // take, of the `seeds` that a turn may want. Where longer lists find no memory it asks again after `pause` frames.
    [[nodiscard]] unsigned holds(Context& context, std::size_t seeds, unsigned pause) {
        if (!listPause && !lengthen(context, seeds))
            listPause = pause;
        return room.queue;
    }
    // After reserve(), and before the list of the frame opens, which without memory could not close: read what the flight
    // left, which is idle, and make room for what this frame uploads. Where a longer pool finds no memory the pages stay
    // away. Without memory for longer lists the clusters get coarser. Both ask again after `pause` frames. What is left to
    // throw for lack of memory is the upload and the readback. Those are ordinary memory, and the frame has not begun.
    void prepare(Context& context, UINT slot, UINT flight, clusters::Store& store, const clusters::Lists& lists, glm::uvec2 pixels, unsigned pause) {
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        if (now.asked) { // It drew clusters.
            const Mapping mapped(*now.results.Get(), {0, sizeof(eye.last) + now.askBytes});
            std::memcpy(eye.last.data(), mapped.data(), sizeof(eye.last));
            if (now.askBytes)
                store.asked({reinterpret_cast<const unsigned*>(mapped.data() + sizeof(eye.last)), std::size_t(now.askBytes / 4)}, slot);
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                if (turn != clusters::PICTURE && !now.turns[turn].seedBytes) // It did not run.
                    eye.last[turn] = {};
        }
        now.retired.clear();
        now.turns = {};
        poolPause -= poolPause > 0, listPause -= listPause > 0;
        store.turn(clusters::PACE, [&](std::uint64_t bytes) {
            if (!poolPause && !deepen(context, bytes))
                poolPause = pause;
            return !poolPause;
        });
        // All copies of this frame are there now. One outside its buffer would cost the device.
        for (const auto& c : store.copies)
            if (auto* const to = (c.pool ? pool : tree).Get(); !to || c.to + c.bytes.size() > to->GetDesc().Width)
                throw std::logic_error("The clusters of mesh " + std::to_string(c.mesh) + " lie outside their buffer");
        now.askBytes = store.askBytes();
        if (now.askBytes)
            store.looks();
        now.asked = false;
        std::size_t seeds = 0;
        UINT64 bytes = aligned(lists.entries.size() * sizeof(clusters::Entry)) + aligned(lists.bodies.rows.size() * sizeof(glm::vec4)) + aligned(now.askBytes);
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            const auto& part = lists.parts[turn];
            seeds = (std::max)(seeds, part.seeds.size());
            bytes += aligned(sizeof(clusters::Constants)) + aligned(part.seeds.size() * sizeof(glm::uvec4)) + aligned(4 * clusters::Lists::counters(part));
        }
        for (const auto& c : store.copies)
            bytes += aligned(c.bytes.size());
        if (lists.active()) {
            auto triangles = growth.before(guessed ? room.triangles : 0, seeds, lists.detail, pixels);
            if (guessed)
                for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                    triangles = (std::max)(triangles, growth.saw(eye.last[turn], room, turn));
            if (triangles > room.triangles && !listPause && !widen(context, triangles))
                listPause = pause;
            if (seeds > room.queue)
                throw std::logic_error("A view has more objects with clusters than holds() said");
            guessed = true;
        }
        if (!now.upload || now.upload->GetDesc().Width < bytes)
            now.upload = context.buffer((std::max)(bytes, UINT64(1) << 20), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                        L"Cluster lists");
        if (!now.results || now.results->GetDesc().Width < sizeof(eye.last) + now.askBytes)
            now.results = context.buffer(sizeof(eye.last) + now.askBytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Cluster counts");
    }
    // Upload the pages that came and the lists of this frame, after prepare(). `constants` has its views. Every buffer
    // starts the list in COMMON. `seen` is the pyramid of this view, which lies at `farthest`. A frame that draws
    // nothing from clusters brings pages in all the same.
    void begin(List& list, UINT slot, UINT flight, const clusters::Store& store, const clusters::Lists& lists,
               clusters::Constants& constants, glm::uvec2 pixels, unsigned samples, bool reversed, const pyramid::Seen& seen, GpuAddress farthest) {
        const bool cut = !seen.fresh;
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        eye.farthest = farthest;
        constants.mips = seen.mips;
        constants.before = seen.before;
        const auto entryBytes = lists.entries.size() * sizeof(clusters::Entry), bodyBytes = lists.bodies.rows.size() * sizeof(glm::vec4);
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            const auto& part = lists.parts[turn];
            lists.start(start[turn], turn, turn == clusters::PICTURE ? clusters::coarser(eye.last[turn], room, part.seeds.size()) : part.error, cut);
        }
        bool pooled = former != nullptr, treed = entryBytes || bodyBytes;
        if (former) {
            list.CopyBufferRegion(pool.Get(), 0, former.Get(), 0, former->GetDesc().Width);
            // The copies of this frame may write over parts of it.
            transition(list, *pool.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(list, *pool.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        }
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
                (c.pool ? pooled : treed) = true;
            }
            send(*tree.Get(), 0, lists.entries.data(), entryBytes);
            send(*tree.Get(), entryBytes, lists.bodies.rows.data(), bodyBytes);
            if (now.askBytes) { // Nobody has looked for a page yet.
                std::memset(mapped.data() + at, 0, std::size_t(now.askBytes));
                list.CopyBufferRegion(counters.Get(), 4ull * clusters::Room::counters(), now.upload.Get(), at, now.askBytes);
                at += aligned(now.askBytes);
            }
        }
        transition(list, *tree.Get(), treed ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, READABLE);
        transition(list, *pool.Get(), pooled ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, READABLE);
        opened = false;
    }
    // The graphics card got the frame that begin() recorded. Until then what it uploads waits for one that gets there.
    void committed(UINT slot, UINT flight, clusters::Store& store) {
        store.copies.clear();
        if (former)
            replaced.push_back(std::move(former));
        auto& retired = eyes[slot].flights[flight].retired;
        retired.insert(retired.end(), std::make_move_iterator(replaced.begin()), std::make_move_iterator(replaced.end()));
        replaced.clear();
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
        finish(list, now, turn, turn != clusters::PICTURE);
    }

    // Between the depth of what the first round picked and the colour, with the pyramid of that depth: pick what
    // the last frame hid and this one does not.
    void pickAgain(List& list, UINT slot, UINT flight, GpuAddress instances) {
        auto& eye = eyes[slot];
        auto& now = eye.flights[flight];
        bind(list, eye, now, clusters::PICTURE, instances);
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
        finish(list, now, clusters::PICTURE, true);
        now.asked = true;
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
    [[nodiscard]] GpuAddress treeAddress() const { return tree->GetGPUVirtualAddress(); }
    // The counters of the last finished frame of a view.
    [[nodiscard]] const clusters::Counts& last(UINT slot) const { return eyes[slot].last; }

  private:
    enum Root : UINT { FRAME, SRVS, UAVS = SRVS + 6, NOW = UAVS + 5 };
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
        UINT64 askBytes = 0; // Of the pages that its views looked for, behind the counters.
        bool asked = false; // Its counters are there once it has finished.
        std::vector<Resource> retired; // Read by frames up to this one.
    };
    struct Eye {
        GpuAddress farthest = 0; // The depth pyramid.
        std::array<Flight, FRAME_COUNT> flights;
        clusters::Counts last{};
    };
    [[nodiscard]] static UINT64 aligned(UINT64 bytes) { return (bytes + 255) & ~UINT64(255); }
    [[nodiscard]] static Resource make(Context& context, UINT64 bytes, const wchar_t* name, bool written) {
        return context.tryBuffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name,
                                 written ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
    }
    // Frames on their way may still read the one from before.
    void replace(Resource& at, Resource longer) {
        if (at)
            replaced.push_back(std::move(at));
        at = std::move(longer);
    }
    [[nodiscard]] static Resource corners(Context& context, unsigned triangles) {
        return make(context, 12ull * triangles, L"Cluster triangles", true);
    }
    // Lists for so many triangles. All of them or none, because they share `room`.
    [[nodiscard]] bool widen(Context& context, unsigned triangles) {
        const clusters::Room wanted(triangles);
        auto queues = make(context, UINT64(clusters::ITEM_BYTES) * wanted.items(), L"Cluster queues", true);
        auto shown = make(context, UINT64(clusters::DRAWN_BYTES) * wanted.drawn, L"Drawn clusters", true);
        const bool there = longest && longest->GetDesc().Width >= 12ull * wanted.triangles;
        auto written = there ? longest : corners(context, wanted.triangles);
        if (!queues || !shown || !written)
            return false;
        replace(items, std::move(queues));
        replace(drawn, std::move(shown));
        replace(indices, std::move(written));
        longest = nullptr; // No frame has read it, so one that is too short can go.
        room = wanted;
        return true;
    }
    // Whether a first queue holds `seeds`, or as many of them as one can, now or with longer lists.
    [[nodiscard]] bool lengthen(Context& context, std::size_t seeds) {
        seeds = (std::min)(seeds, std::size_t(queue()));
        return seeds <= room.queue || widen(context, growth.before(room.triangles, seeds, 0, {})) || widen(context, growth.least(seeds));
    }
    [[nodiscard]] bool deepen(Context& context, UINT64 bytes) {
        if (!bytes || (pool && pool->GetDesc().Width >= bytes)) // None of the meshes has found room.
            return true;
        auto deeper = make(context, bytes, L"Clusters", false);
        if (!deeper)
            return false;
        if (former) // No frame has filled the last one yet.
            replace(pool, std::move(deeper));
        else
            former = std::exchange(pool, std::move(deeper));
        return true;
    }
    // Keep the counters of a turn for the processor.
    void report(List& list, const Flight& now, unsigned turn) const {
        transition(list, *counters.Get(), READABLE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(now.results.Get(), 4ull * clusters::BINS * turn, counters.Get(), 0, 4 * clusters::BINS);
        if (now.askBytes && turn == clusters::PICTURE)
            list.CopyBufferRegion(now.results.Get(), sizeof(clusters::Counts), counters.Get(), 4ull * clusters::Room::counters(), now.askBytes);
        transition(list, *counters.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, READABLE);
    }
    void bind(List& list, const Eye& eye, const Flight& now, unsigned turn, GpuAddress instances) const {
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(FRAME, now.upload->GetGPUVirtualAddress() + now.turns[turn].constants);
        const std::array read{instances, tree->GetGPUVirtualAddress(), pool->GetGPUVirtualAddress(), eye.farthest,
                              counters->GetGPUVirtualAddress(), drawn->GetGPUVirtualAddress()};
        for (UINT i = 0; i < read.size(); ++i)
            list.SetComputeRootShaderResourceView(SRVS + i, read[i]);
        const std::array written{counters.Get(), items.Get(), drawn.Get(), args.Get(), indices.Get()};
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
    void finish(List& list, const Flight& now, unsigned turn, bool last) const {
        run(list, bins);
        transition(list, *drawn.Get(), WRITTEN, READABLE);
        transition(list, *args.Get(), WRITTEN, CALLING);
        list.SetPipelineState(write.Get());
        list.ExecuteIndirect(dispatch.Get(), 1, args.Get(), 4ull * clusters::INDEX_ARGS, nullptr, 0);
        transition(list, *args.Get(), CALLING, WRITTEN);
        wrote(list, {counters.Get()});
        run(list, draws);
        transition(list, *counters.Get(), WRITTEN, READABLE);
        if (last)
            report(list, now, turn);
        // Last, with no copy between these and the draws. See HiddenPass::look.
        transition(list, *args.Get(), WRITTEN, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        transition(list, *indices.Get(), WRITTEN, D3D12_RESOURCE_STATE_INDEX_BUFFER);
    }
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> dispatch, indexed;
    Pipeline records, groups, later, step, plan, next, retry, bins, write, draws;
    Resource tree, pool, counters, items, drawn, args, indices;
    Resource longest; // The triangles of the first lists, until widen() takes them.
    Resource former;                // The pool whose pages the next frame brings over.
    std::vector<Resource> replaced; // Since the last frame that reached the graphics card.
    clusters::Room room{0};
    clusters::Growth growth;
    unsigned poolPause = 0, listPause = 0; // Frames until it asks for a longer pool and longer lists again.
    bool guessed = false; // The first frame has said how long its lists may get.
    std::array<Eye, SLOTS> eyes;
    std::array<std::vector<UINT>, clusters::TURNS> start;
    bool opened = false; // The lists were used in this frame.
};

} // namespace engine::gpu::d3d12
