#pragma once
// Between the thread that feeds the speakers and the Mixer. Used by device.cpp and the outputs only.

#include "backend.hpp"

#include <array>
#include <atomic>
#include <mutex>
#include <string>

namespace engine::sound {
class Feed {
  public:
    explicit Feed(const core::Limits& limits) : core(limits) {}

    // The audio thread. Interleaved for 2, 6 or 8 speakers at 48 kHz. Never allocates, locks or waits.
    void pull(float* out, std::uint32_t frames, unsigned channels = 2);
    std::atomic<bool> quit{false};
    std::atomic<std::uint32_t> gaps{0};
    std::atomic<float> latency{0};
    std::atomic<void*> signal{nullptr}; // What play() waits for, where the system needs one.

    // Device changes. Not while samples are due.
    void tell(Status status, std::string reason, std::string device = {}, unsigned channels = 2, bool headphones = false) {
        const std::scoped_lock lock(mutex);
        state_.status = status, state_.reason = std::move(reason), state_.device = std::move(device);
        state_.channels = channels, state_.headphones = headphones;
    }

    // The game's thread.
    [[nodiscard]] OutputState state() const {
        const std::scoped_lock lock(mutex);
        auto s = state_;
        s.gaps = gaps.load(std::memory_order_relaxed), s.latency = latency.load(std::memory_order_relaxed);
        return s;
    }
    core::Ring<std::uint32_t, 1u << 16> commands;
    core::Ring<core::Event, 1u << 13> events;
    core::Ring<core::Snapshot, 1u << 8> snapshots;
    // The thread that reads files.
    core::Ring<core::Want, 1u << 8> wants, haves;

  private:
    core::Core core;
    const float* block = nullptr;
    unsigned at = core::BLOCK;
    mutable std::mutex mutex;
    OutputState state_;
};

// Runs on a thread of its own until feed.quit: opens the speakers, follows a change of device and mixes on
// in silence while there is none. output-windows.cpp and output-none.cpp each have both.
void play(Feed& feed);
void wake(Feed& feed);   // Opens the speakers again, or ends the thread after quit was set.
void forget(Feed& feed); // After the thread has ended.
} // namespace engine::sound
