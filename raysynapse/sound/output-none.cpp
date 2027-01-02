// Output for systems without an audio backend, such as build servers. The mix advances with the clock, so game logic
// behaves the same, and the state reports that nothing is audible.
#include "output.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace raysynapse::sound {
void play(Feed& feed) {
    using clock = std::chrono::steady_clock;
    feed.tell(Status::silent, "RaySynapse has no audio output for this system. Windows and browsers are supported");
    std::array<float, 1024> out;
    const auto start = clock::now();
    for (std::uint64_t done = 0; !feed.quit;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        auto due = std::uint64_t(std::chrono::duration<double>(clock::now() - start).count() * core::RATE);
        if (due > done + core::RATE) // The system was suspended.
            done = due - 512;
        for (; done + 512 <= due; done += 512)
            feed.pull(out.data(), 512);
    }
}
void wake(Feed&) {}
void forget(Feed&) {}
} // namespace raysynapse::sound
