// SPDX-License-Identifier: MIT
#pragma once

#include "context.hpp"
#include "../lost-device.hpp"
#include "../../render/profile.hpp"
#include <memory>

namespace raysynapse::gpu::vk {
// Context advances its serial immediately after vkQueueSubmit succeeds.
// Acquisition and recording can fail before that point. Presentation can
// fail afterwards. Device loss without a ticket stays uncertain.
inline void trackSubmission(const auto& context, auto&& submit, auto&& accepted, auto&& rejected) {
    const auto before = context.submittedSerial();
    try {
        submit();
    } catch (const DeviceLost&) {
        if (context.submittedSerial() != before)
            accepted(context.submittedSerial(), false);
        throw;
    } catch (...) {
        if (context.submittedSerial() == before)
            rejected();
        else
            accepted(context.submittedSerial(), false);
        throw;
    }
    accepted(context.submittedSerial(), true);
}

// One query pool per Context flight slot. Its owner waits for the last use of
// the context before destroying the timer, like other resources.
class PassTimer {
  public:
    explicit PassTimer(Context&);
    ~PassTimer();
    PassTimer(const PassTimer&) = delete;
    PassTimer& operator=(const PassTimer&) = delete;

    // Use in place of Context::begin/beginSlot/submit for a camera or composition.
    // Each pass runs until the next marker or submit. Labels are literals.
    [[nodiscard]] VkCommandBuffer begin();
    [[nodiscard]] VkCommandBuffer beginSlot(unsigned slot);
    [[nodiscard]] VkCommandBuffer split(VkCommandBuffer middle) {
        const auto next = context.split(middle);
        if (recording)
            recording = next;
        return next;
    }
    void pass(render::ProfileName name) { passNamed(name.c_str()); }
    // The same for the literal of a shared step.
    void passNamed(const char* literal) {
        context.markPass(literal); // Debug labels work even without timestamp support or a profiler.
        if (recording)
            mark(literal);
    }
    // A non-null image is presented after the last timestamp. Window
    // acquisition and the swapchain blit are outside the measured passes.
    void submit(VkImage display = VK_NULL_HANDLE, VkExtent2D extent = {});

    template<class Accepted, class Rejected>
    void submitChecked(VkImage display, VkExtent2D extent, Accepted accepted, Rejected rejected) {
        trackSubmission(context, [&] { submit(display, extent); }, accepted, rejected);
    }

  private:
    struct Queries;
    Context& context;
    std::unique_ptr<Queries> queries;
    VkCommandBuffer recording{};
    unsigned active = 0;
    bool supported = true;

    void create();
    void start(VkCommandBuffer cmd, unsigned slot);
    void mark(const char* name);
};
} // namespace raysynapse::gpu::vk
