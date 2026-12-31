// SPDX-License-Identifier: MIT
#include "clusters.hpp"
#include "../passes/cluster-walk.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace engine::gpu::vk {
namespace {
using namespace engine::gpu::clusters;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto cs = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto input = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr auto from = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
constexpr auto to = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
constexpr auto uniformBuffer = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
constexpr auto local = Buffer::Placement::local;
constexpr auto dispatchStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transferStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto consumers = dispatchStage | transferStage | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                           VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
constexpr auto shaderAccess = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
constexpr auto reads = shaderAccess | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                       VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;

void publish(VkCommandBuffer cmd, bool readback = false) {
    // All ten kernels share the counters and arguments. Indirect reads
    // finish before the next dispatch changes its arguments in place.
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask = reads | (readback ? VK_ACCESS_HOST_READ_BIT : 0);
    vkCmdPipelineBarrier(cmd, consumers, consumers | (readback ? VK_PIPELINE_STAGE_HOST_BIT : 0), 0, 1, &memory,
                         0, nullptr, 0, nullptr);
}

struct Groups {
    SetLayout bindings;
    Layout layout;
    std::array<VkDescriptorSet, TURNS> sets{};
    void create(VkDevice device, VkDescriptorPool pool, std::initializer_list<unsigned> slots) {
        std::vector<Slot> fields{{0, uniform, cs}};
        for (auto index : slots)
            fields.push_back({index, storage, cs});
        bindings = descriptorLayout(device, fields);
        layout = pipelineLayout(device, {bindings});
        for (auto& set : sets)
            set = allocate(device, pool, bindings);
    }
};

struct Depth {
    Buffer extent, levels;
    std::array<VkDescriptorSet, pyramid::MIPS> mips{};
    SetLayout start, next;
    Layout first, rest;
    Program one, many, reduce;

    Depth(Context& ctx, VkDescriptorPool pool, const std::filesystem::path& directory)
        : extent(ctx, sizeof(pyramid::Constants), uniformBuffer) {
        const auto d = ctx.device;
        start = descriptorLayout(d, {{0, uniform, cs}, {1, storage, cs}, {2, texture, cs}});
        next = descriptorLayout(d, {{0, uniform, cs}, {1, storage, cs}, {3, uniform, cs}});
        first = pipelineLayout(d, {start});
        rest = pipelineLayout(d, {next});
        one = computePipeline(ctx, first, shader(d, directory / "depth-pyramid.spv"));
        many = computePipeline(ctx, first, shader(d, directory / "depth-pyramid4.spv"));
        reduce = computePipeline(ctx, rest, shader(d, directory / "depth-pyramid-reduce.spv"));
        const auto stride = std::max(VkDeviceSize(16), ctx.properties.limits.minUniformBufferOffsetAlignment);
        levels = Buffer(ctx, stride * (mips.size() - 1), uniformBuffer);
        for (unsigned i = 0; i < mips.size(); ++i) {
            mips[i] = allocate(d, pool, i ? next : start);
            bindBuffer(d, mips[i], 0, uniform, extent);
            if (i) {
                const glm::uvec4 previous(i - 1, 0, 0, 0);
                levels.write(&previous, sizeof(previous), stride * (i - 1));
                bindBuffer(d, mips[i], 3, uniform, levels, stride * (i - 1), sizeof(previous));
            }
        }
    }
    void encode(VkCommandBuffer cmd, const Buffer& map, const Image& depth, glm::vec4 screen,
                const pyramid::Pyramid& size, unsigned samples) {
        const auto device = first.device;
        const pyramid::Constants info{screen, size.mips};
        extent.write(&info, sizeof(info));
        bindTexture(device, mips[0], 2, depth.view);
        const auto run = [&](const auto& level, VkPipelineLayout layout, VkPipeline program) {
            const auto set = mips[level.index];
            bindBuffer(device, set, 1, storage, map);
            dispatch(cmd, layout, program, set, level.x, level.y);
            publish(cmd);
        };
        passes::visibility::Depth(samples).record(size, map.size, [&](const auto& level, bool four) {
            run(level, first, four ? many : one);
        }, [&](const auto& level) { run(level, rest, reduce); });
    }
};

struct Turn {
    Buffer frame;
    std::vector<unsigned> counters;
    VkDeviceSize first{}, seeds{}, bytes{};
    Plan plan;
};

struct Eye {
    Buffer farthest;
    glm::mat4 before{1};
    glm::uvec2 pixels{};
    bool reverse{}, fresh{};
    Counts last{};
    Second second;
};

void send(Buffer& buffer, const auto& values, size_t offset = 0) {
    const auto bytes = std::as_bytes(std::span(values));
    if (!bytes.empty())
        buffer.write(bytes.data(), bytes.size(), offset);
}

// The store writes again all tree records after a size change. Its page pool
// only writes new pages, so preserve the old bytes when it grows.
void grow(Context& ctx, Buffer& buffer, VkDeviceSize bytes, bool preserve) {
    if (buffer.size >= bytes)
        return;
    Buffer next(ctx, bytes, input);
    if (buffer.buffer)
        ctx.wait();
    if (preserve && buffer.size) {
        std::vector<std::byte> chunk(std::min<size_t>(size_t(buffer.size), 1u << 20));
        for (size_t offset = 0; offset < buffer.size; offset += chunk.size()) {
            const auto count = std::min(chunk.size(), size_t(buffer.size) - offset);
            buffer.read(chunk.data(), count, offset);
            next.write(chunk.data(), count, offset);
        }
    }
    buffer = std::move(next);
}
} // namespace

