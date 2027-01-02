#pragma once

#include "own.hpp"
#include "../pass-markers.hpp"
#include "../../render/profile.hpp"
#include <webgpu/webgpu_cpp.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace raysynapse::webgpu {
// Times the passes of a frame while a render::Profiler records, without cost otherwise. Results arrive
// several frames later without blocking. Browsers quantize timestamps, Chrome to 0.1 ms.
class PassTimer {
  public:
    // Two submissions in each of four frames whose results have not arrived.
    static constexpr unsigned SLOTS = 8, PASSES = gpu::detail::MarkerId::limit;

    explicit PassTimer(const Device& device) : gpu(device), able(device.HasFeature(wgpu::FeatureName::TimestampQuery)) {}
    PassTimer(const PassTimer&) = delete;
    PassTimer& operator=(const PassTimer&) = delete;

    // Timing of one submission. Passes that begin during its lifetime are timed.
    class Submission {
      public:
        explicit Submission(PassTimer& owner) : timer(owner) {
            timer.open();
            current = timer.slot ? &timer : nullptr;
            passes.clear();
        }
        ~Submission() {
            if (timer.slot)
                timer.slot->markers.reset(0);
            timer.slot = nullptr;
            current = nullptr;
        }
        // Seal the timed encoder just before submitting it. Never resolve an abandoned recording.
        void seal(const wgpu::CommandEncoder& encoder) {
            current = nullptr;
            if (!timer.slot || !timer.slot->markers.queries())
                return;
            // Either command buffer can be discarded while a later map still succeeds.
            // Independently poison two words, then let each submission clear its own.
            constexpr std::array<std::uint32_t, 2> pending{1, 1};
            const auto bytes = timer.slot->markers.queries() * sizeof(std::uint64_t);
            timer.gpu.GetQueue().WriteBuffer(timer.slot->staging, bytes, pending.data(), sizeof(pending));
            encoder.ClearBuffer(timer.slot->staging, bytes, sizeof(std::uint32_t));
            sealed = true;
        }
        // Call after the commands were submitted.
        void sent() {
            if (sealed)
                timer.sent();
        }
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

      private:
        PassTimer& timer;
        bool sealed = false;
    };

    // Null for a pass that is not timed.
    static const wgpu::PassTimestampWrites* next(wgpu::StringView label) {
        const auto* name = label.data ? label.data : "Pass";
        gpu::detail::PairedMarkers::remember(passes, name);
        if (!current)
            return nullptr;
        auto& timer = *current;
        const auto id = timer.slot->markers.append(name);
        if (!id)
            return nullptr;
        const auto at = timer.slot->first + timer.slot->markers.first(id);
        timer.writes = {.querySet = timer.queries, .beginningOfPassWriteIndex = at, .endOfPassWriteIndex = at + 1};
        return &timer.writes;
    }

    // Pass names of the newest submission, for the device loss report.
    [[nodiscard]] static const std::vector<const char*>& last() { return passes; }

  private:
    enum class State { free, pending, ready, failed };
    struct Slot {
        wgpu::Buffer staging;
        std::shared_ptr<std::atomic<State>> state = std::make_shared<std::atomic<State>>(State::free);
        gpu::detail::PairedMarkers markers;
        unsigned first = 0;
        std::uint64_t serial = 0; // Order of submission.
        std::int64_t sent = 0;
    };
    static constexpr unsigned QUERIES = gpu::detail::PairedMarkers::capacity;
    static_assert(SLOTS * QUERIES <= 4096); // The largest query set that WebGPU allows.
    static constexpr std::uint64_t BYTES = QUERIES * sizeof(std::uint64_t);
    static inline PassTimer* current = nullptr;
    static inline std::vector<const char*> passes;

