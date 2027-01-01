// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Stands between the library and Direct3D 12 or Vulkan in the fault tests alone. The test program defines the entry
// points itself, so the library that a game links has no part of this.
namespace engine::gpu::test::calls {
// Calls that can fail in a working program.
enum class Call : unsigned {
    any,     // Of the four below, whichever comes.
    create,  // Memory for a buffer or an image.
    map,     // An address of it for the processor.
    begin,   // A command list, its allocator or its pool, again.
    close,   // The same command list, at its end.
    submit,  // Nothing of the submission reaches the queue.
    tail,    // The queue takes the first command list of the submission and refuses the rest. Direct3D 12.
    acquire, // An image of the window. Vulkan.
    present,
    transition, // The list leaves out one change of a target into something that programs read. Direct3D 12.
    table,      // A heap or a pool of descriptors, or a framebuffer.
    resize,     // The images of the window in another size or format. Direct3D 12.
    colours,    // What the numbers in those images mean. Direct3D 12.
};
// Fails `times` calls after `skip` others of their kind, with this code of the API or one for missing memory.
void refuse(Call call, unsigned skip = 0, long code = 0, unsigned times = 1);
[[nodiscard]] bool refused();              // Whether that happened. Also takes back a refusal that nothing met.
[[nodiscard]] unsigned fallible();         // Calls of Call::any since the last question.

// The queue of the latest submission stops before what comes next, as if the graphics card were slow.
void hold();
void release();
void forget(); // Opens the queue and holds none from here on.
[[nodiscard]] bool pending(); // Whether the graphics card still works on the latest submission of that queue.

// Compilers in other threads wait before they begin.
void holdCompilers();
void releaseCompilers();
[[nodiscard]] unsigned heldCompilers(); // Threads that wait there now.

struct Event {
    enum class Kind : unsigned {
        mark, submit, present, copy, draw, dispatch,
        state,  // `a` has the State. `b` says whether a thread of the library made that program, on Direct3D 12.
        bind,   // A place of descriptors that the next draw or dispatch reads.
        write,  // A place of descriptors that the processor fills.
        destroy // A buffer, an image, a program, memory or a pool of descriptors.
    };
    Kind kind{};
    std::uint64_t owner = 0;  // The device.
    std::uint64_t object = 0;
    std::uint64_t a = 0, b = 0; // Copy to an image: first row and rows. Submit: command lists. Present: the result.
    bool operator==(const Event&) const = default;
};
enum State : unsigned { program = 1, viewport = 2, scissor = 4, tables = 8, layout = 16, target = 32 };
void mark(unsigned value);
[[nodiscard]] std::vector<Event> take(); // Everything since the last call.
[[nodiscard]] std::uint64_t device();    // Of the latest submission.
// Pipelines of one process share a device of Direct3D 12. From here on the device of new objects and of device() gets
// this small number, so that two of them can be told apart. Vulkan devices differ anyway.
void part(unsigned number);
// The pixels of the image that the window was last asked to show, also when that was refused. Direct3D 12.
[[nodiscard]] std::vector<char> shown();
// From here on every display says that it shows HDR, or that it does not. Direct3D 12.
void displays(bool hdr);
// What another author would leave behind in this command list.
void disturb(void* commands);
// What the validation of Direct3D 12 said since the last question, at the moment when it said it.
struct Messages {
    unsigned all = 0, inside = 0; // Warnings and errors, and those of them that come from inside a program.
    std::string first;            // From inside a program, or else any.
};
[[nodiscard]] Messages messages();
} // namespace engine::gpu::test::calls