struct ClusterPass::State {
    Context& context;
    Pool descriptors;
    Depth depth;
    Groups walk, plans, write;
    Program records, groups, later, step, plan, second, retry, bins, indices, draws;
    SetLayout corners;
    VkDescriptorSet set{};
    Buffer tree, pool, counters, args, items, drawn, triangles, waiting, result;
    std::array<Turn, TURNS> turns;
    std::array<Eye, maxTargets + 1> eyes;
    Growth growth;
    passes::visibility::MemoryWait poolWait, listWait; // For a longer pool and longer lists.
    Room room{0};
    unsigned wanted{}, slot{}, samples{};
    size_t crowd{}, drawCount{};
    VkDeviceSize askBytes{};
    bool pending{}, both{}, looked{}, enlarged{};
    unsigned recorded{};
    Counts latest{};
    std::vector<Counts> told; // Of the frames that finished since the last prepare().
    pyramid::Pyramid size;
    clusters::Constants all;
    glm::vec4 screen{};
    Current current;
    const Lists* lists{};
    std::vector<unsigned> own, stand;

    State(Context& ctx, const std::filesystem::path& directory, const Store& store)
        : context(ctx), descriptors(descriptorPool(ctx.device, 3 * TURNS + pyramid::MIPS + 1,
                                                   {{uniform, 3 * TURNS + 2 * pyramid::MIPS},
                                                    {storage, 17 * TURNS + pyramid::MIPS + 3},
                                                    {texture, 1}})),
          depth(ctx, descriptors, directory),
          counters(ctx, 4ull * Room::counters() + store.mostAskBytes(), input | from | to, local),
          args(ctx, 4ull * Room::arguments(), input | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, local),
          result(ctx, sizeof(Counts) + store.mostAskBytes(), to) {
        const auto d = ctx.device;
        const auto limit = ctx.properties.limits.maxStorageBufferRange;
        growth.most = std::min(growth.most, limit / 12u);
        walk.create(d, descriptors, {1, 2, 3, 4, 5, 6, 7, 12});
        plans.create(d, descriptors, {5, 8});
        write.create(d, descriptors, {1, 2, 3, 5, 7, 9, 12});
        const auto make = [&](const Groups& group, const char* name) {
            return computePipeline(ctx, group.layout,
                                   shader(d, directory / ("cluster-" + std::string(name) + ".spv")));
        };
        records = make(walk, "records");
        groups = make(walk, "groups");
        later = make(walk, "later");
        step = make(plans, "step");
        plan = make(plans, "plan");
        second = make(plans, "again");
        retry = make(plans, "retry");
        bins = make(plans, "bins");
        indices = make(write, "indices");
        draws = make(plans, "draws");
        corners = descriptorLayout(d, {{0, storage, vs}, {1, storage, vs}, {2, storage, vs}});
        set = allocate(d, descriptors, corners);
        for (unsigned i = 0; i < TURNS; ++i) {
            auto& turn = turns[i];
            turn.frame = Buffer(ctx, sizeof(all), uniformBuffer);
            for (const auto& group : {walk.sets[i], plans.sets[i], write.sets[i]}) {
                bindBuffer(d, group, 0, uniform, turn.frame);
                bindBuffer(d, group, 5, storage, counters);
            }
            bindBuffer(d, plans.sets[i], 8, storage, args);
        }
    }

