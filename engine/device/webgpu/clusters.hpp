#pragma once
// Quality::virtualGeometry on WebGPU: the meshes on the graphics card and the compute passes that pick what a
// frame draws. Lists: ../clusters.hpp. Programs: ../shaders/clusters.slang. Mirrors d3d12/clusters.hpp.

#include "asked.hpp"
#include "compute.hpp"
#include "effects.hpp"
#include "scene-pass.hpp"
#include "../clusters.hpp"
#include "../output.hpp"
#include "../passes/cluster-pool.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <string>
#include <utility>
#include <vector>

namespace engine::webgpu {

class ClusterPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    // Why this device cannot, or null. Makes the lists as long as it allows.
    const char* fit(const wgpu::Limits& limits) {
        if (limits.maxStorageBuffersPerShaderStage < 8 || limits.maxBindGroups < 4 ||
            limits.maxUniformBufferBindingSize < sizeof(gpu::clusters::Constants) ||
            limits.maxComputeWorkgroupsPerDimension < 32768 || limits.maxComputeInvocationsPerWorkgroup < 128)
            return "This device allows too few resources for a compute shader";
        largest = std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize) & ~std::uint64_t(15);
        growth.most = unsigned(std::min<std::uint64_t>(growth.most, largest / 12));
        return nullptr;
    }
    [[nodiscard]] std::uint64_t most() const { return largest; } // Bytes of one buffer.
    [[nodiscard]] const gpu::clusters::Room& lists() const { return room; }
    // How many objects a first queue can take now, of the `seeds` that a turn may want, each with a `share` of places. For more,
    // reserve() asks in the next frame, and the others keep their triangles until then.
    [[nodiscard]] unsigned holds(std::size_t seeds, unsigned share) {
        const auto most = unsigned(std::min(std::uint64_t(room.queue), std::uint64_t(share) * seedRoom));
        if (share * seeds > most)
            crowd = std::max(crowd, std::min<std::size_t>(seeds, gpu::clusters::Room(growth.most).queue));
        return most;
    }

    // Enough for reserve(), so that a request can go ahead of the programs. While the browser compiles those it answers nothing.
    void open(const Device& device) {
        if (!eyes.empty())
            return;
        gpu = device;
        results.create(device);
        eyes.resize(SLOTS);
    }
    // With `later` the browser compiles in the background. Draw nothing before arrived().
    void create(const Device& device, const ComputePrograms::Load& load, bool later) {
        using namespace wgpu;
        open(device);
        programs.begin(device, later);
        const auto compute = ShaderStage::Compute;
        const auto written = [&](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}};
        };
        walks = programs.kind({uniform(0, compute), storage(1, compute), storage(2, compute), storage(3, compute), storage(4, compute), written(5),
                      written(6), written(7), storage(12, compute)});
        plans = programs.kind({uniform(0, compute), written(5), written(8)});
        writes = programs.kind({uniform(0, compute), storage(1, compute), storage(2, compute), storage(3, compute), written(5), storage(7, compute), written(9),
                       storage(12, compute)});
        const auto program = [&](wgpu::ComputePipeline& to, const char* name, const ComputeKind& of, const char* entry) {
            programs.add(to, "Virtual geometry", load(("cluster-" + std::string(name)).c_str()), of, entry);
        };
        program(records, "records", walks, "clusterRecords");
        program(groups, "groups", walks, "clusterGroups");
        program(hidden, "later", walks, "clusterLater");
        program(step, "step", plans, "clusterStep");
        program(plan, "plan", plans, "clusterPlan");
        program(next, "again", plans, "clusterAgain");
        program(retries, "retry", plans, "clusterRetry");
        program(bins, "bins", plans, "clusterBins");
        program(write, "indices", writes, "clusterIndices");
        program(draws, "draws", plans, "clusterDraws");
    }
    [[nodiscard]] bool arrived() { return programs.arrived(); }
    // Without the clusters themselves.
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = pool.tree.bytes();
        for (const auto* buffer : {&counters, &items, &drawn, &args, &indices})
            all += buffer->size();
        return all;
    }

    // Once a frame, before it chooses what draws from clusters: whether a view can. The first buffers are asked for together,
    // and a no to one of them gives the others back. Later a longer one takes the place of the old one when the browser has
    // it. `detail` and `seeds` are the triangles and the objects in the view. `depth` says whether its depth pyramid is
    // there. The first buffers wait for one, so that they can still go back when the browser refuses it.
    [[nodiscard]] Fit reserve(EffectContext& effects, const gpu::clusters::Store& store, std::uint64_t detail, std::size_t seeds, glm::uvec2 pixels, Fit depth) {
        namespace clusters = gpu::clusters;
        using wgpu::BufferUsage;
        if (begun) {
            lengthen();
            return Fit::yes;
        }
        if (denied)
            return Fit::no;
        // Whoever asks first says how long. A view that needs more than that asks once more, for as much as its size can take,
        // so that one that moves does not ask for ever.
        if (const auto first = growth.before(0, seeds, detail, pixels); first > wanted)
            wanted = wanted ? growth.before(0, seeds, clusters::Room::MOST, pixels) : first;
        seedsWanted = std::max(seedsWanted, seedRoomFor(seeds));
        const clusters::Room first(wanted);
        const auto constants = [&](unsigned turn) { return Wish{frame[turn], sizeof(clusters::Constants), BufferUsage::Uniform | BufferUsage::CopyDst}; };
        static_assert(clusters::TURNS == 7);
        // The counters have room for every page that the pool may ever hold. Without that a full pool could not ask for the
        // pages that a view needs, and near models would stay coarse.
        const auto asks = store.mostAskBytes();
        const auto read = results.reserve(asks);
        const auto meshes = Fit(pool.reserve(effects, store.treeBytes(), store.poolBytes()));
        const auto fit = std::max({read, meshes, fits(gpu, LABEL,
            {written(counters, 4ull * clusters::Room::counters() + asks, BufferUsage::CopySrc),
             written(args, 4ull * clusters::Room::arguments(), BufferUsage::Indirect), written(items, std::uint64_t(clusters::ITEM_BYTES) * first.items()),
             written(drawn, std::uint64_t(clusters::DRAWN_BYTES) * first.drawn), written(indices, 12ull * first.triangles, BufferUsage::Index),
             {waiting, waitingBytes(seedsWanted), BufferUsage::CopySrc | BufferUsage::CopyDst},
             constants(0), constants(1), constants(2), constants(3), constants(4), constants(5), constants(6)})});
        if (fit == Fit::no) { // Nothing uses the others.
            denied = true;
            refusal = read == Fit::no ? Refused::readback : Refused::lists;
            giveBack(effects);
        }
        if (std::max(fit, depth) != Fit::yes)
            return std::max(fit, depth);
        for (auto* const buffer : all())
            buffer->take(gpu);
        room = first;
        seedRoom = std::exchange(seedsWanted, 0);
        wanted = 0;
        begun = fed = true;
        return fit;
    }
    // No view has a depth pyramid, so none can draw from clusters. What a frame uses stays.
    void giveBack(EffectContext& effects) {
        if (begun)
            return;
        wanted = 0;
        results.release();
        pool.release(effects);
        for (auto* const buffer : all())
            buffer->release(gpu);
    }
    // Whether models came or went since the last call.
    [[nodiscard]] bool changed(const gpu::clusters::Store& store) { return std::exchange(changes, store.changes()) != store.changes(); }
    // The browser may be asked again for what it has refused.
    void retry() {
        for (auto* const buffer : all())
            buffer->retry();
        pool.retry();
        results.retry();
        cramped = denied = false;
    }
    // Whether the browser said no, to the first buffers or to something longer that a frame could use, and to which.
    [[nodiscard]] bool isShort() const { return denied || cramped || results.isShort(); }
    [[nodiscard]] Refused refused() const { return denied ? refusal : cramped ? Refused::lists : Refused::readback; }
    // Whether draws that had no room in an older frame, also in shadow pages that stay, have it now.
    [[nodiscard]] bool widened() { return std::exchange(wider, false); }
    // For Store::fits. Before reserve() has its first yes the store may grow as it likes.
    [[nodiscard]] Fit stock(EffectContext& effects, std::uint64_t treeBytes, std::uint64_t poolBytes) {
        if (!begun)
            return Fit::yes;
        const auto fit = Fit(pool.reserve(effects, treeBytes, poolBytes));
        cramped |= fit == Fit::no;
        return fit;
    }

    // Choose the pages of a frame that draws nothing from clusters.
    void feed(EffectContext& effects, gpu::clusters::Store& store) { pool.turn(effects, store); }
    // Bring those of any frame in, after feed() or begin().
    void record(EffectContext& effects, EffectContext::Recorder& recorder, const gpu::clusters::Store& store, const gpu::clusters::Lists& lists) {
        pool.record(effects, recorder, store, lists.active() ? &lists : nullptr);
    }
    // Upload the lists of this frame. `constants` has its views, and `plain` is Lists::plain(). Returns
    // whether the buffers for ScenePass::bindCollected are others than before.
    bool begin(EffectContext& effects, const wgpu::Queue& queue, unsigned slot, gpu::clusters::Store& store, const gpu::clusters::Lists& lists, std::uint64_t plain,
               gpu::clusters::Constants& constants, glm::uvec2 pixels, unsigned samples, bool reversed, const gpu::pyramid::Seen& seen,
               const wgpu::Buffer& pyramid, bool looks, const wgpu::Buffer& instances, const auto& walker) {
        namespace clusters = gpu::clusters;
        auto& eye = eyes.at(slot);
        told.clear();
        fresh = seen.fresh;
        now.pixels = std::uint64_t(pixels.x) * pixels.y;
        for (auto& [tag, counts, asks] : results.take()) {
            if (!asks.empty())
                store.asked(asks, tag.slot);
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                if (!tag.ran[turn])
                    counts[turn] = {};
                wanted = std::max(wanted, growth.saw(counts[turn], room, turn));
            }
            auto& from = eyes.at(tag.slot);
            from.last = told.emplace_back(counts);
            if (tag.looked)
                from.second.saw(counts[clusters::PICTURE], tag.pixels, tag.cuts);
            else
                from.second.drew(counts[clusters::PICTURE], tag.pixels, tag.cuts);
        }
        if (seen.cut)
            eye.second.forget();
        eye.second.sees(plain, now.pixels);
        pool.turn(effects, store);
        askBytes = store.askBytes();
        if (askBytes)
            store.looks();
        std::size_t seeds = 0;
        for (const auto& part : lists.parts)
            seeds = std::max(seeds, part.wants());
        need(seeds);
        const auto begins = [&](unsigned turn) { return lists.plan(turn, store, room, constants.views, eye.last[turn]); };
        const auto picture = begins(clusters::PICTURE);
        wanted = std::max(wanted, picture.triangles); // For the next frame.
        const std::array sizes{pool.tree.bytes(), pool.pages.bytes()};
        const bool moved = std::exchange(fed, false) | (std::exchange(bound, sizes) != sizes);
        if (moved) {
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                planGroup[turn] = programs.group(plans, {bind(0, frame[turn]), bind(5, counters), bind(8, args)});
            for (auto& each : eyes)
                each.walk = {};
        }
        if (!eye.walk[0] || eye.instances.Get() != instances.Get() || eye.pyramid.Get() != pyramid.Get()) {
            eye.instances = instances;
            eye.pyramid = pyramid;
            const wgpu::Buffer &tree = pool.tree.buffer().buffer, &pages = pool.pages.buffer().buffer;
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                eye.write[turn] = programs.group(writes, {bind(0, frame[turn]), bind(1, instances), bind(2, tree), bind(3, pages), bind(5, counters),
                                                 bind(7, drawn), bind(9, indices), bind(12, args)});
                eye.walk[turn] = programs.group(walks, {bind(0, frame[turn]), bind(1, instances), bind(2, tree), bind(3, pages), bind(4, eye.pyramid),
                                               bind(5, counters), bind(6, items), bind(7, drawn), bind(12, args)});
            }
        }
        constants.mips = seen.mips;
        constants.before = seen.before;
        const auto send = [&](const wgpu::Buffer& to, std::uint64_t at, const void* from, std::size_t count) {
            if (count)
                queue.WriteBuffer(to, at, from, count);
        };
        // The queue writes before the frame runs. What each turn starts with waits in `waiting` until its turn comes.
        std::uint64_t bytes = 0;
        turns = {};
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            const auto& part = lists.parts[turn];
            auto& from = turns[turn];
            from.steps = part.steps;
            from.plan = turn == clusters::PICTURE ? picture : begins(turn);
            lists.start(start[turn], turn, from.plan.error, seen.cut);
            // The first round leaves room for what the second may add, so only lists that hold everything go without it.
            // Without a depth of this size nothing can look at all, and nothing is hidden either.
            from.last = !walker.again(turn, from.plan.tries, looks, part.hides,
                                      [&] { return eye.second.looks(store.streams()); });
            from.seeds = bytes;
            from.seedBytes = part.seeds.size() * sizeof(glm::uvec4);
            from.counters = from.seeds + from.seedBytes;
            from.counterBytes = start[turn].size() * 4;
            bytes = from.counters + from.counterBytes;
        }
        if (bytes > waiting.size()) // queue() keeps every turn below its share.
            throw std::logic_error("The first queues of a frame are longer than their buffer");
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            lists.describe(constants, turn, store, room, {glm::vec2(pixels), reversed ? 1.f : 0.f, seen.fresh && again() ? 1.f : 0.f}, samples, turns[turn].plan.sure);
            // Only the views in use. They stand last.
            send(frame[turn], 0, &constants, offsetof(clusters::Constants, views) + lists.parts[turn].views * sizeof(clusters::View));
            send(waiting, turns[turn].seeds, lists.parts[turn].seeds.data(), turns[turn].seedBytes);
            send(waiting, turns[turn].counters, start[turn].data(), turns[turn].counterBytes);
        }
        if (askBytes) { // Nobody has looked for a page yet.
            zeros.resize(std::size_t(askBytes / 4));
            send(counters, 4ull * clusters::Room::counters(), zeros.data(), std::size_t(askBytes));
        }
        return moved;
    }
    // Pick what a turn draws. The draws of the turn before must be recorded already. The picture is the last one.
    void pick(const wgpu::CommandEncoder& encoder, unsigned slot, unsigned turn, const auto& walker) {
        namespace clusters = gpu::clusters;
        const auto& eye = eyes.at(slot);
        const auto& from = turns[turn];
        if (from.seedBytes)
            encoder.CopyBufferToBuffer(waiting, from.seeds, items, 0, from.seedBytes);
        encoder.CopyBufferToBuffer(waiting, from.counters, counters, 0, from.counterBytes);
        const wgpu::ComputePassDescriptor label{.label = turn == clusters::PICTURE ? "Pick clusters" : "Pick clusters for shadows"};
        auto pass = beginPass(encoder, label);
        record(pass, eye, turn, false, walker);
        pass.End();
        if (from.last)
            report(encoder, slot, turn);
    }
    // Whether the picture has a second round. Without anything that may be hidden the first one picks all of it, and
    // nothing looks at the depth in between.
    [[nodiscard]] bool again() const { return !turns[gpu::clusters::PICTURE].last; }

    // Between the depth of what the first round picked and the colour, with the pyramid of that depth: pick what
    // the last frame hid and this one does not.
    void pickAgain(const wgpu::CommandEncoder& encoder, unsigned slot, const auto& walker) {
        namespace clusters = gpu::clusters;
        const auto& eye = eyes.at(slot);
        const wgpu::ComputePassDescriptor label{.label = "Pick clusters again"};
        auto pass = beginPass(encoder, label);
        record(pass, eye, clusters::PICTURE, true, walker);
        pass.End();
        report(encoder, slot, clusters::PICTURE);
    }
    // Call after the submission. One that holds the last pick of a picture starts its readback.
    void submitted(EffectContext& effects, gpu::clusters::Store& store, bool picked) {
        pool.submitted(effects, store);
        if (picked)
            results.submitted(now, askBytes);
    }

    // For ScenePass::bindCollected.
    [[nodiscard]] const wgpu::Buffer& triangles() const { return indices; }
    [[nodiscard]] const wgpu::Buffer& arguments() const { return args; }
    [[nodiscard]] ScenePass::Corners drawnClusters() const { return {drawn, pool.tree.buffer().buffer}; }
    [[nodiscard]] const wgpu::Buffer& words() const { return pool.pages.buffer().buffer; }
    // The counters of the last finished frame of a view.
    [[nodiscard]] const gpu::clusters::Counts& last(unsigned slot) const { return eyes.at(slot).last; }
    [[nodiscard]] std::span<const gpu::clusters::Counts> finished() const { return told; }

  private:
    using Counts = gpu::clusters::Counts;
    struct Ran { // The view of a frame and its turns.
        unsigned slot = 0;
        std::array<bool, gpu::clusters::TURNS> ran{};
        bool looked = false; // Again, for what an older depth hid.
        unsigned cuts = 0; // Of the view so far.
        std::uint64_t pixels = 0;
    };
    struct Source { // Of one turn, in `waiting`.
        std::uint64_t seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0;
        unsigned steps = 0;
        gpu::clusters::Plan plan;
        bool last = false;             // It has no second round.
    };
    struct Eye {
        wgpu::Buffer pyramid, instances;
        std::array<wgpu::BindGroup, gpu::clusters::TURNS> walk, write;
        Counts last{};
        gpu::clusters::Second second;
    };
    static Wish written(AskedBuffer& at, std::uint64_t bytes, wgpu::BufferUsage more = wgpu::BufferUsage::None) {
        return {at, bytes, wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst | more};
    }
    // Objects that the first queue of each turn has room for in `waiting`, and the bytes for so many.
    static unsigned seedRoomFor(std::size_t seeds) { return unsigned(std::bit_ceil(std::max<std::size_t>(seeds + seeds / 4, 4096))); }
    static std::uint64_t waitingBytes(unsigned seeds) {
        return gpu::clusters::TURNS * (seeds * std::uint64_t(sizeof(glm::uvec4)) + 4ull * gpu::clusters::Room::counters());
    }
    // The next frames should have room for so many objects in a turn.
    void need(std::size_t seeds) {
        wanted = std::max(wanted, growth.before(room.triangles, seeds, 0, {}));
        if (const auto count = seedRoomFor(seeds); count > seedRoom)
            seedsWanted = std::max(seedsWanted, count);
    }
    // Bring in longer lists for what the frames before asked for.
    void lengthen() {
        namespace clusters = gpu::clusters;
        if (crowd) {
            need(std::exchange(crowd, 0));
            left = true;
        }
        if (longer = longer ? longer : wanted > room.triangles ? wanted : 0; longer) {
            const clusters::Room next(longer);
            const auto fit = fits(gpu, LABEL, {written(items, std::uint64_t(clusters::ITEM_BYTES) * next.items()), written(drawn, std::uint64_t(clusters::DRAWN_BYTES) * next.drawn),
                                               written(indices, 12ull * next.triangles, wgpu::BufferUsage::Index)});
            if (fit == Fit::yes) {
                for (auto* const buffer : {&items, &drawn, &indices})
                    fed |= buffer->take(gpu);
                room = next;
                wider |= std::exchange(left, false);
            }
            cramped |= fit == Fit::no;
            if (fit != Fit::later)
                longer = 0;
        }
        wanted = 0;
        if (seedsWanted > seedRoom) {
            const auto fit = waiting.fits(gpu, LABEL, waitingBytes(seedsWanted), wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst);
            if (fit == Fit::yes) {
                waiting.take(gpu);
                seedRoom = seedsWanted;
                wider |= std::exchange(left, false);
            }
            cramped |= fit == Fit::no;
            if (fit != Fit::later)
                seedsWanted = 0;
        }
    }
    // Keep the counters of a turn for the processor. The picture is the last one of a frame.
    void report(const wgpu::CommandEncoder& encoder, unsigned slot, unsigned turn) {
        namespace clusters = gpu::clusters;
        const auto to = results.room(askBytes);
        if (to)
            encoder.CopyBufferToBuffer(counters, 0, to, 4 * clusters::BINS * turn, 4 * clusters::BINS);
        if (turn != clusters::PICTURE)
            return;
        if (to && askBytes)
            encoder.CopyBufferToBuffer(counters, 4ull * clusters::Room::counters(), to, sizeof(Counts), askBytes);
        now.slot = slot;
        now.looked = fresh && again();
        now.cuts = eyes.at(slot).second.cuts();
        for (unsigned t = 0; t < clusters::TURNS; ++t)
            now.ran[t] = t == clusters::PICTURE || turns[t].seedBytes;
    }
    // Dispatches in one pass see each other's writes.
    void run(const wgpu::ComputePassEncoder& pass, const wgpu::ComputePipeline& program, unsigned turn) const {
        pass.SetPipeline(program);
        pass.SetBindGroup(0, planGroup[turn]);
        pass.DispatchWorkgroups(1);
    }
    void record(const wgpu::ComputePassEncoder& pass, const Eye& eye, unsigned turn, bool second, const auto& walker) const {
        const auto& from = turns[turn];
        walker.record(turn, from.steps, from.plan.tries, second, args.size(),
                      {next, retries, hidden, step, records, plan, groups, bins, write, draws},
                      [&](const auto& program) { run(pass, program, turn); },
                      [&](const auto& program, const auto& call) {
            pass.SetPipeline(program);
            pass.SetBindGroup(0, call.indices ? eye.write[turn] : eye.walk[turn]);
            pass.DispatchWorkgroupsIndirect(args, call.arguments.offset);
        });
    }
    Device gpu;
    ComputePrograms programs;
    ComputeKind walks, plans, writes;
    wgpu::ComputePipeline records, groups, hidden, step, plan, next, retries, bins, write, draws;
    static constexpr const char* LABEL = "Virtual geometry";
    gpu::passes::selection::ClusterPool<EffectContext> pool;
    std::array<std::uint64_t, 2> bound{}; // The sizes of its buffers at the last begin(). Another one has another size.
    AskedBuffer counters, items, drawn, args, indices, waiting;
    std::array<AskedBuffer, gpu::clusters::TURNS> frame;
    [[nodiscard]] std::array<AskedBuffer*, 13> all() {
        return {&counters, &items, &drawn, &args, &indices, &waiting, &frame[0], &frame[1], &frame[2], &frame[3], &frame[4], &frame[5], &frame[6]};
    }
    std::array<wgpu::BindGroup, gpu::clusters::TURNS> planGroup;
    std::array<Source, gpu::clusters::TURNS> turns;
    std::vector<Eye> eyes;
    std::vector<gpu::clusters::Counts> told; // Of all frames whose counters the last begin() found.
    std::array<std::vector<unsigned>, gpu::clusters::TURNS> start;
    std::vector<unsigned> zeros;
    std::uint64_t askBytes = 0; // Of the pages that the views of this frame look for, behind the counters.
    Readback<Counts, Ran> results;
    bool fresh = false; // This frame has the depth of the last one.
    Ran now;
    std::uint64_t largest = 0;
    gpu::clusters::Room room{0};
    gpu::clusters::Growth growth;
    // Triangles that the last readings ask for, those that the browser was asked for, and the same for seedRoomFor().
    unsigned wanted = 0, longer = 0, seedRoom = 0, seedsWanted = 0;
    unsigned changes = 0; // Of the store, when the browser was asked last.
    bool begun = false;   // The first buffers are there.
    bool fed = false;     // A buffer is new since the last begin().
    std::size_t crowd = 0; // The most objects of a turn that had no room in the last frame.
    bool left = false, wider = false, cramped = false;
    bool denied = false; // The browser refused one of the first buffers. Nobody asks again before retry().
    Refused refusal = Refused::lists;
};

} // namespace engine::webgpu