    void open() {
        slot = nullptr;
        auto* const profiler = render::Profiler::active();
        if (!able || !profiler)
            return;
        if (!queries && !create())
            return;
        // In submission order, and none before an earlier one has arrived. Profiler::addPasses counts only time after the
        // passes it already has, so a later list of a frame that came first would cut an earlier one.
        std::array<Slot*, SLOTS> submitted{};
        std::ranges::transform(slots, submitted.begin(), [](Slot& one) { return &one; });
        std::ranges::sort(submitted, {}, &Slot::serial);
        for (auto* const ready : submitted) {
            if (ready->state->load() == State::pending)
                break;
            collect(*ready, *profiler);
        }
        if (!profiler->ticket())
            return;
        // When all slots wait for results, this frame is not timed.
        const auto free = std::ranges::find_if(slots, [](const Slot& s) { return s.state->load() == State::free; });
        if (free == slots.end())
            return;
        slot = &*free;
        slot->markers.reset(profiler->ticket());
    }
    // One shared query set, because some drivers support only a few.
    bool create() {
        const wgpu::QuerySetDescriptor set{.label = "Pass times", .type = wgpu::QueryType::Timestamp, .count = SLOTS * QUERIES};
        const wgpu::BufferDescriptor desc{.label = "Pass times", .usage = wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc,
                                          .size = SLOTS * BYTES};
        queries = gpu.CreateQuerySet(&set);
        resolved = gpu.CreateBuffer(&desc);
        able = queries && resolved;
        for (unsigned i = 0; i < SLOTS && able; ++i) {
            const wgpu::BufferDescriptor read{.label = "Pass times readback", .usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst,
                                              .size = BYTES + sizeof(std::uint64_t)};
            slots[i].staging = gpu.CreateBuffer(&read);
            slots[i].first = i * QUERIES;
            able = able && slots[i].staging;
        }
        return able;
    }
    // Resolved in a separate submission, because some drivers write the last timestamps only after the
    // first one has completed.
    void sent() {
        if (!slot)
            return;
        auto& own = *std::exchange(slot, nullptr);
        own.serial = ++serial;
        own.sent = render::detail::profileNow();
        const auto count = own.markers.queries();
        const auto bytes = count * sizeof(std::uint64_t);
        const auto offset = std::uint64_t(own.first) * sizeof(std::uint64_t);
        const auto encoder = gpu.CreateCommandEncoder();
        encoder.ResolveQuerySet(queries, own.first, count, resolved, offset);
        encoder.CopyBufferToBuffer(resolved, offset, own.staging, 0, bytes);
        encoder.ClearBuffer(own.staging, bytes + sizeof(std::uint32_t), sizeof(std::uint32_t));
        const auto commands = encoder.Finish();
        gpu.GetQueue().Submit(1, &commands);
        own.state->store(State::pending);
        own.staging.MapAsync(wgpu::MapMode::Read, 0, bytes + sizeof(std::uint64_t), wgpu::CallbackMode::AllowSpontaneous,
                             [state = own.state](wgpu::MapAsyncStatus status, wgpu::StringView) {
                                 state->store(status == wgpu::MapAsyncStatus::Success ? State::ready : State::failed);
                             });
    }
    void collect(Slot& from, render::Profiler& profiler) {
        const auto state = from.state->load();
        if (state != State::ready && state != State::failed)
            return;
        from.state->store(State::free);
        if (state == State::failed)
            return;
        std::array<std::uint64_t, QUERIES + 1> times{};
        const auto count = from.markers.queries();
        const auto read = from.staging.ReadMappedRange(0, times.data(), (count + 1) * sizeof(std::uint64_t));
        from.staging.Unmap();
        if (read != wgpu::Status::Success || times[count] != 0)
            return;
        spans.clear();
        std::int64_t first = INT64_MAX;
        from.markers.each([&](gpu::detail::MarkerId id) {
            const auto i = from.markers.first(id);
            const auto begin = std::int64_t(times[i]), end = std::int64_t(times[i + 1]);
            if (!begin || end < begin) // Not written, or the GPU clock was reset.
                return;
            first = (std::min)(first, begin);
            spans.push_back({id.label, begin, end, 0, 0, render::ZoneKind::work});
        });
        if (spans.empty())
            return;
        // WebGPU does not relate its timestamps to the CPU clock. Work never starts before its submission,
        // so the smallest observed difference is used as the offset.
        const auto distance = first - from.sent;
        if (!known || distance < offset || distance - offset > 1'000'000'000)
            offset = distance, known = true;
        for (auto& span : spans)
            span.begin -= offset, span.end -= offset;
        profiler.addPasses(from.markers.ticket(), spans);
    }

    Device gpu;
    bool able = false, known = false;
    std::int64_t offset = 0;
    std::uint64_t serial = 0;
    wgpu::QuerySet queries;
    wgpu::Buffer resolved;
    std::array<Slot, SLOTS> slots;
    Slot* slot = nullptr;
    wgpu::PassTimestampWrites writes{};
    std::vector<render::ProfileSpan> spans;
};

// Every pass is started here so that it can be timed. Its label is its name in the profiler.
[[nodiscard]] inline wgpu::RenderPassEncoder beginPass(const wgpu::CommandEncoder& encoder, wgpu::RenderPassDescriptor desc) {
    desc.timestampWrites = PassTimer::next(desc.label);
    return encoder.BeginRenderPass(&desc);
}
[[nodiscard]] inline wgpu::ComputePassEncoder beginPass(const wgpu::CommandEncoder& encoder, wgpu::ComputePassDescriptor desc) {
    desc.timestampWrites = PassTimer::next(desc.label);
    return encoder.BeginComputePass(&desc);
}
} // namespace raysynapse::webgpu