    void collect(Store& store) {
        if (!pending || !context.finished())
            return;
        auto& eye = eyes.at(slot);
        result.read(&latest, sizeof(latest));
        for (unsigned turn = 0; turn < TURNS; ++turn) {
            if (!(recorded & (1u << turn)))
                latest[turn] = {};
            else
                wanted = std::max(wanted, growth.saw(latest[turn], room, turn));
        }
        eye.last = latest;
        if (askBytes) {
            std::vector<unsigned> asks(size_t(askBytes / 4));
            result.read(asks.data(), size_t(askBytes), sizeof(latest));
            store.asked(asks, slot);
        }
        const uint64_t pixels = uint64_t(eye.pixels.x) * eye.pixels.y;
        if (looked)
            eye.second.saw(latest[PICTURE], pixels, eye.second.cuts());
        else
            eye.second.drew(latest[PICTURE], pixels, eye.second.cuts());
        told.push_back(latest);
        pending = false;
    }

    void stock(Store& store) {
        grow(context, tree, store.treeBytes(), false);
        grow(context, pool, store.poolBytes(), true);
    }
    // All three lists or none, because they share `room`.
    void widen(unsigned count) {
        const Room next(count);
        Buffer queue(context, uint64_t(ITEM_BYTES) * next.items(), input | to, local);
        Buffer chosen(context, uint64_t(DRAWN_BYTES) * next.drawn, input, local);
        Buffer corner(context, 12ull * next.triangles, input | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, local);
        if (items.buffer)
            context.wait();
        items = std::move(queue);
        drawn = std::move(chosen);
        triangles = std::move(corner);
        enlarged |= room.triangles != 0;
        room = next;
    }
    // Longer lists are of use, not needed. Without memory for them clusters get coarser and the others rest.
    void lengthen(unsigned count, bool asks) {
        if (asks && count > room.triangles)
            (void)listWait.reserve<OutOfMemory>([&] { widen(count); });
    }
    // Before a view chooses its clusters. It takes memory only where something is missing and waits for the queue only
    // where a buffer that a frame may still read gives way. A frame that still runs is read in prepare().
    void reserve(Store& store, unsigned view, glm::uvec2 pixels, uint64_t detail, size_t objects) {
        collect(store);
        auto& eye = eyes.at(view);
        size = pyramid::Pyramid(pixels);
        screen = glm::vec4(glm::vec2(pixels), 0.f, 0.f);
        const auto need = 4ull * size.texels;
        if (eye.farthest.size < need) {
            Buffer next(context, need, input, local);
            if (eye.farthest.buffer)
                context.wait();
            eye.farthest = std::move(next);
            eye.fresh = false;
        }
        stock(store);
        const auto count = std::min(
            growth.most,
            std::max(wanted, growth.before(room.triangles, std::max(crowd, objects), detail, pixels)));
        if (!room.triangles)
            widen(count);
        else
            lengthen(count, !listWait.rests());
        wanted = 0;
        crowd = 0;
    }
    // After the frame has waited for the queue.
    void upload(Store& store) {
        collect(store);
        lengthen(std::exchange(wanted, 0), !listWait.next());
        bool deeper = !poolWait.next(); // Whether this frame may ask for memory.
        store.turn(PACE, [&](uint64_t bytes) {
            return deeper = deeper && poolWait.reserve<OutOfMemory>([&] { grow(context, pool, bytes, true); });
        });
        stock(store);
        for (const auto& copy : store.copies)
            (copy.pool ? pool : tree).write(copy.bytes.data(), copy.bytes.size(), size_t(copy.to));
        store.copies.clear();
    }
    void begin(const Geometry&, const glm::mat4&, uint64_t, unsigned, bool, bool, bool, Store&);
    void run(VkCommandBuffer, unsigned turn, bool again = false);
};

