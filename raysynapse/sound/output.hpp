#pragma once
// State shared by the output thread and the Mixer. Used by device.cpp and the outputs only.

#include "backend.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <string>

namespace raysynapse::sound {
class Feed {
  public:
    explicit Feed(const core::Limits& limits)
        : commands(std::max<std::size_t>(65535, std::size_t(limits.voices) * 32)), // 32 words start and place a voice.
          events(8191), reports(std::max<std::size_t>(16383, 4 * core::reportWords(limits.voices))),
          wants(pieces(limits)), haves(pieces(limits)), core(limits) {}

    // The audio thread. Interleaved for 2, 6 or 8 speakers at 48 kHz. Never allocates, locks or waits.
    void pull(float* out, std::uint32_t frames, unsigned channels = 2);
    std::atomic<bool> quit{false};
    std::atomic<std::uint32_t> gaps{0};
    std::atomic<float> latency{0};
    std::atomic<void*> signal{nullptr}; // Event that wakes play(), on systems that need one.

    // Device changes. Not called from the audio callback.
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
    core::Ring<std::uint32_t> commands; // Whole commands.
    core::Ring<core::Event> events;
    core::Ring<std::uint32_t> reports; // Whole reports of Core::report().
    // The thread that reads files.
    core::Ring<core::Want> wants, haves;

  private:
    static std::size_t pieces(const core::Limits& limits) { return std::max<std::size_t>(255, std::size_t(limits.streams) * core::PIECES * 4); }
    core::Core core;
    const float* block = nullptr;
    unsigned at = core::BLOCK;
    mutable std::mutex mutex;
    OutputState state_;
};

// Runs on its own thread until feed.quit: opens the speakers, follows device changes and mixes in silence while there
// is no device. Defined in output-windows.cpp and output-none.cpp.
void play(Feed& feed);
void wake(Feed& feed);   // Opens the speakers again, or ends the thread after quit was set.
void forget(Feed& feed); // After the thread has ended.
} // namespace raysynapse::sound
