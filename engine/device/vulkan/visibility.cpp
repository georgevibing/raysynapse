// SPDX-License-Identifier: MIT
#include "visibility.hpp"
#include "draws.hpp"
#include "../passes/visibility.hpp"
#include "../transport.hpp"
#include <algorithm>
#include <bit>
#include <optional>

namespace engine::gpu::vk {
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto input = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr auto vertex = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
constexpr auto indirect = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
constexpr auto constants = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
void barrier(VkCommandBuffer cmd, VkPipelineStageFlags dst = stage,
             VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = access;
    vkCmdPipelineBarrier(cmd, stage, dst, 0, 1, &memory, 0, nullptr, 0, nullptr);
}
struct Kernel {
    SetLayout bindings;
    Layout layout;
    Program program;
    void create(const Context& ctx, const Config& cfg, const char* name, std::initializer_list<Slot> slots) {
        const auto device = ctx.device;
        bindings = descriptorLayout(device, slots);
        layout = pipelineLayout(device, {bindings});
        program = computePipeline(ctx, layout,
                                  shader(device, cfg.shaderDirectory / (std::string(name) + ".spv")));
    }
};
} // namespace

struct Visibility::State {
    static constexpr unsigned flights = Context::maxFlights;
    Context& context;
    Kernel first, reduce, test, starts, draws;
    passes::visibility::Depth depth;
    passes::visibility::Writer writer;
    std::optional<passes::visibility::Occlusion> work;
    passes::visibility::MemoryWait memory;
    Buffer levels;
    Buffer farthest, prefixes, objects, args;
    Pool pool;
    struct Flight {
        Buffer extent, frame, groups;
        Buffer boxes, commands, bits, expected;
        std::array<VkDescriptorSet, pyramid::MIPS> mips{};
        VkDescriptorSet testSet{}, prefixSet{}, drawSet{};
        pyramid::Pyramid size;
        unsigned view{}, words{}, tested{};
        uint64_t serial{};
        bool pending = false;
    };
    std::array<Flight, flights> slots;
    unsigned activeSlot = 0;
    passes::visibility::Bindings bindings() const {
        const auto& s = slots[activeSlot];
        const auto binding = [](const Buffer& b) {
            return passes::visibility::Binding{reinterpret_cast<uintptr_t>(b.buffer), b.size};
        };
        return {binding(s.bits), binding(prefixes), binding(objects), binding(args), binding(s.frame),
                binding(s.boxes), binding(s.groups), binding(s.commands), binding(s.expected)};
    }
    struct Eye {
        std::vector<unsigned> seen;
        std::array<unsigned, hidden::COUNTS> counts{};
    };
    std::array<Eye, maxTargets + 1> eyes{};
    std::vector<unsigned> guess;

