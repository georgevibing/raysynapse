#pragma once

#include <deque>
#include <exception>
#include <functional>
#include <utility>

namespace raysynapse::webgpu {

// Optional programs share two compiler slots with the camera variants.
class ProgramQueue {
  public:
    using Job = std::function<void()>;
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    ~ProgramQueue() noexcept = default;
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    void add(Job job, bool high = false) {
        (high ? priority : waiting).push_back(std::move(job));
        next();
    }
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    void done() {
        if (running) --running;
        next();
    }
    void pause() { paused = true; }
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    void resume() { paused = false; next(); }
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    void cancel() { paused = true; priority.clear(); waiting.clear(); }

  private:
    std::deque<Job> priority, waiting;
    unsigned running = 0;
    bool paused = false, draining = false;
    // A job that throws releases its slot. The jobs behind it still start, then the first error is rethrown.
    void next() {
        if (draining) return;
        draining = true;
        std::exception_ptr thrown;
        while (!paused && running < 2 && (!priority.empty() || !waiting.empty())) {
            auto& lane = !priority.empty() ? priority : waiting;
            auto job = std::move(lane.front());
            lane.pop_front();
            const auto before = running++;
            try {
                job();
            } catch (...) {
                running = before;
                if (!thrown) thrown = std::current_exception();
            }
        }
        draining = false;
        if (thrown) std::rethrow_exception(thrown);
    }
};

} // namespace raysynapse::webgpu
