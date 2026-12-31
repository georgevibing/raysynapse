// SPDX-License-Identifier: MIT
#pragma once

#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <utility>

namespace engine::gpu::rhi {

// Does its jobs in turns on one thread, which lives while there are any. A job must not throw.
class Worker {
  public:
    // The job that runs comes to its end, and the rest is left. The future waits for the thread.
    ~Worker() {
        const std::lock_guard held(lock);
        jobs.clear();
    }
    void add(std::function<void()> job) {
        const std::lock_guard held(lock);
        jobs.push_back(std::move(job));
        if (!std::exchange(busy, true))
            thread = std::async(std::launch::async, [this] {
                while (const auto next = take())
                    next();
            });
    }

  private:
    std::function<void()> take() {
        const std::lock_guard held(lock);
        busy = !jobs.empty();
        if (!busy)
            return {};
        auto next = std::move(jobs.front());
        jobs.pop_front();
        return next;
    }
    std::mutex lock;
    std::deque<std::function<void()>> jobs;
    bool busy = false;
    std::future<void> thread; // Goes first, so the thread always finds the others.
};

} // namespace engine::gpu::rhi
