// Settings::urgent. In a file of its own, because windows.h takes common words away.
#include "threads.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace engine::physics::detail {
// Highest, and not time critical: input, sound and the desktop still come first.
bool goFirst() {
#ifdef _WIN32
    return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;
#else
    return false; // Linux asks for rights that a game does not have.
#endif
}
First::First([[maybe_unused]] bool wanted) {
#ifdef _WIN32
    if (!wanted)
        return;
    was = GetThreadPriority(GetCurrentThread());
    raised = was < THREAD_PRIORITY_HIGHEST && goFirst(); // A game may have put it higher already.
#endif
}
First::~First() {
#ifdef _WIN32
    if (raised)
        SetThreadPriority(GetCurrentThread(), was);
#endif
}
} // namespace engine::physics::detail