void ClusterPass::State::begin(const Geometry& geometry, const glm::mat4& vp, uint64_t plain, unsigned count,
                               bool reverse, bool cut, bool test, Store& store) {
    auto& eye = eyes.at(slot);
    const auto pixels = glm::uvec2(screen);
    cut |= pixels != eye.pixels || reverse != eye.reverse;
    if (cut)
        eye.second.forget();
    eye.second.sees(plain, uint64_t(pixels.x) * pixels.y);
    samples = count;
    current.leave();
    drawCount = geometry.draws.size();
    passes::visibility::views(all.views, vp, pixels, lists->changes, [&] { return lists->side; });
    all.mips = size.mips;
    all.before = eye.before;
    const auto d = context.device;
    bindBuffer(d, set, 0, storage, drawn);
    bindBuffer(d, set, 1, storage, pool);
    bindBuffer(d, set, 2, storage, tree);
    askBytes = store.askBytes();
    if (askBytes)
        store.looks();
    recorded = 0;
    VkDeviceSize total = 0;
    for (unsigned i = 0; i < lists->turns(); ++i) {
        auto& turn = turns[i];
        const auto& part = lists->parts[i];
        turn.plan = lists->plan(i, store, room, all.views, eye.last[i]);
        if (i == PICTURE) {
            wanted = std::max(wanted, turn.plan.triangles);
            both = passes::selection::Walk<Program>::again(i, turn.plan.tries, test, part.hides,
                                                           [&] { return eye.second.looks(store.streams()); });
            looked = both && !cut && eye.fresh;
            screen.w = looked ? 1.f : 0.f;
        }
        lists->start(turn.counters, i, turn.plan.error, cut);
        lists->describe(all, i, store, room, screen, count, turn.plan.sure);
        turn.frame.write(&all, offsetof(clusters::Constants, views) + part.views * sizeof(clusters::View));
        turn.first = total;
        turn.seeds = part.seeds.size() * sizeof(glm::uvec4);
        turn.bytes = turn.counters.size() * sizeof(unsigned);
        total += turn.seeds + turn.bytes;
        for (auto group : {walk.sets[i], write.sets[i]}) {
            bindBuffer(d, group, 1, storage, geometry.instances);
            bindBuffer(d, group, 2, storage, tree);
            bindBuffer(d, group, 3, storage, pool);
            bindBuffer(d, group, 7, storage, drawn);
            bindBuffer(d, group, 12, storage, args);
        }
        bindBuffer(d, walk.sets[i], 4, storage, eye.farthest);
        bindBuffer(d, walk.sets[i], 6, storage, items);
        bindBuffer(d, write.sets[i], 9, storage, triangles);
    }
    if (waiting.size < total)
        waiting = Buffer(context, std::bit_ceil(total), from);
    for (unsigned i = 0; i < lists->turns(); ++i) {
        const auto& turn = turns[i];
        send(waiting, lists->parts[i].seeds, size_t(turn.first));
        send(waiting, turn.counters, size_t(turn.first + turn.seeds));
    }
    send(tree, lists->entries);
    send(tree, lists->bodies.rows, lists->entries.size() * sizeof(Entry));
}

void ClusterPass::State::run(VkCommandBuffer cmd, unsigned turn, bool again) {
    const auto& source = turns.at(turn);
    const auto& part = lists->parts[turn];
    publish(cmd);
    if (!again) {
        if (!recorded && askBytes)
            vkCmdFillBuffer(cmd, counters.buffer, 4ull * Room::counters(), askBytes, 0);
        const VkBufferCopy seeds{source.first, 0, source.seeds};
        const VkBufferCopy reset{source.first + source.seeds, 0, source.bytes};
        if (source.seeds)
            vkCmdCopyBuffer(cmd, waiting.buffer, items.buffer, 1, &seeds);
        vkCmdCopyBuffer(cmd, waiting.buffer, counters.buffer, 1, &reset);
        publish(cmd);
    }
    const auto control = [&](const Program& program) {
        dispatch(cmd, plans.layout, program, plans.sets[turn], 1, 1);
        publish(cmd);
    };
    const auto choose = [&](const Program& program, passes::selection::Dispatch call) {
        const auto& group = call.indices ? write : walk;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, group.layout, 0, 1, &group.sets[turn], 0,
                                nullptr);
        vkCmdDispatchIndirect(cmd, args.buffer, call.arguments.offset);
        publish(cmd);
    };
    passes::selection::Walk<Program>::record(turn, part.steps, source.plan.tries, again, args.size,
                                              {second, retry, later, step, records, plan, groups, bins, indices, draws},
                                              control, choose);
    recorded |= 1u << turn;
    if (turn == PICTURE && both && !again)
        return;
    const VkBufferCopy report{0, 4ull * BINS * turn, 4ull * BINS};
    vkCmdCopyBuffer(cmd, counters.buffer, result.buffer, 1, &report);
    if (turn == PICTURE) {
        if (askBytes) {
            const VkBufferCopy requests{4ull * Room::counters(), sizeof(Counts), askBytes};
            vkCmdCopyBuffer(cmd, counters.buffer, result.buffer, 1, &requests);
        }
        publish(cmd, true);
    }
}

