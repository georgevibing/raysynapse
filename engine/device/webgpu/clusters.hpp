#pragma once
// Quality::virtualGeometry on WebGPU: the meshes on the graphics card and the compute passes that pick what a
// frame draws. Lists: ../clusters.hpp. Programs: ../shaders/clusters.slang. Mirrors d3d12/clusters.hpp.

#include "compute.hpp"
#include "scene-pass.hpp"
#include "../clusters.hpp"
#include "../output.hpp"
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
    // The most objects of a first queue.
    [[nodiscard]] unsigned queue() const { return gpu::clusters::Room(growth.most).queue; }

    // With `later` the browser compiles in the background. Draw nothing before arrived().
    void create(const Device& device, const ComputePrograms::Load& load, bool later) {
        using namespace wgpu;
        gpu = device;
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
        program(retry, "retry", plans, "clusterRetry");
        program(bins, "bins", plans, "clusterBins");
        program(write, "indices", writes, "clusterIndices");
        program(draws, "draws", plans, "clusterDraws");
        const BufferDescriptor frames{.label = "Virtual geometry", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = sizeof(gpu::clusters::Constants)};
        for (auto& each : frame)
            each = gpu.CreateBuffer(&frames);
        results.create(device);
        eyes.resize(SLOTS);
    }
    [[nodiscard]] bool arrived() { return programs.arrived(); }
    // Without the clusters themselves.
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = 0;
        for (const auto& buffer : {tree, counters, items, drawn, args, indices})
            all += buffer ? buffer.GetSize() : 0;
        return all;
    }

    // Bring pages in during a frame that draws nothing from clusters.
    void feed(const wgpu::Queue& queue, gpu::clusters::Store& store) {
        store.turn(gpu::clusters::PACE);
        fed |= stock(queue, store);
        upload(queue, store);
    }
    // Upload what changed and the lists of this frame. `constants` has its views. Returns whether the buffers for
    // ScenePass::bindCollected are others than before.
    bool begin(const wgpu::Queue& queue, unsigned slot, gpu::clusters::Store& store, const gpu::clusters::Lists& lists,
               gpu::clusters::Constants& constants, glm::uvec2 pixels, unsigned samples, bool reversed, const gpu::pyramid::Seen& seen,
               const wgpu::Buffer& pyramid, const wgpu::Buffer& instances) {
        namespace clusters = gpu::clusters;
        auto& eye = eyes.at(slot);
        told.clear();
        for (auto& [tag, counts, asks] : results.take()) {
            if (!asks.empty())
                store.asked(asks, tag.slot);
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                if (!tag.ran[turn])
                    counts[turn] = {};
                wanted = std::max(wanted, growth.saw(counts[turn], room, turn));
            }
            eyes.at(tag.slot).last = told.emplace_back(counts);
        }
        store.turn(clusters::PACE);
        askBytes = store.askBytes();
        if (askBytes)
            store.looks();
        const bool moved = fit(queue, store, lists, pixels) | std::exchange(fed, false);
        if (!eye.walk[0] || eye.instances.Get() != instances.Get() || eye.pyramid.Get() != pyramid.Get()) {
            eye.instances = instances;
            eye.pyramid = pyramid;
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                eye.write[turn] = programs.group(writes, {bind(0, frame[turn]), bind(1, instances), bind(2, tree), bind(3, pool), bind(5, counters),
                                                 bind(7, drawn), bind(9, indices), bind(12, args)});
                eye.walk[turn] = programs.group(walks, {bind(0, frame[turn]), bind(1, instances), bind(2, tree), bind(3, pool), bind(4, eye.pyramid),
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
            lists.start(start[turn], turn, turn == clusters::PICTURE ? clusters::coarser(eye.last[turn], room, part.seeds.size()) : part.error, !seen.fresh);
            auto& from = turns[turn];
            from.steps = part.steps;
            from.seeds = bytes;
            from.seedBytes = part.seeds.size() * sizeof(glm::uvec4);
            from.counters = from.seeds + from.seedBytes;
            from.counterBytes = start[turn].size() * 4;
            bytes = from.counters + from.counterBytes;
        }
        if (!waiting || waiting.GetSize() < bytes) {
            const wgpu::BufferDescriptor desc{.label = "Virtual geometry", .usage = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst,
                                              .size = std::max<std::uint64_t>(bytes + bytes / 2, 1u << 16) & ~std::uint64_t(3)};
            gpu.replace(waiting, gpu.CreateBuffer(&desc));
        }
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            lists.describe(constants, turn, store, room, {glm::vec2(pixels), reversed ? 1.f : 0.f, seen.fresh ? 1.f : 0.f}, samples);
            // Only the views in use. They stand last.
            send(frame[turn], 0, &constants, offsetof(clusters::Constants, views) + lists.parts[turn].views * sizeof(clusters::View));
            send(waiting, turns[turn].seeds, lists.parts[turn].seeds.data(), turns[turn].seedBytes);
            send(waiting, turns[turn].counters, start[turn].data(), turns[turn].counterBytes);
        }
        upload(queue, store);
        const auto entryBytes = lists.entries.size() * sizeof(clusters::Entry);
        send(tree, 0, lists.entries.data(), entryBytes);
        send(tree, entryBytes, lists.bodies.rows.data(), lists.bodies.rows.size() * sizeof(glm::vec4));
        if (askBytes) { // Nobody has looked for a page yet.
            zeros.resize(std::size_t(askBytes / 4));
            send(counters, 4ull * clusters::Room::counters(), zeros.data(), std::size_t(askBytes));
        }
        return moved;
    }
    // Pick what a turn draws. The draws of the turn before must be recorded already. The picture is the last one.
    void pick(const wgpu::CommandEncoder& encoder, unsigned slot, unsigned turn) {
        namespace clusters = gpu::clusters;
        const auto& eye = eyes.at(slot);
        const auto& from = turns[turn];
        if (from.seedBytes)
            encoder.CopyBufferToBuffer(waiting, from.seeds, items, 0, from.seedBytes);
        encoder.CopyBufferToBuffer(waiting, from.counters, counters, 0, from.counterBytes);
        const wgpu::ComputePassDescriptor label{.label = turn == clusters::PICTURE ? "Pick clusters" : "Pick clusters for shadows"};
        auto pass = beginPass(encoder, label);
        for (unsigned t = 0; t <= clusters::RETRIES; ++t) {
            if (t)
                run(pass, retry, turn);
            for (unsigned i = 0; i < from.steps; ++i)
                walk(pass, eye, turn);
            run(pass, plan, turn);
            indirect(pass, eye, groups, clusters::GROUP_ARGS, turn);
        }
        finish(pass, eye, turn);
        pass.End();
        if (turn == clusters::PICTURE)
            return;
        if (const auto to = results.room(askBytes))
            encoder.CopyBufferToBuffer(counters, 0, to, 4 * clusters::BINS * turn, 4 * clusters::BINS);
    }

    // Between the depth of what the first round picked and the colour, with the pyramid of that depth: pick what
    // the last frame hid and this one does not.
    void pickAgain(const wgpu::CommandEncoder& encoder, unsigned slot) {
        namespace clusters = gpu::clusters;
        const auto& eye = eyes.at(slot);
        const wgpu::ComputePassDescriptor label{.label = "Pick clusters again"};
        auto pass = beginPass(encoder, label);
        for (unsigned t = 0; t <= clusters::RETRIES; ++t) {
            constexpr auto turn = clusters::PICTURE;
            run(pass, t ? retry : next, turn);
            indirect(pass, eye, hidden, clusters::LATER_ARGS, turn);
            indirect(pass, eye, records, clusters::RECORD_ARGS, turn);
            for (unsigned i = 1; i < turns[turn].steps; ++i)
                walk(pass, eye, turn);
            run(pass, plan, turn);
            indirect(pass, eye, groups, clusters::GROUP_ARGS, turn);
        }
        finish(pass, eye, clusters::PICTURE);
        pass.End();
        now.slot = slot;
        for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
            now.ran[turn] = turn == clusters::PICTURE || turns[turn].seedBytes;
        if (const auto to = results.room(askBytes)) {
            encoder.CopyBufferToBuffer(counters, 0, to, 4 * clusters::BINS * clusters::PICTURE, 4 * clusters::BINS);
            if (askBytes)
                encoder.CopyBufferToBuffer(counters, 4ull * clusters::Room::counters(), to, sizeof(Counts), askBytes);
        }
    }
    // Call after the submission that holds the last pickAgain. Starts its readback.
    void submitted() { results.submitted(now, askBytes); }

    // For ScenePass::bindCollected.
    [[nodiscard]] const wgpu::Buffer& triangles() const { return indices; }
    [[nodiscard]] const wgpu::Buffer& arguments() const { return args; }
    [[nodiscard]] ScenePass::Corners drawnClusters() const { return {drawn, tree}; }
    [[nodiscard]] const wgpu::Buffer& words() const { return pool; }
    // The counters of the last finished frame of a view.
    [[nodiscard]] const gpu::clusters::Counts& last(unsigned slot) const { return eyes.at(slot).last; }
    [[nodiscard]] std::span<const gpu::clusters::Counts> finished() const { return told; }

  private:
    using Counts = gpu::clusters::Counts;
    struct Ran { // The view of a frame and its turns.
        unsigned slot = 0;
        std::array<bool, gpu::clusters::TURNS> ran{};
    };
    struct Source { // Of one turn, in `waiting`.
        std::uint64_t seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0;
        unsigned steps = 0;
    };
    struct Eye {
        wgpu::Buffer pyramid, instances;
        std::array<wgpu::BindGroup, gpu::clusters::TURNS> walk, write;
        Counts last{};
    };
    void own(wgpu::Buffer& at, std::uint64_t bytes, wgpu::BufferUsage more = wgpu::BufferUsage::None) {
        const wgpu::BufferDescriptor desc{.label = "Virtual geometry", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst | more, .size = bytes};
        gpu.replace(at, gpu.CreateBuffer(&desc));
    }
    void upload(const wgpu::Queue& queue, gpu::clusters::Store& store) const {
        for (const auto& c : store.copies)
            queue.WriteBuffer(c.pool ? pool : tree, c.to, c.bytes.data(), c.bytes.size());
        store.copies.clear();
    }
    // Make the tree and the pool as long as the store. Returns whether one of them is new.
    bool stock(const wgpu::Queue& queue, const gpu::clusters::Store& store) {
        const bool longer = !tree || tree.GetSize() < store.treeBytes(), deeper = !pool || pool.GetSize() < store.poolBytes();
        if (longer) // The store sends all of it again.
            own(tree, store.treeBytes());
        if (deeper) {
            const auto old = pool;
            own(pool, store.poolBytes(), wgpu::BufferUsage::CopySrc);
            if (old) { // Before the writes of this frame, which the queue runs in order.
                const auto encoder = gpu.CreateCommandEncoder();
                encoder.CopyBufferToBuffer(old, 0, pool, 0, old.GetSize());
                const auto commands = encoder.Finish();
                queue.Submit(1, &commands);
            }
        }
        return longer || deeper;
    }
    // Make the buffers as long as this frame needs. The queue keeps an old one until its last frame has run.
    bool fit(const wgpu::Queue& queue, const gpu::clusters::Store& store, const gpu::clusters::Lists& lists, glm::uvec2 pixels) {
        namespace clusters = gpu::clusters;
        using wgpu::BufferUsage;
        bool moved = false;
        const auto own = [&](wgpu::Buffer& at, std::uint64_t bytes, BufferUsage more = BufferUsage::None) {
            this->own(at, bytes, more);
            moved = true;
        };
        if (!counters || counters.GetSize() < 4ull * clusters::Room::counters() + askBytes)
            own(counters, 4ull * clusters::Room::counters() + askBytes, BufferUsage::CopySrc);
        if (!args) {
            own(args, 4ull * clusters::Room::arguments(), BufferUsage::Indirect);
        }
        std::size_t seeds = 0;
        for (const auto& part : lists.parts)
            seeds = std::max(seeds, part.seeds.size());
        const auto triangles = std::max(wanted, growth.before(room.triangles, seeds, lists.detail, pixels));
        if (triangles > room.triangles) {
            room = clusters::Room(triangles);
            own(items, std::uint64_t(clusters::ITEM_BYTES) * room.items());
            own(drawn, std::uint64_t(clusters::DRAWN_BYTES) * room.drawn);
            own(indices, 12ull * room.triangles, BufferUsage::Index);
        }
        wanted = 0;
        moved |= stock(queue, store) || fed;
        if (moved) {
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                planGroup[turn] = programs.group(plans, {bind(0, frame[turn]), bind(5, counters), bind(8, args)});
            for (auto& each : eyes)
                each.walk = {};
        }
        return moved;
    }
    // Dispatches in one pass see each other's writes.
    void run(const wgpu::ComputePassEncoder& pass, const wgpu::ComputePipeline& program, unsigned turn) const {
        pass.SetPipeline(program);
        pass.SetBindGroup(0, planGroup[turn]);
        pass.DispatchWorkgroups(1);
    }
    void indirect(const wgpu::ComputePassEncoder& pass, const Eye& eye, const wgpu::ComputePipeline& program, unsigned at,
                  unsigned turn) const {
        pass.SetPipeline(program);
        pass.SetBindGroup(0, eye.walk[turn]);
        pass.DispatchWorkgroupsIndirect(args, 4ull * at);
    }
    void walk(const wgpu::ComputePassEncoder& pass, const Eye& eye, unsigned turn) const {
        run(pass, step, turn);
        indirect(pass, eye, records, gpu::clusters::RECORD_ARGS, turn);
    }
    // Give every bin its triangles.
    void finish(const wgpu::ComputePassEncoder& pass, const Eye& eye, unsigned turn) const {
        run(pass, bins, turn);
        pass.SetPipeline(write);
        pass.SetBindGroup(0, eye.write[turn]);
        pass.DispatchWorkgroupsIndirect(args, 4ull * gpu::clusters::INDEX_ARGS);
        run(pass, draws, turn);
    }
    Device gpu;
    ComputePrograms programs;
    ComputeKind walks, plans, writes;
    wgpu::ComputePipeline records, groups, hidden, step, plan, next, retry, bins, write, draws;
    wgpu::Buffer tree, pool, counters, items, drawn, args, indices, waiting;
    std::array<wgpu::Buffer, gpu::clusters::TURNS> frame;
    std::array<wgpu::BindGroup, gpu::clusters::TURNS> planGroup;
    std::array<Source, gpu::clusters::TURNS> turns;
    std::vector<Eye> eyes;
    std::vector<gpu::clusters::Counts> told; // Of all frames whose counters the last begin() found.
    std::array<std::vector<unsigned>, gpu::clusters::TURNS> start;
    std::vector<unsigned> zeros;
    std::uint64_t askBytes = 0; // Of the pages that the views of this frame look for, behind the counters.
    Readback<Counts, Ran> results;
    Ran now;
    std::uint64_t largest = 0;
    gpu::clusters::Room room{0};
    gpu::clusters::Growth growth;
    unsigned wanted = 0; // Triangles that the last readings ask for.
    bool fed = false;    // The tree or the pool is new since the last begin().
};

} // namespace engine::webgpu