    State(Context& ctx, const Config& cfg, VkSampleCountFlagBits samples) : context(ctx), depth(unsigned(samples)) {
        const auto device = ctx.device;
        first.create(ctx, cfg, depth.four ? "depth-pyramid4" : "depth-pyramid",
                     {{0, uniform, compute}, {1, storage, compute}, {2, texture, compute}});
        reduce.create(ctx, cfg, "depth-pyramid-reduce",
                      {{0, uniform, compute}, {1, storage, compute}, {3, uniform, compute}});
        test.create(
            ctx, cfg, "hidden-test",
            {{0, uniform, compute}, {1, storage, compute}, {2, storage, compute}, {4, storage, compute}});
        starts.create(ctx, cfg, "hidden-starts",
                      {{0, uniform, compute}, {3, storage, compute}, {4, storage, compute}});
        draws.create(ctx, cfg, "hidden-draws",
                     {{0, uniform, compute},
                      {3, storage, compute},
                      {5, storage, compute},
                      {6, storage, compute},
                      {7, storage, compute}});
        constexpr unsigned n = pyramid::MIPS;
        pool = descriptorPool(device, flights * (n + 3),
                              {{uniform, flights * (2 * n + 3)},
                               {storage, flights * (n + 9)},
                               {texture, flights}});
        const auto stride = std::max(VkDeviceSize(16), ctx.properties.limits.minUniformBufferOffsetAlignment);
        levels = Buffer(ctx, stride * (n - 1), constants);
        for (unsigned i = 1; i < n; ++i) {
            const glm::uvec4 from(i - 1, 0, 0, 0);
            levels.write(&from, sizeof(from), (i - 1) * stride);
        }
        for (auto& s : slots) {
            s.extent = Buffer(ctx, sizeof(pyramid::Constants), constants);
            s.frame = Buffer(ctx, sizeof(hidden::Constants), constants);
            s.groups = Buffer(ctx, sizeof(VkDispatchIndirectCommand), indirect);
            s.testSet = allocate(device, pool, test.bindings);
            s.prefixSet = allocate(device, pool, starts.bindings);
            s.drawSet = allocate(device, pool, draws.bindings);
            for (unsigned i = 0; i < n; ++i) {
                s.mips[i] = allocate(device, pool, i ? reduce.bindings : first.bindings);
                bindBuffer(device, s.mips[i], 0, uniform, s.extent);
                if (i)
                    bindBuffer(device, s.mips[i], 3, uniform, levels, (i - 1) * stride, sizeof(glm::uvec4));
            }
            for (const auto set : {s.testSet, s.prefixSet, s.drawSet})
                bindBuffer(device, set, 0, uniform, s.frame);
        }
    }
    void grow(Buffer& b, VkDeviceSize bytes, VkBufferUsageFlags usage, bool local = false,
              bool hysteresis = true) {
        if (b.size >= bytes)
            return;
        const auto limit = context.properties.limits.maxStorageBufferRange;
        detail::requireBuffer(bytes, limit, "Vulkan occlusion culling");
        VkDeviceSize target = bytes;
        if (hysteresis) {
            constexpr VkDeviceSize minAlloc = 4096;
            constexpr VkDeviceSize doubleCap = VkDeviceSize(256) << 10;
            if (bytes <= doubleCap) {
                target = std::bit_ceil(std::max(bytes, minAlloc));
            } else {
                const VkDeviceSize slack = std::min(bytes / 4, doubleCap);
                target = bytes <= limit - slack ? bytes + slack : limit;
            }
            target = std::min<VkDeviceSize>(target, limit);
        }
        if (local && b.buffer)
            context.wait();
        Buffer next(context, target, usage, local ? Buffer::Placement::local : Buffer::Placement::mapped);
        b = std::move(next);
    }
    void collect() {
        // Never wait on a visibility statistic. Collect retired flights in
        // submission order so a newer result for the same view wins.
        std::array<unsigned, flights> order{};
        for (unsigned i = 0; i < flights; ++i)
            order[i] = i;
        std::ranges::sort(order, {}, [&](unsigned i) { return slots[i].serial; });
        for (unsigned i : order) {
            auto& s = slots[i];
            if (!s.pending || !context.finished(s.serial))
                continue;
            auto& eye = eyes.at(s.view);
            eye.seen.resize(s.words);
            s.bits.read(eye.seen.data(), 4 * s.words, 4 * hidden::SHOWS * s.words);
            s.bits.read(eye.counts.data(), sizeof(eye.counts), 4 * hidden::PARTS * s.words);
            s.pending = false;
        }
    }
};

Visibility::Visibility(Context& ctx, const Config& cfg, VkSampleCountFlagBits samples)
    : state(std::make_unique<State>(ctx, cfg, samples)) {}
Visibility::~Visibility() = default;

bool Visibility::prepare(hidden::Plan& plan, unsigned view, const glm::mat4& vp, VkExtent2D viewport,
                         bool reverse, const Image& depth, unsigned flight) {
    auto& p = *state;
    p.collect();
    auto& s = p.slots[flight];
    if (s.pending)
        throw std::logic_error("Visibility lists are still in flight");
    p.activeSlot = flight;
    s.view = view;
    s.tested = unsigned(plan.boxes.size());
    s.words = plan.words();
    s.size = pyramid::Pyramid({viewport.width, viewport.height});
    const glm::vec4 screen{float(viewport.width), float(viewport.height), reverse ? 1.f : 0.f, 0};
    const pyramid::Constants extent{screen, s.size.mips};
    static_assert(sizeof(VkDrawIndexedIndirectCommand) == hidden::Storage::stride);
    const hidden::Storage need(s.tested, s.words);
    const bool fits = p.memory.reserve<OutOfMemory>(plan, [&] {
        p.grow(p.farthest, 4ull * s.size.texels, input, true, false);
        p.grow(s.boxes, need.boxes, input);
        p.grow(s.bits, need.bits, input);
        p.grow(p.prefixes, need.prefixes, input, true);
        p.grow(s.expected, need.objects, vertex);
        p.grow(s.commands, need.commands, input);
        p.grow(p.objects, need.objects, input | vertex, true);
        p.grow(p.args, need.arguments, input | indirect, true);
    });
    if (!fits)
        return false;
    auto& work = p.work.emplace();
    const auto data = work.prepare(p.writer, p.bindings(), plan, p.eyes.at(view).seen, p.guess,
                                   vp, screen, s.size.mips);
    s.frame.write(&data, sizeof(data));
    s.extent.write(&extent, sizeof(extent));
    s.boxes.write(plan.boxes.data(), s.tested * sizeof(hidden::Box));
    s.bits.write(p.guess.data(), 4 * p.guess.size());
    const auto d = p.context.device;
    bindTexture(d, s.mips[0], 2, depth.view);
    for (unsigned i = 0; i < s.size.levels; ++i)
        bindBuffer(d, s.mips[i], 1, storage, p.farthest);
    bindBuffer(d, s.testSet, 1, storage, s.boxes);
    bindBuffer(d, s.testSet, 2, storage, p.farthest);
    bindBuffer(d, s.testSet, 4, storage, s.bits);
    bindBuffer(d, s.prefixSet, 3, storage, p.prefixes);
    bindBuffer(d, s.prefixSet, 4, storage, s.bits);
    bindBuffer(d, s.drawSet, 3, storage, p.prefixes);
    bindBuffer(d, s.drawSet, 5, storage, s.commands);
    bindBuffer(d, s.drawSet, 6, storage, p.objects);
    bindBuffer(d, s.drawSet, 7, storage, p.args);
    return true;
}
const char* Visibility::waits() noexcept {
    return state->memory.next();
}
void Visibility::edited() noexcept {
    state->memory.retry();
}