const char* ClusterPass::obstacle(const Context& ctx, const Quality& quality, const render::Scene& scene,
                                  const std::filesystem::path& directory) {
    if (const auto* reason = detail::geometryObstacle(quality, scene, directory))
        return reason;
    const auto& limits = ctx.properties.limits;
    if (limits.maxBoundDescriptorSets < 4 || limits.maxUniformBufferRange < sizeof(clusters::Constants) ||
        limits.maxPerStageDescriptorStorageBuffers < 8 || limits.maxDescriptorSetStorageBuffers < 8 ||
        limits.maxComputeWorkGroupCount[0] < 32768 || limits.maxComputeWorkGroupInvocations < 128 ||
        limits.maxComputeWorkGroupSize[0] < 128 || limits.maxStorageBufferRange < 12ull * Room::LEAST)
        return "This Vulkan device does not meet the cluster buffer or dispatch limits";
    return nullptr;
}

ClusterPass::ClusterPass(Context& ctx, const Config& cfg, const Quality& quality)
    : context(ctx), directory(cfg.shaderDirectory),
      store(std::min<uint64_t>(uint64_t(quality.virtualGeometry) << 20,
                               ctx.properties.limits.maxStorageBufferRange),
            ENTRIES) {}
ClusterPass::~ClusterPass() = default;

