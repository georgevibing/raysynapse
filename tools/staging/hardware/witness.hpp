// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

// What the native API was really asked to do. The witness sits between every caller in this program and
// Direct3D 12, Vulkan or WebGPU. It reads arguments, never the plan or the bookkeeping of the code under test.
namespace hardware {

// The three APIs name resource uses differently. Each witness translates its own names to these words.
enum class Word : unsigned { none, sampled, storage, color, copySource, copyTarget, indirect, vertex, index, present, host };
[[nodiscard]] constexpr std::string_view text(Word word) {
    constexpr std::string_view names[]{"none", "sampled", "storage", "color", "copySource", "copyTarget",
                                       "indirect", "vertex", "index", "present", "host"};
    return names[unsigned(word)];
}

struct Event {
    enum class Kind : unsigned {
        mark, create, destroy, allocate, free, pipeline, use, transition, alias, dispatch, dispatchIndirect,
        begin, end, draw, drawIndirect, copy, stamp, resolve, submit, acquire, present
    };
    Kind kind{};
    std::uint64_t object = 0, other = 0; // Numbers given by the witness in order of creation.
    std::uint64_t bytes = 0;
    Word before{}, after{};
    // Groups of a dispatch, indices and instances of a draw. For the start of an attachment scope x is the
    // load action (0 load, 1 clear, 2 discard) and y the store action (0 store, 1 discard).
    unsigned x = 0, y = 0, z = 0;
};
[[nodiscard]] constexpr std::string_view text(Event::Kind kind) {
    constexpr std::string_view names[]{"mark", "create", "destroy", "allocate", "free", "pipeline", "use", "transition",
                                       "alias", "dispatch", "dispatchIndirect", "begin", "end", "draw", "drawIndirect",
                                       "copy", "stamp", "resolve", "submit", "acquire", "present"};
    return names[unsigned(kind)];
}

namespace witness {
// Pipelines and render passes may be created on several threads, in any order. Every other call comes from one.
void watch(); // Call once before the first device.
[[nodiscard]] std::vector<Event> take(); // Everything since the last call.
void mark(unsigned value);               // A line of our own between native calls.
[[nodiscard]] std::uint64_t number(std::uint64_t native);

// Each later submission waits for a gate that no GPU work opens. Open them in order of submission.
void hold();
void open(unsigned gates = ~0u);

// Lose the device of the latest submission. Direct3D 12 removes it and WebGPU destroys it. Vulkan has no such
// call, so its fence reports VK_ERROR_DEVICE_LOST from here on while the work is still pending.
void lose();

// A browser hands out devices asynchronously. Native APIs are always ready.
void renew();
[[nodiscard]] bool ready();

// Prints the warnings and errors of the debug layer and counts them. -1 without that layer.
[[nodiscard]] int messages();
} // namespace witness
} // namespace hardware
