#pragma once
// Quality::virtualGeometry on WebGPU: the meshes on the graphics card and the compute passes that pick what a
// frame draws. Lists: ../clusters.hpp. Programs: ../shaders/clusters.slang. Mirrors d3d12/clusters.hpp.

#include "scene-pass.hpp"
#include "../clusters.hpp"
#include "../output.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace engine::webgpu {

class ClusterPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    using Load = std::function<wgpu::ShaderModule(const char*)>;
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
    void create(const wgpu::Device& device, const Load& load, bool one, bool four, bool later) {
        using namespace wgpu;
        gpu = device;
        const auto compute = ShaderStage::Compute;
        const auto written = [&](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}};
        };
        const auto image = [&](bool several) {
            return BindGroupLayoutEntry{.binding = 10, .visibility = compute,
                                        .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = several}};
        };
        auto level = uniform(11, compute);
        level.buffer.hasDynamicOffset = true;
        level.buffer.minBindingSize = 16;
        walks = kind({uniform(0, compute), storage(1, compute), storage(2, compute), storage(3, compute), storage(4, compute), written(5),
                      written(6), written(7), storage(12, compute)});
        plans = kind({uniform(0, compute), written(5), written(8)});
        writes = kind({uniform(0, compute), storage(1, compute), storage(3, compute), written(5), storage(7, compute), written(9), storage(12, compute)});
        covers = kind({uniform(0, compute), written(4), level});
        coming = later ? std::make_shared<Coming>() : nullptr;
        places.clear();
        const auto program = [&](ComputePipeline& to, const char* name, const Kind& of, const char* entry) {
            const auto code = load(("cluster-" + std::string(name)).c_str());
            const ComputePipelineDescriptor desc{.label = "Virtual geometry", .layout = of.pipeline,
                                                 .compute = {.module = code, .entryPoint = entry}};
            if (!coming) {
                to = gpu.CreateComputePipeline(&desc);
                return;
            }
            places.push_back(&to);
            coming->programs.emplace_back();
            gpu.CreateComputePipelineAsync(&desc, CallbackMode::AllowSpontaneous,
                                           [coming = coming, at = places.size() - 1](CreatePipelineAsyncStatus, ComputePipeline made, StringView) {
                                               coming->programs[at] = std::move(made);
                                           });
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
        program(reduce, "reduce", covers, "clusterDepth");
        for (const bool several : {false, true})
            if (several ? four : one) {
                first[several].kind = kind({uniform(0, compute), written(4), image(several)});
                program(first[several].program, several ? "depth4" : "depth", first[several].kind, "clusterDepth");
            }
        const BufferDescriptor frames{.usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = sizeof(gpu::clusters::Constants)};
        for (auto& each : frame)
            each = gpu.CreateBuffer(&frames);
        const BufferDescriptor each{.usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 256 * gpu::clusters::MIPS};
        levels = gpu.CreateBuffer(&each);
        std::vector<unsigned> numbers(64 * gpu::clusters::MIPS);
        for (unsigned i = 0; i < gpu::clusters::MIPS; ++i)
            numbers[64 * i] = i;
        gpu.GetQueue().WriteBuffer(levels, 0, numbers.data(), numbers.size() * 4);
        inbox = std::make_shared<Inbox>();
        eyes.resize(SLOTS);
    }
    [[nodiscard]] bool arrived() {
        if (!coming)
            return true;
        for (const auto& program : coming->programs)
            if (!program)
                return false;
        for (std::size_t i = 0; i < places.size(); ++i)
            *places[i] = std::move(coming->programs[i]);
        coming = nullptr;
        return true;
    }
    // Without the clusters themselves.
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = 0;
        for (const auto& buffer : {tree, counters, items, drawn, args, indices})
            all += buffer ? buffer.GetSize() : 0;
        for (const auto& eye : eyes)
            all += eye.pyramid ? eye.pyramid.GetSize() : 0;
        return all;
    }

    // Upload what changed and the lists of this frame. `constants` has its views. Returns whether the buffers for
    // ScenePass::bindCollected are others than before.
    bool begin(const wgpu::Queue& queue, unsigned slot, gpu::clusters::Store& store, const gpu::clusters::Lists& lists,
               gpu::clusters::Constants& constants, glm::uvec2 pixels, unsigned samples, bool reversed, bool cut, const wgpu::Buffer& instances) {
        namespace clusters = gpu::clusters;
        auto& eye = eyes.at(slot);
        told.clear();
        for (const auto& reading : std::exchange(inbox->readings, {})) {
            eyes.at(reading.slot).last = told.emplace_back(reading.counts);
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                wanted = std::max(wanted, growth.saw(reading.counts[turn], room, turn));
        }
        const bool moved = fit(queue, store, lists, pixels);
        if (eye.pixels != pixels) {
            eye.shape = clusters::Pyramid(pixels);
            const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::Storage, .size = 4ull * eye.shape.texels};
            eye.pyramid = gpu.CreateBuffer(&desc); // The queue keeps the old one until its last frame has run.
            eye.walk = {};
            eye.cover = eye.look = nullptr;
            eye.pixels = pixels;
            cut = true;
        }
        if (!eye.walk[0] || eye.instances.Get() != instances.Get()) {
            eye.instances = instances;
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                eye.write[turn] = group(writes, {bind(0, frame[turn]), bind(1, instances), bind(3, pool), bind(5, counters), bind(7, drawn),
                                                 bind(9, indices), bind(12, args)});
                eye.walk[turn] = group(walks, {bind(0, frame[turn]), bind(1, instances), bind(2, tree), bind(3, pool), bind(4, eye.pyramid),
                                               bind(5, counters), bind(6, items), bind(7, drawn), bind(12, args)});
            }
        }
        constants.mips = eye.shape.mips;
        constants.before = std::exchange(eye.before, constants.views[0].vp);
        const auto send = [&](const wgpu::Buffer& to, std::uint64_t at, const void* from, std::size_t count) {
            if (count)
                queue.WriteBuffer(to, at, from, count);
        };
        // The queue writes before the frame runs. What each turn starts with waits in `waiting` until its turn comes.
        std::uint64_t bytes = 0;
        turns = {};
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            const auto& part = lists.parts[turn];
            lists.start(start[turn], turn, turn == clusters::PICTURE ? clusters::coarser(eye.last[turn], room, part.seeds.size()) : part.error, cut);
            auto& from = turns[turn];
            from.steps = part.steps;
            from.seeds = bytes;
            from.seedBytes = part.seeds.size() * sizeof(glm::uvec4);
            from.counters = from.seeds + from.seedBytes;
            from.counterBytes = start[turn].size() * 4;
            bytes = from.counters + from.counterBytes;
        }
        if (!waiting || waiting.GetSize() < bytes) {
            const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst,
                                              .size = std::max<std::uint64_t>(bytes + bytes / 2, 1u << 16) & ~std::uint64_t(3)};
            waiting = gpu.CreateBuffer(&desc);
        }
        for (unsigned turn = 0; turn < lists.turns(); ++turn) {
            lists.describe(constants, turn, store, room, {glm::vec2(pixels), reversed ? 1.f : 0.f, cut ? 0.f : 1.f}, samples);
            // Only the views in use. They stand last.
            send(frame[turn], 0, &constants, offsetof(clusters::Constants, views) + lists.parts[turn].views * sizeof(clusters::View));
            send(waiting, turns[turn].seeds, lists.parts[turn].seeds.data(), turns[turn].seedBytes);
            send(waiting, turns[turn].counters, start[turn].data(), turns[turn].counterBytes);
        }
        for (const auto& c : store.copies)
            send(c.pool ? pool : tree, c.to, c.bytes.data(), c.bytes.size());
        store.copies.clear();
        send(tree, 0, lists.entries.data(), lists.entries.size() * sizeof(clusters::Entry));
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
        auto pass = encoder.BeginComputePass(&label);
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
        if (turn != clusters::PICTURE && result())
            encoder.CopyBufferToBuffer(counters, 0, pending.buffer, 4 * clusters::BINS * turn, 4 * clusters::BINS);
    }

    // Between the depth of what the first round picked and the colour: look at that depth, then pick what the
    // last frame hid and this one does not.
    void pickAgain(const wgpu::CommandEncoder& encoder, unsigned slot, const wgpu::TextureView& depth, unsigned samples) {
        namespace clusters = gpu::clusters;
        auto& eye = eyes.at(slot);
        const auto& look = first[samples > 1];
        if (!eye.look || eye.depth.Get() != depth.Get()) {
            eye.depth = depth;
            eye.look = group(look.kind, {bind(0, frame[clusters::PICTURE]), bind(4, eye.pyramid), bind(10, depth)});
        }
        if (!eye.cover) {
            auto level = bind(11, levels);
            level.size = 16;
            eye.cover = group(covers, {bind(0, frame[clusters::PICTURE]), bind(4, eye.pyramid), level});
        }
        const wgpu::ComputePassDescriptor label{.label = "Pick clusters again"};
        auto pass = encoder.BeginComputePass(&label);
        const auto cover = [&](unsigned level) {
            pass.DispatchWorkgroups((eye.shape.mips[level].y + 7) / 8, (eye.shape.mips[level].z + 7) / 8);
        };
        pass.SetPipeline(look.program);
        pass.SetBindGroup(0, eye.look);
        cover(0);
        pass.SetPipeline(reduce);
        for (std::uint32_t level = 0; level + 1 < eye.shape.levels; ++level) {
            const std::uint32_t at = 256 * level;
            pass.SetBindGroup(0, eye.cover, 1, &at);
            cover(level + 1);
        }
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
        if (!result())
            return;
        pending.slot = slot;
        for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
            pending.ran[turn] = turn == clusters::PICTURE || turns[turn].seedBytes;
        encoder.CopyBufferToBuffer(counters, 0, pending.buffer, 4 * clusters::BINS * clusters::PICTURE, 4 * clusters::BINS);
    }
    // Call after the submission that holds the last pickAgain. Starts its readback.
    void submitted() {
        if (!pending.buffer)
            return;
        const auto [buffer, slot, ran] = std::exchange(pending, {});
        buffer.MapAsync(wgpu::MapMode::Read, 0, sizeof(Reading::counts), wgpu::CallbackMode::AllowSpontaneous,
                        [box = inbox, buffer, slot, ran](wgpu::MapAsyncStatus status, wgpu::StringView) {
                            if (status == wgpu::MapAsyncStatus::Success) {
                                Reading reading{slot, {}};
                                std::memcpy(reading.counts.data(), buffer.GetConstMappedRange(0, sizeof(reading.counts)), sizeof(reading.counts));
                                for (unsigned turn = 0; turn < ran.size(); ++turn)
                                    if (!ran[turn])
                                        reading.counts[turn] = {};
                                box->readings.push_back(reading);
                            }
                            if (buffer.GetMapState() == wgpu::BufferMapState::Mapped)
                                buffer.Unmap();
                            box->idle.push_back(buffer);
                        });
    }

    // For ScenePass::bindCollected.
    [[nodiscard]] const wgpu::Buffer& triangles() const { return indices; }
    [[nodiscard]] const wgpu::Buffer& arguments() const { return args; }
    [[nodiscard]] const wgpu::Buffer& drawnClusters() const { return drawn; }
    [[nodiscard]] const wgpu::Buffer& words() const { return pool; }
    // The counters of the last finished frame of a view.
    [[nodiscard]] const gpu::clusters::Counts& last(unsigned slot) const { return eyes.at(slot).last; }
    [[nodiscard]] std::span<const gpu::clusters::Counts> finished() const { return told; }

  private:
    struct Kind {
        wgpu::BindGroupLayout layout;
        wgpu::PipelineLayout pipeline;
    };
    struct Look {
        Kind kind;
        wgpu::ComputePipeline program;
    };
    using Counts = gpu::clusters::Counts;
    struct Reading {
        unsigned slot;
        Counts counts;
    };
    struct Source { // Of one turn, in `waiting`.
        std::uint64_t seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0;
        unsigned steps = 0;
    };
    struct Inbox { // Outlives the pass while a map is on its way.
        std::vector<Reading> readings;
        std::vector<wgpu::Buffer> idle;
        unsigned made = 0;
    };
    struct Eye {
        wgpu::Buffer pyramid, instances;
        gpu::clusters::Pyramid shape;
        glm::uvec2 pixels{0};
        glm::mat4 before{1};
        std::array<wgpu::BindGroup, gpu::clusters::TURNS> walk, write;
        wgpu::BindGroup look, cover;
        wgpu::TextureView depth;
        Counts last{};
    };
    // Make the buffers as long as this frame needs. The queue keeps an old one until its last frame has run.
    bool fit(const wgpu::Queue& queue, const gpu::clusters::Store& store, const gpu::clusters::Lists& lists, glm::uvec2 pixels) {
        namespace clusters = gpu::clusters;
        using wgpu::BufferUsage;
        bool moved = false;
        const auto own = [&](wgpu::Buffer& at, std::uint64_t bytes, BufferUsage more = BufferUsage::None) {
            const wgpu::BufferDescriptor desc{.usage = BufferUsage::Storage | BufferUsage::CopyDst | more, .size = bytes};
            at = gpu.CreateBuffer(&desc);
            moved = true;
        };
        if (!counters) {
            own(counters, 4ull * clusters::Room::counters(), BufferUsage::CopySrc);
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
        if (!tree || tree.GetSize() < store.treeBytes()) // The store sends all of it again.
            own(tree, store.treeBytes());
        if (!pool || pool.GetSize() < store.poolBytes()) {
            const auto old = pool;
            own(pool, store.poolBytes(), BufferUsage::CopySrc);
            if (old) { // Before the writes of this frame, which the queue runs in order.
                const auto encoder = gpu.CreateCommandEncoder();
                encoder.CopyBufferToBuffer(old, 0, pool, 0, old.GetSize());
                const auto commands = encoder.Finish();
                queue.Submit(1, &commands);
            }
        }
        if (moved) {
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn)
                planGroup[turn] = group(plans, {bind(0, frame[turn]), bind(5, counters), bind(8, args)});
            for (auto& each : eyes)
                each.walk = {};
        }
        return moved;
    }
    Kind kind(std::initializer_list<wgpu::BindGroupLayoutEntry> entries) const {
        Kind made;
        const wgpu::BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.begin()};
        made.layout = gpu.CreateBindGroupLayout(&shape);
        const wgpu::PipelineLayoutDescriptor desc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &made.layout};
        made.pipeline = gpu.CreatePipelineLayout(&desc);
        return made;
    }
    wgpu::BindGroup group(const Kind& of, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = of.layout, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }
    // Whether there is a buffer for the counters of this frame. When the page is behind there is none.
    bool result() {
        if (pending.buffer)
            return true;
        if (inbox->idle.empty()) {
            if (inbox->made == 6)
                return false;
            const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead, .size = sizeof(Counts)};
            inbox->idle.push_back(gpu.CreateBuffer(&desc));
            ++inbox->made;
        }
        pending.buffer = inbox->idle.back();
        inbox->idle.pop_back();
        return true;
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
    wgpu::Device gpu;
    Kind walks, plans, writes, covers;
    // Programs that the browser still compiles, and where they go.
    struct Coming {
        std::vector<wgpu::ComputePipeline> programs;
    };
    std::shared_ptr<Coming> coming;
    std::vector<wgpu::ComputePipeline*> places;
    wgpu::ComputePipeline records, groups, hidden, step, plan, next, retry, bins, write, draws, reduce;
    std::array<Look, 2> first; // One sample, then four.
    wgpu::Buffer tree, pool, counters, items, drawn, args, indices, waiting, levels;
    std::array<wgpu::Buffer, gpu::clusters::TURNS> frame;
    std::array<wgpu::BindGroup, gpu::clusters::TURNS> planGroup;
    std::array<Source, gpu::clusters::TURNS> turns;
    std::vector<Eye> eyes;
    std::vector<gpu::clusters::Counts> told; // Of all frames whose counters the last begin() found.
    std::array<std::vector<unsigned>, gpu::clusters::TURNS> start;
    std::shared_ptr<Inbox> inbox;
    struct {
        wgpu::Buffer buffer;
        unsigned slot = 0;
        std::array<bool, gpu::clusters::TURNS> ran{};
    } pending;
    std::uint64_t largest = 0;
    gpu::clusters::Room room{0};
    gpu::clusters::Growth growth;
    unsigned wanted = 0; // Triangles that the last readings ask for.
};

} // namespace engine::webgpu