const char* ClusterPass::reserve(unsigned view, glm::uvec2 pixels, uint64_t detail, size_t objects,
                                 bool& widened) {
    const auto limit = context.properties.limits.maxStorageBufferRange;
    if (store.treeBytes() > limit || 4ull * pyramid::Pyramid(pixels).texels > limit)
        return "The cluster tree or depth pyramid exceeds the Vulkan buffer limit";
    if (const auto* wait = memory.next(SHORT))
        return wait;
    const bool fits = memory.reserve<OutOfMemory>([&] {
        if (!state)
            state = std::make_unique<State>(context, directory, store);
        state->reserve(store, view, pixels, detail, objects);
    });
    widened |= state && std::exchange(state->enlarged, false);
    return fits ? nullptr : SHORT;
}
void ClusterPass::edited() noexcept {
    memory.retry();
    if (state) {
        state->poolWait.retry();
        state->listWait.retry();
    }
}
unsigned ClusterPass::holds(size_t count, unsigned share) {
    auto& p = *state;
    if (count * share > p.room.queue)
        p.crowd = std::max(count, p.crowd);
    return p.room.queue;
}
const Room& ClusterPass::room() const {
    static const Room empty(0);
    return state ? state->room : empty;
}
uint64_t ClusterPass::bytes() const {
    if (!state)
        return 0;
    const auto& p = *state;
    uint64_t total = p.depth.extent.size + p.depth.levels.size;
    for (const auto* buffer :
         {&p.tree, &p.counters, &p.args, &p.items, &p.drawn, &p.triangles, &p.waiting, &p.result})
        total += buffer->size;
    for (const auto& eye : p.eyes)
        total += eye.farthest.size;
    for (const auto& turn : p.turns)
        total += turn.frame.size;
    return total;
}
const Counts& ClusterPass::counts(unsigned slot) {
    static const Counts empty{};
    if (!state || slot >= state->eyes.size())
        return empty;
    state->collect(store);
    return state->eyes[slot].last;
}
std::span<const Counts> ClusterPass::finished() const {
    return state ? std::span<const Counts>(state->told) : std::span<const Counts>();
}
void ClusterPass::feed() {
    (void)memory.reserve<OutOfMemory>([&] {
        if (state)
            state->upload(store);
        else
            store.turn(PACE);
    });
}
void ClusterPass::prepare(unsigned view, const Lists& lists, const Geometry& geometry, const glm::mat4& vp,
                          uint64_t plain, unsigned samples, bool reverse, bool cut, bool test) {
    auto& p = *state;
    memory.refuse(); // Unless this returns.
    p.told.clear(); // Shadow pages have learned from these.
    p.upload(store);
    p.slot = view;
    p.lists = &lists;
    p.screen.z = reverse ? 1.f : 0.f;
    p.begin(geometry, vp, plain, samples, reverse, cut, test, store);
    memory.retry();
}
void ClusterPass::shadow(VkCommandBuffer cmd, size_t change) {
    auto& p = *state;
    for (unsigned turn = SHADOWS; turn < p.lists->turns(); ++turn)
        if (p.lists->changed(turn).data() == &p.lists->changes.at(change) && p.lists->parts[turn].active())
            p.run(cmd, turn);
}
void ClusterPass::page(size_t change, bool movers) {
    auto& p = *state;
    p.current.enter(*p.lists, Lists::page(change, movers), p.drawCount, Current::Rounds::first);
}
void ClusterPass::camera(VkCommandBuffer cmd) {
    auto& p = *state;
    p.run(cmd, PICTURE);
    p.current.enter(*p.lists, Lists::CAMERA, p.drawCount, Current::Rounds::first);
}
passes::GatheredDraws ClusterPass::gathered() const {
    auto& p = *state;
    return {p.current, unsigned(p.lists->parts[PICTURE].bins.size()), p.args.size, p.own, p.stand};
}
bool ClusterPass::again() const {
    return state->both;
}
void ClusterPass::recover(VkCommandBuffer cmd, const Image& depth) {
    auto& p = *state;
    p.depth.encode(cmd, p.eyes[p.slot].farthest, depth, p.screen, p.size, p.samples);
    p.run(cmd, PICTURE, true);
    p.current.rounds = Current::Rounds::both;
}
void ClusterPass::submitted() noexcept {
    auto& p = *state;
    auto& eye = p.eyes[p.slot];
    eye.before = p.all.views[Lists::CAMERA].vp;
    eye.pixels = glm::uvec2(p.screen);
    eye.reverse = p.screen.z != 0;
    eye.fresh = p.both;
    p.pending = true;
    p.current.leave();
    p.lists = nullptr;
}

struct ClusterDraw::State {
    Graphics profile{};
    VkDescriptorSetLayout frame{};
    std::string stock, host, camera;
    bool page{};
    std::vector<std::string> shaders;
    // Set 2 holds either the host's resources or the lobe maps. The independent
    // and packed shaders share that layout, but not the same pipeline.
    enum Variant { ordinary, independent, packed };
    std::array<Layout, 2> layouts;
    using Variants = std::array<std::array<Program, 4>, 3>;
    std::vector<Variants> programs, biased;

    Program& pipeline(const Context& ctx, const std::filesystem::path& directory, const Geometry& geometry,
                      VkDescriptorSetLayout corners, int id, bool two, bool layer, Variant variant,
                      bool upscale) {
        const auto device = ctx.device;
        auto& cache = upscale ? biased : programs;
        if (cache.empty())
            cache.resize(1 + shaders.size());
        auto& program =
            cache.at(id < 0 ? 0u : unsigned(id) + 1)[variant][unsigned(two) + 2 * unsigned(layer)];
        const bool mapped = !page && variant != ordinary;
        auto& layout = layouts[mapped];
        if (program)
            return program;
        if (!layout) {
            SetLayout empty;
            VkDescriptorSetLayout extra = VK_NULL_HANDLE;
            if (mapped)
                extra = geometry.lobes->layout;
            else if (geometry.terrain)
                extra = geometry.terrain->layout;
            else if (geometry.pictures)
                extra = geometry.pictures->layout;
            else {
                empty = descriptorLayout(device, {});
                extra = empty;
            }
            layout = pipelineLayout(device, {frame, geometry.materials, extra, corners});
        }
        auto g = profile;
        g.layout = layout;
        g.twoSided = two;
        g.clusterLayer = layer;
        const auto stage = page ? "cluster-page" : "cluster-scene";
        std::string vertex = std::string(stage) + "-vs";
        auto pixel = stock;
        std::string prefix;
        if (id >= 0) {
            const auto& name = shaders.at(size_t(id));
            if (detail::movesVertices(directory, name))
                vertex = detail::materialVertexProgram(name, stage);
            auto stem = host;
            if (name == terrainLayersShader && stem.starts_with("occlusion-"))
                stem.erase(0, 10);
            prefix = "material-" + name + "-";
            pixel = camera + prefix + stem;
        }
        // Cluster selection requires shadow pages. The scatter MRT already
        // names its packed pixel program, and the caster uses no map set.
        if (variant != ordinary && !g.scatterSurface)
            pixel =
                page ? "lobes-page-ps" : MaterialPass::lobeCamera(camera, prefix, variant == packed, true);
        // The FSR camera changes texture bias in the fragment program.
        // Keep the vertex pulling and corner layout of the same cluster.
        if (upscale && !pixel.empty())
            pixel = "upscale-camera-" + pixel;
        const auto path = (g.bakedLight ? "baked-" : "") + vertex + ".spv";
        const auto vertexShader = shader(device, directory / path);
        Module fragment;
        if (!pixel.empty())
            fragment = shader(device, directory / (pixel + ".spv"));
        g.vs = vertexShader;
        g.ps = fragment;
        program = graphics(ctx, g);
        return program;
    }
};

