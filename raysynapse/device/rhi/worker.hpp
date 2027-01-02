// SPDX-License-Identifier: MIT
#pragma once

#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <utility>

namespace raysynapse::gpu::rhi {

// Runs jobs in order on one thread, which exists only while there are jobs. A job must not throw.
class Worker {
  public:
    // Finishes the running job and drops the rest. The destructor of the future joins the thread.
    ~Worker() {
        const std::lock_guard held(lock);
        jobs.clear();
    }
    void add(std::function<void()> job) {
        const std::lock_guard held(lock);
        // The thread takes the job once the lock is released. If no thread can start, the job is dropped and the next call tries
        // again.
        if (!busy)
            thread = std::async(std::launch::async, [this] {
                while (const auto next = take())
                    next();
            });
        busy = true;
        jobs.push_back(std::move(job));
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
    std::future<void> thread; // Declared last: destroyed before the members that the thread uses.
};

} // namespace raysynapse::gpu::rhi
