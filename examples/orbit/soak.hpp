// SPDX-License-Identifier: MIT
#pragma once

// Real-time exercise of the same host loop on both players. Record frame-start
// intervals separately from synchronous simulation, rendering and submission.
// The latter can include queue waits. Neither measures GPU execution time.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#elif defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#endif

namespace host {
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
// Offscreen tests have no event pump. A high-resolution waitable timer avoids
// the two 15.6 ms scheduler ticks that a short sleep_until can take on Windows.
class SoakWait {
    static constexpr DWORD highResolution = 2; // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, highResolution, TIMER_ALL_ACCESS);
    bool precise = timer != nullptr;

  public:
    SoakWait() {
        if (!timer)
            timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!timer)
            throw std::runtime_error("Cannot create soak waitable timer");
    }
    SoakWait(const SoakWait&) = delete;
    SoakWait& operator=(const SoakWait&) = delete;
    ~SoakWait() { CloseHandle(timer); }
    bool highResolutionTimer() const { return precise; }
    void until(std::chrono::steady_clock::time_point target) const {
        using Tick = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
        const auto remaining = target - std::chrono::steady_clock::now();
        if (remaining <= std::chrono::steady_clock::duration::zero())
            return;
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::ceil<Tick>(remaining).count();
        if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) ||
            WaitForSingleObject(timer, INFINITE) != WAIT_OBJECT_0)
            throw std::runtime_error("Soak timer failed");
    }
};
#endif

class Soak {
    using Timer = std::chrono::steady_clock;
    using Seconds = std::chrono::duration<double>;
    using Time = Timer::time_point;
    static constexpr unsigned hz = 60;
    const unsigned seconds, width, height;

    // Touch the entire allocation before the first memory reading. The timer
    // enforces a hard upper bound on the number of submitted frames.
    struct Series {
        std::vector<double> samples;
        unsigned count{};
        double total{}, peak{};
        unsigned over{}, longFrames{};
        explicit Series(unsigned limit) : samples(limit) {}
        void record(double ms) {
            samples.at(count++) = ms;
            peak = (std::max)(peak, ms);
            total += ms;
            over += ms > 1000. / hz;
            longFrames += ms > 2000. / hz;
        }
        void report(std::ostream& out) {
            std::sort(samples.begin(), samples.begin() + count);
            const auto rank = [&](unsigned p) { return samples[(count * p + 99) / 100 - 1]; };
            out << "{\"meanMs\":" << total / count << ",\"p95Ms\":" << rank(95) << ",\"p99Ms\":" << rank(99)
                << ",\"worstMs\":" << peak << ",\"over16_67ms\":" << over << ",\"over33_33ms\":" << longFrames
                << "}";
        }
    };
    Series work, intervals, wait;
    unsigned warmup{}, slot{};
    double warmSeconds{}, previousWork{};
    Time begin{}, previous{}, next{};
    double elapsed{};
    bool done{};
    struct Memory {
        double seconds;
        std::uint64_t bytes;
    };
    std::vector<Memory> memory;
    unsigned nextReading{}, nextMinute{};
    std::uint64_t peakMemory{};
    static std::uint64_t bytes() {
#ifdef __EMSCRIPTEN__
        return emscripten_get_heap_size();
#elif defined(_WIN32)
        PROCESS_MEMORY_COUNTERS_EX usage{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&usage),
                                  sizeof(usage)))
            throw std::runtime_error("Cannot sample process memory");
        return usage.PrivateUsage;
#else
        return 0;
#endif
    }

  public:
    static constexpr unsigned maxSeconds = 1800;
    Soak(unsigned duration, unsigned w, unsigned h)
        : seconds(duration), width(w), height(h), work(capacity(duration)), intervals(capacity(duration)),
          wait(capacity(duration)) {
        memory.reserve(duration / 60 + 2);
    }
    static unsigned capacity(unsigned duration) {
        if (!duration || duration > maxSeconds)
            throw std::invalid_argument("Use a soak duration from 1 to 1800 seconds");
        return duration * hz + 1;
    }
    [[nodiscard]] Time due() const { return next; }

    // 0 = wait for the next eligible frame, 1 = drawn, 2 = complete.
    template <class Draw> int step(Draw draw) {
        if (done)
            return 2;
        const auto now = Timer::now();
#ifdef __EMSCRIPTEN__
        // Browser animation callbacks can arrive a fraction before their target.
        // Tolerate jitter without allowing more than 60 samples per second.
        if (now + std::chrono::milliseconds(2) < next)
            return 0;
#else
        if (now < next)
            return 0;
#endif
        const bool warming = warmup < hz;
        if (!warmup)
            begin = now;
        if (!warming && !work.count) {
            warmSeconds = Seconds(now - begin).count();
            begin = now;
            slot = 0;
        }
        elapsed = Seconds(now - begin).count();
        if (!warming && work.count >= seconds * hz && elapsed < seconds)
            return 0;
        const auto dt = warmup ? Seconds(now - previous).count() : 1. / hz;
        if (work.count) {
            intervals.record(dt * 1000);
            wait.record((std::max)(0., dt * 1000 - previousWork));
        }
        done = !warming && elapsed >= seconds;
        if (!warming && (done || elapsed >= nextReading)) {
            const auto used = bytes();
            peakMemory = (std::max)(peakMemory, used);
            if (done || elapsed >= nextMinute) {
                memory.push_back({elapsed, used});
                nextMinute += 60;
            }
            nextReading = static_cast<unsigned>(elapsed) + 1;
        }
        if (done)
            return 2;
        // Anchor deadlines to the epoch. Skip missed slots instead of rapidly
        // submitting several frames to catch up with a late timer.
        slot = (std::max)(slot, static_cast<unsigned>(elapsed * hz + .5)) + 1;
        next = begin + std::chrono::ceil<Timer::duration>(Seconds(double(slot) / hz));
        previous = now;
        const auto start = Timer::now();
        draw(static_cast<float>(dt), width, height);
        previousWork = Seconds(Timer::now() - start).count() * 1000;
        if (warming)
            ++warmup;
        else
            work.record(previousWork);
        return 1;
    }

    std::string report(const std::string& game, std::uint32_t seed = 0) {
        if (!done || !work.count || work.count != intervals.count)
            throw std::logic_error("Soak has not finished");
        std::ostringstream out;
        out.precision(12);
        out << "{\"seconds\":" << elapsed << ",\"targetSeconds\":" << seconds << ",\"frames\":" << work.count
            << ",\"width\":" << width << ",\"height\":" << height << ",\"capHz\":" << hz << ",\"frameWork\":";
        work.report(out);
        out << ",\"warmupFrames\":" << warmup << ",\"warmupSeconds\":" << warmSeconds
            << ",\"skippedSlots\":" << seconds * hz - work.count;
        if (seed)
            out << ",\"seed\":" << seed;
        out << ",\"betweenFrames\":";
        wait.report(out);
        out << ",\"frameIntervals\":";
        intervals.report(out);
#ifdef __EMSCRIPTEN__
        out << ",\"memoryKind\":\"wasmHeap\"";
#else
        out << ",\"memoryKind\":\"privateCommit\"";
#endif
        out << ",\"peakSampleBytes\":" << peakMemory << ",\"memory\":[";
        for (std::size_t i = 0; i < memory.size(); ++i)
            out << (i ? "," : "") << "{\"seconds\":" << memory[i].seconds << ",\"bytes\":" << memory[i].bytes
                << "}";
        out << "],\"game\":" << game << "}";
        return out.str();
    }
};
} // namespace host
