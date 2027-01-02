// Settings::urgent. In a separate file because windows.h defines macros with common names.
#include "threads.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace raysynapse::physics::detail {
// THREAD_PRIORITY_HIGHEST instead of TIME_CRITICAL, which would also preempt input, sound and the desktop.
bool goFirst() {
#ifdef _WIN32
    return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;
#else
    return false; // Raising the priority on Linux needs privileges that applications usually lack.
#endif
}
First::First([[maybe_unused]] bool wanted) {
#ifdef _WIN32
    if (!wanted)
        return;
    was = GetThreadPriority(GetCurrentThread());
    raised = was < THREAD_PRIORITY_HIGHEST && goFirst(); // Keeps a higher priority that the application set.
#endif
}
First::~First() {
#ifdef _WIN32
    if (raised)
        SetThreadPriority(GetCurrentThread(), was);
#endif
}
} // namespace raysynapse::physics::detail
