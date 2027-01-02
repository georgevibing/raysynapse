#pragma once

#include "context.hpp"
#include "../pass-markers.hpp"
#include "../../render/profile.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace raysynapse::gpu::d3d12 {
// Times the passes of a frame while a render::Profiler records. Results are read after their submission has finished,
// without waiting. Each submission also opens and closes the pass marks of the context, with or without a profiler.
class PassTimer {
  public:
    static constexpr UINT SLOTS = 8, PASSES = gpu::detail::MarkerId::limit;
    static_assert(PASSES == PassMarks::PASSES);

    PassTimer() = default;
    PassTimer(const PassTimer&) = delete;
    PassTimer& operator=(const PassTimer&) = delete;

    // The passes of one submission. Passes that begin during its lifetime are timed.
    class Submission {
      public:
        Submission(PassTimer& owner, Context& context) : timer(owner) {
            timer.open(context);
            current = timer.slot ? &timer : nullptr;
            context.marks.open();
            marks = context.marks.ready() ? &context.marks : nullptr;
        }
        ~Submission() {
            timer.slot = nullptr;
            current = nullptr;
            leave();
        }
        // Has to be the last command of the list.
        void close(List& list) {
            leave();
            current = nullptr;
            if (const auto* const own = timer.slot; own && own->markers.queries())
                list.ResolveQueryData(timer.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, own->first, own->markers.queries(),
                                      timer.readback.Get(), UINT64(own->first) * sizeof(UINT64));
        }
        // Call after the list was submitted. `serial`: number of the submission.
        void sent(UINT64 serial) {
            if (timer.slot && timer.slot->markers.queries())
                timer.slot->serial = serial;
            timer.slot = nullptr;
        }
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

      private:
        static void leave() {
            if (marks)
                marks->close();
            marks = nullptr;
        }
        PassTimer& timer;
    };

  private:
    friend class TimedPass;
    friend class MarkedPart;
    static constexpr UINT QUERIES = gpu::detail::PairedMarkers::capacity;
    struct Slot {
        gpu::detail::PairedMarkers markers;
        UINT first = 0;
        UINT64 serial = 0; // Submission whose results are pending. 0: free.
    };
    static inline PassTimer* current = nullptr;
    static inline PassMarks* marks = nullptr;

    void open(Context& context) {
        slot = nullptr;
        auto* const profiler = render::Profiler::active();
        if (!profiler)
            return;
        if (!queries) {
            const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, SLOTS * QUERIES, 0};
            readback = context.buffer(SLOTS * QUERIES * sizeof(UINT64), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                      L"Pass times readback");
            check(context.gpu->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "Create pass times");
            for (UINT i = 0; i < SLOTS; ++i)
                slots[i].first = i * QUERIES;
        }
        // In submission order. Profiler::addPasses counts only time after the passes it already has, so a later list of
        // a frame that came first would cut an earlier one.
        std::array<Slot*, SLOTS> sent{};
        std::ranges::transform(slots, sent.begin(), [](Slot& one) { return &one; });
        std::ranges::sort(sent, {}, &Slot::serial);
        for (auto* const ready : sent)
            if (ready->serial && context.finished(ready->serial))
                collect(context, *ready, *profiler);
        if (!profiler->ticket())
            return;
        // If all slots have pending results, this frame is not timed.
        const auto free = std::ranges::find(slots, UINT64(0), &Slot::serial);
        if (free == slots.end())
            return;
        slot = &*free;
        slot->markers.reset(profiler->ticket());
    }
    void collect(Context& context, Slot& from, render::Profiler& profiler) {
        from.serial = 0;
        // The clocks drift, so they are calibrated again every 64 collected frames.
        LARGE_INTEGER rate{};
        if (!context.frequency || !QueryPerformanceFrequency(&rate) ||
            (compared++ % 64 == 0 && FAILED(context.queue->GetClockCalibration(&card, &processor)))) {
            compared = 0;
            return;
        }
        std::array<UINT64, QUERIES> times{};
        const auto begin = from.first * sizeof(UINT64), bytes = from.markers.queries() * sizeof(UINT64);
        {
            const Mapping mapped(*readback.Get(), {begin, begin + bytes});
            std::memcpy(times.data(), mapped.data() + begin, bytes);
        }
        // steady_clock has the time base of the calibration (QueryPerformanceCounter), in nanoseconds.
        const auto ticks = UINT64(rate.QuadPart);
        const auto now = std::int64_t(processor / ticks * 1'000'000'000 + processor % ticks * 1'000'000'000 / ticks);
        const auto local = [&](UINT64 time) {
            return now + std::int64_t(double(std::int64_t(time - card)) * 1e9 / double(context.frequency));
        };
        spans.clear();
        from.markers.each([&](gpu::detail::MarkerId id) {
            const auto i = from.markers.first(id);
            if (times[i] && times[i + 1] >= times[i])
                spans.push_back({id.label, local(times[i]), local(times[i + 1]), 0, 0, render::ZoneKind::work});
        });
        profiler.addPasses(from.markers.ticket(), spans);
    }

    ComPtr<ID3D12QueryHeap> queries;
    Resource readback;
    std::array<Slot, SLOTS> slots;
    Slot* slot = nullptr;
    std::vector<render::ProfileSpan> spans;
    UINT64 card = 0, processor = 0; // The same time on the clocks of the GPU and the CPU, in ticks.
    unsigned compared = 0;
};

