// SPDX-License-Identifier: MIT
#pragma once

#include <webgpu/webgpu_cpp.h>
#include <atomic>
#include <span>
#include <string>
#include <string_view>
#include <memory>
#include <stdexcept>

namespace raysynapse::webgpu {
// WebGPU can reject a submission after the recording call has returned.
// A rejection invalidates decisions that relied on those commands. Each owner
// has its own flag, so callbacks cannot invalidate a replacement after teardown.
class SubmissionCheck {
  public:
    void check(const char* recovery) const {
        if (failure && failure->ready.load()) {
            const auto& why = failure->message;
            throw std::runtime_error(why.empty() ? std::string(recovery) : std::string(recovery) + ". " + why);
        }
    }

    // Limit error scopes to the renderer's operations. Never enclose host code.
    // Buffers, textures and query sets can run out of memory, and pipeline creation can fail with an internal
    // error.
    template<class Make>
    void observe(const wgpu::Device& device, Make make) {
        enclose(device, filters, make, never);
    }
    // Called for every view, and each scope has a cost. Finishing an encoder and submitting its commands only
    // produce validation errors. `send` must not create resources, which need observe().
    template<class Send>
    void submit(const wgpu::Device& device, Send send) {
        submit(device, send, never);
    }
    // For commands that use an image whose allocation can still fail. An error is ignored if `excused` returns true when it
    // arrives. The caller then has to handle the missing results.
    template<class Send, class Excused>
    void submit(const wgpu::Device& device, Send send, Excused excused) {
        enclose(device, std::span(filters).template last<1>(), send, excused);
    }

  private:
    static bool never() { return false; }
    static constexpr wgpu::ErrorFilter filters[]{wgpu::ErrorFilter::Internal, wgpu::ErrorFilter::OutOfMemory,
                                                  wgpu::ErrorFilter::Validation};
    struct Failure {
        std::atomic_flag claimed;
        std::atomic_bool ready{};
        std::string message;
    };
    std::shared_ptr<Failure> failure;

    template<class Work, class Excused>
    void enclose(const wgpu::Device& device, std::span<const wgpu::ErrorFilter> scopes, Work& work, Excused excused) {
        if (!failure)
            failure = std::make_shared<Failure>();
        for (auto filter : scopes)
            device.PushErrorScope(filter);
        try {
            work();
        } catch (...) {
            close(device, scopes.size(), excused);
            throw;
        }
        close(device, scopes.size(), excused);
    }
    template<class Excused>
    void close(const wgpu::Device& device, std::size_t scopes, Excused excused) {
        for (std::size_t i = 0; i < scopes; ++i)
            device.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [first = failure, excused](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    if ((status == wgpu::PopErrorScopeStatus::Success && (type == wgpu::ErrorType::NoError || excused())) ||
                        first->claimed.test_and_set())
                        return;
                    try {
                        first->message = std::string_view(why).substr(0, 6000);
                    } catch (const std::bad_alloc&) {
                        // A reporting allocation can fail after device memory exhaustion.
                    }
                    first->ready.store(true);
                });
    }
};

// Released images that are still used by frames in flight. The next set is allocated only after their memory
// is free, so resizing a window needs memory for two sets instead of three.
class LeavingImages {
  public:
    void begin(const wgpu::Queue& queue) {
        held = std::make_shared<std::atomic_bool>(true);
        queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
            [to = held](wgpu::QueueWorkDoneStatus, wgpu::StringView) { *to = false; }); // Also called when the device is lost.
    }
    explicit operator bool() const { return held && held->load(); }

  private:
    std::shared_ptr<std::atomic_bool> held; // Shared with a callback that can outlive this object.
};
} // namespace raysynapse::webgpu
