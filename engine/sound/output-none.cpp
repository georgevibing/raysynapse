// Systems without an output of their own, such as a build server. The mix goes on at the pace of the clock,
// so a game behaves the same, and the state says that nothing is heard.
#include "output.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace engine::sound {
void play(Feed& feed) {
    using clock = std::chrono::steady_clock;
    feed.tell(Status::silent, "This system has no sound output in RaySynapse. Windows and browsers do");
    std::array<float, 1024> out;
    const auto start = clock::now();
    for (std::uint64_t done = 0; !feed.quit;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        auto due = std::uint64_t(std::chrono::duration<double>(clock::now() - start).count() * core::RATE);
        if (due > done + core::RATE) // The computer slept.
            done = due - 512;
        for (; done + 512 <= due; done += 512)
            feed.pull(out.data(), 512);
    }
}
void wake(Feed&) {}
void forget(Feed&) {}
} // namespace engine::sound
