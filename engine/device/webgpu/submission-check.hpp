// SPDX-License-Identifier: MIT
#pragma once

#include <webgpu/webgpu_cpp.h>
#include <atomic>
#include <span>
#include <string>
#include <string_view>
#include <memory>
#include <stdexcept>

namespace engine::webgpu {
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
    // Buffers, textures and query sets can run out of memory, and pipelines can also fail inside the browser.
    template<class Make>
    void observe(const wgpu::Device& device, Make make) {
        enclose(device, filters, make);
    }
    // Every view ends here, and each scope costs it time. WebGPU has validation errors alone for finishing an
    // encoder and submitting its commands. Make nothing in `send` that observe() has to watch.
    template<class Send>
    void submit(const wgpu::Device& device, Send send) {
        enclose(device, std::span(filters).template last<1>(), send);
    }

  private:
    static constexpr wgpu::ErrorFilter filters[]{wgpu::ErrorFilter::Internal, wgpu::ErrorFilter::OutOfMemory,
                                                  wgpu::ErrorFilter::Validation};
    struct Failure {
        std::atomic_flag claimed;
        std::atomic_bool ready{};
        std::string message;
    };
    std::shared_ptr<Failure> failure;

    template<class Work>
    void enclose(const wgpu::Device& device, std::span<const wgpu::ErrorFilter> scopes, Work& work) {
        if (!failure)
            failure = std::make_shared<Failure>();
        for (auto filter : scopes)
            device.PushErrorScope(filter);
        try {
            work();
        } catch (...) {
            close(device, scopes.size());
            throw;
        }
        close(device, scopes.size());
    }
    void close(const wgpu::Device& device, std::size_t scopes) {
        for (std::size_t i = 0; i < scopes; ++i)
            device.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [first = failure](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    if ((status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError) ||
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

// Images that no later frame uses, until the graphics card is done with the frames that did. The next set waits for their
// memory. A window that somebody drags then needs room for two sets and not for three.
class LeavingImages {
  public:
    void begin(const wgpu::Queue& queue) {
        held = std::make_shared<std::atomic_bool>(true);
        queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
            [to = held](wgpu::QueueWorkDoneStatus, wgpu::StringView) { *to = false; }); // A lost device answers as well.
    }
    explicit operator bool() const { return held && held->load(); }

  private:
    std::shared_ptr<std::atomic_bool> held; // The answer may come after this is gone.
};
} // namespace engine::webgpu