// Labels the commands of its scope for the profiler, PIX and RenderDoc. Names are string literals and match those of the
// browser. Passes do not nest.
class [[nodiscard]] TimedPass {
  public:
    TimedPass(List& target, const char* name) : list(&target) {
        mark(name);
        if (PassTimer::marks)
            marked = PassTimer::marks->begin(target, name);
        auto* const timer = PassTimer::current;
        if (!timer)
            return;
        const auto id = timer->slot->markers.append(name);
        if (!id)
            return;
        query = timer->slot->first + timer->slot->markers.first(id);
        queries = timer->queries.Get();
        list->EndQuery(queries, D3D12_QUERY_TYPE_TIMESTAMP, query);
    }
    ~TimedPass() { end(); }
    // Ends before the scope does.
    void end() {
        if (!list)
            return;
        if (queries)
            list->EndQuery(queries, D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        if (PassTimer::marks)
            PassTimer::marks->end(*list, marked);
        list->EndEvent();
        list = nullptr;
    }
    TimedPass(const TimedPass&) = delete;
    TimedPass& operator=(const TimedPass&) = delete;

  private:
    // Event layout of https://github.com/microsoft/PixEvents (MIT) without arguments: type, colour, string format, and the
    // string padded to eight bytes.
    void mark(std::string_view name) {
        std::array<UINT64, 3 + 8> event{UINT64(2) << 10, 0, UINT64(8) << 55 | UINT64(1) << 54};
        const auto size = (std::min)(name.size(), std::size_t(63));
        std::memcpy(event.data() + 3, name.data(), size);
        list->BeginEvent(2, event.data(), UINT((3 + size / 8 + 1) * sizeof(UINT64)));
    }

    List* list;
    ID3D12QueryHeap* queries = nullptr;
    UINT query = 0, marked = PassMarks::PASSES;
};

// Marks the parts of a pass for the report of a lost device. Not visible in the profiler. Does nothing without
// Config::markPasses.
class [[nodiscard]] MarkedPart {
  public:
    explicit MarkedPart(List& target) : list(target) {}
    ~MarkedPart() { end(); }
    MarkedPart(const MarkedPart&) = delete;
    MarkedPart& operator=(const MarkedPart&) = delete;
    void next(const char* name) { // A string literal.
        end();
        if (PassTimer::marks)
            marked = PassTimer::marks->begin(list, name);
    }
    void end() {
        if (PassTimer::marks && marked != PassMarks::PASSES)
            PassTimer::marks->end(list, marked);
        marked = PassMarks::PASSES;
    }

  private:
    List& list;
    UINT marked = PassMarks::PASSES;
};
} // namespace raysynapse::gpu::d3d12
