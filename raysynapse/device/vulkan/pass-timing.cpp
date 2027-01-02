// SPDX-License-Identifier: MIT
#include "pass-timing.hpp"
#include "../pass-markers.hpp"
#include "graphics.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace raysynapse::gpu::vk {
// Places the submissions of one queue on the CPU clock with a common offset, so that they keep their real distance.
// Profiler::addPasses counts only time after the passes it already has. If each submission began at its own send time,
// one that had to wait for an earlier one would lose the time of that wait. Vulkan 1.1 does not relate the two clocks.
// Work starts after it was sent, so the offset is the smallest one seen.
struct GpuClock {
    double period{}; // Nanoseconds per device tick.
    uint64_t mask{};
    uint64_t ticks{}; // The newest start on both clocks.
    int64_t time{};
    bool known = false;

    int64_t start(uint64_t first, int64_t sent) {
        const double late = double(time - sent) + double((first - ticks) & mask) * period;
        // A wrapped or reset counter gives a start before the submission or more than a second after it.
        time = known && late >= 0 && late <= 1e9 ? sent + std::llround(late) : sent;
        ticks = first;
        known = true;
        return time;
    }
};

struct PassTimer::Queries {
    static constexpr uint32_t capacity = gpu::detail::BoundaryMarkers::capacity;
    struct Slot {
        Owner<VkQueryPool, vkDestroyQueryPool> pool;
        std::array<render::ProfileSpan, gpu::detail::MarkerId::limit> spans{};
        gpu::detail::BoundaryMarkers markers;
        uint64_t serial{};
        int64_t sent{};
        bool pending = false;

        void collect(VkDevice device, GpuClock& clock, render::Profiler& profiler) {
            const auto period = clock.period;
            const auto mask = clock.mask;
            // Context::beginSlot already waited for this slot's previous submission.
            // Never request a blocking read, and never publish a partial result.
            std::array<uint64_t, capacity> ticks;
            const auto status = vkGetQueryPoolResults(device, pool, 0, markers.queries(), sizeof(ticks), ticks.data(),
                                                      sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
            if (status == VK_NOT_READY)
                return;
            check(status, "Read Vulkan pass timestamps");

            const auto now = render::detail::profileNow();
            const double window = double(now) - double(sent);
            if (window <= 0 || window >= (double(mask) + 1) * period)
                return; // Cannot distinguish more than one full counter period.
            const auto start = clock.start(ticks[0], sent);
            int64_t begin = start;
            for (uint32_t i = 0; i < markers.count(); ++i) {
                // Subtract before scaling to retain precision and handle a wrap.
                const double elapsed = double((ticks[i + 1] - ticks[0]) & mask) * period;
                if (elapsed > window + period || elapsed >= double(INT64_MAX) - double(start))
                    return;
                const int64_t end = start + std::llround(elapsed);
                if (end < begin)
                    return;
                spans[i].begin = begin;
                spans[i].end = end;
                begin = end;
            }
            if (begin > start)
                profiler.addPasses(markers.ticket(), {spans.data(), markers.count()});
        }
    };
    std::array<Slot, Context::maxFlights> slots;
    GpuClock clock;
};

PassTimer::PassTimer(Context& owner) : context(owner) {}
PassTimer::~PassTimer() = default;

void PassTimer::create() {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &count, families.data());
    const auto bits = context.family < count ? families[context.family].timestampValidBits : 0u;
    const double period = context.properties.limits.timestampPeriod;
    if (!bits || bits > 64 || !std::isfinite(period) || period <= 0) {
        supported = false;
        return;
    }
    auto next = std::make_unique<Queries>();
    next->clock.period = period;
    next->clock.mask = UINT64_MAX >> (64 - bits);
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = Queries::capacity;
    for (auto& slot : next->slots)
        slot.pool = decltype(slot.pool)::make(context.device, "Create Vulkan pass timestamps",
                                              vkCreateQueryPool, &info);
    queries = std::move(next);
}

void PassTimer::start(VkCommandBuffer cmd, unsigned slot) {
    active = slot;
    recording = VK_NULL_HANDLE; // Also forget an abandoned recording.
    auto* const profiler = render::Profiler::active();
    if (queries) {
        std::array<unsigned, Context::maxFlights> order{};
        for (unsigned i = 0; i < Context::maxFlights; ++i)
            order[i] = i;
        std::ranges::sort(order, {}, [&](unsigned i) { return queries->slots[i].serial; });
        for (unsigned i : order) {
            auto& q = queries->slots[i];
            if (!q.pending)
                continue;
            if (i != slot && !context.finished(q.serial))
                continue;
            q.pending = false;
            if (profiler)
                q.collect(context.device, queries->clock, *profiler);
        }
    }
    if (!profiler || !profiler->ticket() || !supported)
        return;
    if (!queries)
        create();
    if (queries) {
        auto& q = queries->slots[slot];
        q.markers.reset(profiler->ticket());
        recording = cmd;
        // Reset outside every render pass. No host reset feature is needed.
        vkCmdResetQueryPool(cmd, q.pool, 0, Queries::capacity);
    }
}

VkCommandBuffer PassTimer::begin() {
    const auto cmd = context.begin();
    start(cmd, 0);
    return cmd;
}

VkCommandBuffer PassTimer::beginSlot(unsigned slot) {
    const auto cmd = context.beginSlot(slot);
    start(cmd, slot);
    return cmd;
}

void PassTimer::mark(const char* name) {
    auto& q = queries->slots[active];
    const auto id = q.markers.append(name);
    if (!id) {
        recording = VK_NULL_HANDLE; // Omit an oversized submission in full.
        return;
    }
    // Adjacent passes share a boundary. This measures the increment in
    // completion time and avoids charging overlapping work twice.
    const auto stage = id.ordinal ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    vkCmdWriteTimestamp(recording, stage, q.pool, id.ordinal);
    q.spans[id.ordinal].name = id.label;
}

void PassTimer::submit(VkImage display, VkExtent2D extent) {
    const auto cmd = std::exchange(recording, VkCommandBuffer{});
    auto* q = queries ? &queries->slots[active] : nullptr;
    const bool measured = cmd && q && q->markers.queries();
    if (measured)
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, q->pool, q->markers.count());
    if (display)
        context.present(display, extent);
    if (measured)
        q->sent = render::detail::profileNow();
    context.submit();
    if (measured) {
        q->serial = context.submittedSerial();
        q->pending = true;
    }
}
} // namespace raysynapse::gpu::vk