ClusterDraw::ClusterDraw() = default;
ClusterDraw::~ClusterDraw() = default;
void ClusterDraw::configure(Graphics profile, VkDescriptorSetLayout frame, const Quality& quality,
                            std::string stock, std::string host, bool page) {
    if (!quality.virtualGeometry)
        return;
    state = std::make_unique<State>();
    auto& p = *state;
    profile.mesh = false;
    profile.numbered = false;
    profile.vs = profile.ps = VK_NULL_HANDLE;
    p.profile = profile;
    p.frame = frame;
    p.stock = std::move(stock);
    p.host = std::move(host);
    p.page = page;
    p.shaders = quality.shaders;
    if (!profile.depthOnly && !page)
        p.camera = MaterialPass::camera(quality, profile.rayShadows).name({});
}

void ClusterDraw::draw(VkCommandBuffer cmd, ClusterPass& picks, const Geometry& geometry,
                       std::span<const VkDescriptorSet> materials, std::span<const unsigned> ids, Selection selection) {
    auto& p = *picks.state;
    if (ids.empty())
        return;
    vkCmdBindIndexBuffer(cmd, p.triangles.buffer, 0, VK_INDEX_TYPE_UINT32);
    for (const auto id : ids) {
        const auto bin = p.current.bin(id);
        const auto material = geometry.draws.at(id).material;
        const auto& m = geometry.source.materials.at(material);
        const bool lobed = selection.lobes && selection.programs.usesLobes(m);
        const bool mapped = state->profile.scatterSurface || (lobed && selection.programs.lobeLayout);
        const auto variant = mapped && geometry.lobes->packed ? State::packed
                             : lobed                          ? State::independent
                                                              : State::ordinary;
        const auto& program =
            state->pipeline(p.context, picks.directory, geometry, p.corners, m.shader, m.doubleSided,
                            selection.layer && !state->profile.depthOnly, variant, selection.upscale);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
        const auto bind = [&](unsigned at, VkDescriptorSet set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state->layouts[mapped], at, 1, &set,
                                    0, nullptr);
        };
        if (selection.copy)
            bind(0, selection.copy->set(lobed && m.lobes.transmission > 0,
                                        detail::seesBehind(selection.seeing, m.shader)));
        bind(1, materials[material]);
        if (mapped)
            bind(2, geometry.lobes->sets.at(material));
        else if (m.shader >= 0 && geometry.terrain)
            bind(2, geometry.terrain->set(material));
        else if (m.shader >= 0 && geometry.pictures)
            bind(2, geometry.pictures->set);
        bind(3, p.set);
        passes::selection::draw(bin, unsigned(p.lists->parts[PICTURE].bins.size()), p.current.rounds, p.args.size,
                                [&](VkDeviceSize offset) {
            constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
            static_assert(stride == sizeof(gpu::visibility::Indexed));
            vkCmdDrawIndexedIndirect(cmd, p.args.buffer, offset, 1, stride);
        });
    }
    vkCmdBindIndexBuffer(cmd, geometry.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
}
} // namespace engine::gpu::vk
