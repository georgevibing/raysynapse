#pragma once

#include "own.hpp"
#include "../../render/profile.hpp"
#include <webgpu/webgpu_cpp.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::webgpu {
// Times the passes of a frame while a render::Profiler records, and costs nothing else. The results
// arrive some frames later and nothing waits for them. A browser rounds the clock, Chrome to 0.1 ms.
class PassTimer {
  public:
    static constexpr unsigned SLOTS = 4, PASSES = 256;

    explicit PassTimer(const Device& device) : gpu(device), able(device.HasFeature(wgpu::FeatureName::TimestampQuery)) {}
    PassTimer(const PassTimer&) = delete;
    PassTimer& operator=(const PassTimer&) = delete;

    // The passes of one submission. Those that begin while it exists are timed.
    class Submission {
      public:
        explicit Submission(PassTimer& owner) : timer(owner) {
            timer.open();
            current = timer.slot ? &timer : nullptr;
            passes.clear();
        }
        ~Submission() {
            if (timer.slot)
                timer.slot->names.clear();
            timer.slot = nullptr;
            current = nullptr;
        }
        // After the queue has the commands.
        void sent() { timer.sent(); }
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

      private:
        PassTimer& timer;
    };

    // Null for a pass that is not timed.
    static const wgpu::PassTimestampWrites* next(wgpu::StringView label) {
        if (passes.size() < PASSES)
            passes.push_back(label.data ? label.data : "Pass");
        if (!current || current->slot->names.size() >= PASSES)
            return nullptr;
        auto& timer = *current;
        const auto at = timer.slot->first + 2 * unsigned(timer.slot->names.size());
        timer.slot->names.push_back(label.data ? label.data : "Pass");
        timer.writes = {.querySet = timer.queries, .beginningOfPassWriteIndex = at, .endOfPassWriteIndex = at + 1};
        return &timer.writes;
    }

    // The names of the newest submission, for the report of a lost device.
    [[nodiscard]] static const std::vector<const char*>& last() { return passes; }

  private:
    enum class State { free, pending, ready, failed };
    struct Slot {
        wgpu::Buffer staging;
        std::shared_ptr<std::atomic<State>> state = std::make_shared<std::atomic<State>>(State::free);
        std::vector<const char*> names; // Labels are literals.
        unsigned first = 0;
        std::uint64_t ticket = 0;
        std::int64_t sent = 0;
    };
    static constexpr unsigned QUERIES = 2 * PASSES;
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
        for (auto& ready : slots)
            collect(ready, *profiler);
        if (!profiler->ticket())
            return;
        // While all wait for their results, this frame goes without.
        const auto free = std::ranges::find_if(slots, [](const Slot& s) { return s.state->load() == State::free; });
        if (free == slots.end())
            return;
        slot = &*free;
        slot->names.clear();
        slot->ticket = profiler->ticket();
    }
    // One set for all, because some drivers have few of them.
    bool create() {
        const wgpu::QuerySetDescriptor set{.label = "Pass times", .type = wgpu::QueryType::Timestamp, .count = SLOTS * QUERIES};
        const wgpu::BufferDescriptor desc{.label = "Pass times", .usage = wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc,
                                          .size = SLOTS * BYTES};
        queries = gpu.CreateQuerySet(&set);
        resolved = gpu.CreateBuffer(&desc);
        able = queries && resolved;
        for (unsigned i = 0; i < SLOTS && able; ++i) {
            const wgpu::BufferDescriptor read{.label = "Pass times readback", .usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst,
                                              .size = BYTES};
            slots[i].staging = gpu.CreateBuffer(&read);
            slots[i].first = i * QUERIES;
            able = able && slots[i].staging;
        }
        return able;
    }
    // In a submission of its own, because some drivers write the last times only when the first has ended.
    void sent() {
        if (!slot || slot->names.empty())
            return;
        auto& own = *std::exchange(slot, nullptr);
        current = nullptr;
        own.sent = render::detail::profileNow();
        const auto count = 2 * unsigned(own.names.size());
        const auto offset = std::uint64_t(own.first) * sizeof(std::uint64_t);
        const auto encoder = gpu.CreateCommandEncoder();
        encoder.ResolveQuerySet(queries, own.first, count, resolved, offset);
        encoder.CopyBufferToBuffer(resolved, offset, own.staging, 0, count * sizeof(std::uint64_t));
        const auto commands = encoder.Finish();
        gpu.GetQueue().Submit(1, &commands);
        own.state->store(State::pending);
        own.staging.MapAsync(wgpu::MapMode::Read, 0, count * sizeof(std::uint64_t), wgpu::CallbackMode::AllowSpontaneous,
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
        std::array<std::uint64_t, QUERIES> times{};
        const auto read = from.staging.ReadMappedRange(0, times.data(), 2 * from.names.size() * sizeof(std::uint64_t));
        from.staging.Unmap();
        if (read != wgpu::Status::Success)
            return;
        spans.clear();
        std::int64_t first = INT64_MAX;
        for (std::size_t i = 0; i < from.names.size(); ++i) {
            const auto begin = std::int64_t(times[2 * i]), end = std::int64_t(times[2 * i + 1]);
            if (!begin || end < begin) // Not written, or a clock that started again.
                continue;
            first = (std::min)(first, begin);
            spans.push_back({from.names[i], begin, end, 0, 0, render::ZoneKind::work});
        }
        if (spans.empty())
            return;
        // WebGPU does not say how its clock relates to ours. Work never starts before it was sent, so
        // the smallest distance ever seen is the best guess.
        const auto distance = first - from.sent;
        if (!known || distance < offset || distance - offset > 1'000'000'000)
            offset = distance, known = true;
        for (auto& span : spans)
            span.begin -= offset, span.end -= offset;
        profiler.addPasses(from.ticket, spans);
    }

    Device gpu;
    bool able = false, known = false;
    std::int64_t offset = 0;
    wgpu::QuerySet queries;
    wgpu::Buffer resolved;
    std::array<Slot, SLOTS> slots;
    Slot* slot = nullptr;
    wgpu::PassTimestampWrites writes{};
    std::vector<render::ProfileSpan> spans;
};

// Every pass begins here, so that its time can be known. Its label is its name in the profiler.
[[nodiscard]] inline wgpu::RenderPassEncoder beginPass(const wgpu::CommandEncoder& encoder, wgpu::RenderPassDescriptor desc) {
    desc.timestampWrites = PassTimer::next(desc.label);
    return encoder.BeginRenderPass(&desc);
}
[[nodiscard]] inline wgpu::ComputePassEncoder beginPass(const wgpu::CommandEncoder& encoder, wgpu::ComputePassDescriptor desc) {
    desc.timestampWrites = PassTimer::next(desc.label);
    return encoder.BeginComputePass(&desc);
}
} // namespace engine::webgpu