void Visibility::lend(DrawSources& to) const {
    const auto& p = *state;
    to.expected = p.slots[p.activeSlot].expected.buffer;
    to.counted = p.objects.buffer;
    to.tested = p.args.buffer;
}

void Visibility::encode(VkCommandBuffer cmd) {
    auto& p = *state;
    const auto& s = p.slots[p.activeSlot];
    if (p.context.inFlight()) {
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,
                             stage | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                 VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             stage, 0, 1, &ready, 0, nullptr, 0, nullptr);
    }
    const auto fill = [&](const auto& level, const Kernel& kernel) {
        dispatch(cmd, kernel.layout, kernel.program, s.mips[level.index], level.x, level.y);
        barrier(cmd);
    };
    p.depth.record(s.size, p.farthest.size, [&](const auto& level, bool) { fill(level, p.first); },
                   [&](const auto& level) { fill(level, p.reduce); });
    p.work.value().record(p.bindings(), [&](unsigned groups) {
        dispatch(cmd, p.test.layout, p.test.program, s.testSet, groups, 1);
        barrier(cmd);
    }, [&](unsigned groups) {
        dispatch(cmd, p.starts.layout, p.starts.program, s.prefixSet, groups, 1);
        barrier(cmd);
    }, [&] {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.draws.program);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.draws.layout, 0, 1, &s.drawSet, 0,
                                nullptr);
        vkCmdDispatchIndirect(cmd, s.groups.buffer, 0);
    });
    barrier(cmd,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                VK_ACCESS_HOST_READ_BIT);
}

void Visibility::close(const hidden::Plan& plan) {
    // All mapped writes finish before vkQueueSubmit. The draw list is known
    // only after material runs have been recorded, so dispatch it indirectly.
    auto& s = state->slots[state->activeSlot];
    const auto groups = state->work.value().close(state->bindings(), plan);
    static_assert(sizeof(groups) == sizeof(VkDispatchIndirectCommand));
    s.groups.write(groups.data(), sizeof(groups));
    if (!plan.commands.empty())
        s.commands.write(plan.commands.data(), plan.commands.size() * sizeof(hidden::Command));
    if (!plan.list.empty())
        s.expected.write(plan.list.data(), plan.list.size() * sizeof(unsigned));
}
void Visibility::submitted(uint64_t serial) {
    auto& s = state->slots[state->activeSlot];
    s.serial = serial;
    s.pending = true;
}
std::span<const unsigned> Visibility::counts(unsigned view) {
    state->collect();
    return state->eyes.at(view).counts;
}
uint64_t Visibility::bytes() const noexcept {
    const auto& p = *state;
    uint64_t sum = p.levels.size + p.farthest.size + p.prefixes.size + p.objects.size + p.args.size;
    for (const auto& s : p.slots)
        for (const auto* b : {&s.extent, &s.frame, &s.groups, &s.boxes, &s.commands, &s.bits, &s.expected})
            sum += b->size;
    return sum;
}
uint64_t Visibility::extraBytes() const noexcept {
    const auto& p = *state;
    uint64_t sum = 0;
    for (unsigned k = 1; k < State::flights; ++k) {
        const auto& s = p.slots[k];
        for (const auto* b : {&s.extent, &s.frame, &s.groups, &s.boxes, &s.commands, &s.bits, &s.expected})
            sum += b->size;
    }
    return sum;
}
} // namespace engine::gpu::vk
