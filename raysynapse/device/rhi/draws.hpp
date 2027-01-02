// SPDX-License-Identifier: MIT
#pragma once

#include "types.hpp"
#include <array>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>

// The interface through which scene draws reach a graphics API, so that the draw loop is written once. Each backend has one
// type of this shape. It lives on the stack while a pass is open and skips redundant bindings. Handles are plain values,
// and nothing here allocates, searches or is shared. Threads can record at the same time, each with its own recorder and
// command list. The pass can be a scene pass, a shadow page or the stencil marks of an effect.
namespace raysynapse::gpu::rhi {

// Where a draw gets the object index of each instance.
enum class Numbers : std::uint8_t {
    scene,    // Objects in scene order. The first instance is object `base`.
    expected, // A list written by the CPU. `base` is an index into it.
};
struct SceneDraw {
    unsigned object; // Index of the first object of the run in the scene.
    unsigned firstIndex, indexCount;
    unsigned base, copies;
};

// The program of a material and the tables that match it.
template<class To>
struct Surface {
    typename To::Program program{};
    typename To::Table table{};
};

// Per-frame memory for the commands of consecutive draws, which one indirect call then submits. The CPU only writes it, from
// the front. Not thread-safe.
template<class Command>
class DrawMemory {
  public:
    DrawMemory() = default;
    explicit DrawMemory(std::span<std::byte> mapped) : bytes_(mapped) {}

    [[nodiscard]] bool full() const { return size_ == bytes_.size() / sizeof(Command); }
    [[nodiscard]] std::size_t size() const { return size_; } // In commands.
    void add(const Command& command) {
        std::memcpy(bytes_.data() + size_ * sizeof(Command), &command, sizeof(Command));
        ++size_;
    }
    void drop(std::size_t last) { size_ -= last; }

  private:
    static_assert(std::is_trivially_copyable_v<Command>);
    std::span<std::byte> bytes_;
    std::size_t size_ = 0;
};

// Consecutive draws without a state change that the recorder has not submitted yet.
template<class Command>
class WaitingDraws {
  public:
    // Smallest number of draws that go into one indirect call, which costs more than a single draw. A choice, at least 2.
    static constexpr unsigned kFewest = 8;

    // With null, every draw is a separate call.
    explicit WaitingDraws(DrawMemory<Command>* memory) : memory_(memory) {}

    // Returns false without memory for the command. The recorder then calls flush() and submits the draw directly.
    [[nodiscard]] bool add(const SceneDraw& draw, const Command& command) {
        if (!memory_ || memory_->full())
            return false;
        memory_->add(command);
        if (count_ < few_.size())
            few_[count_] = draw;
        ++count_;
        return true;
    }
    // Calls `each(draw)` for fewer than kFewest draws, otherwise `joined(first, count)` with the index of the first command.
    template<class Each, class Joined>
    void flush(Each&& each, Joined&& joined) {
        const auto count = std::exchange(count_, 0u);
        if (count >= kFewest) {
            joined(memory_->size() - count, count);
            return;
        }
        if (!count)
            return;
        memory_->drop(count);
        for (unsigned i = 0; i < count; ++i)
            each(few_[i]);
    }

  private:
    DrawMemory<Command>* memory_;
    std::array<SceneDraw, kFewest - 1> few_{}; // Copies, because reading the mapped command memory is slow.
    unsigned count_ = 0;
};

template<class To>
concept DrawRecorder =
    std::default_initializable<typename To::Program> && std::is_trivially_copyable_v<typename To::Program> &&
    std::default_initializable<typename To::Table> && std::is_trivially_copyable_v<typename To::Table> &&
    requires(To& to, const typename To::Program& program, const typename To::Table& table, const SceneDraw& draw) {
        // False if the program is not available, for example while WebGPU compiles it. The caller then skips its draws.
        { to.program(program) } -> std::same_as<bool>;
        // Call after program(). An empty part of a table keeps the current binding.
        to.table(table);
        // Each kind of draw binds its own indices and instance data. This one draws the triangles of the scene. A backend can
        // merge consecutive draws.
        to.draw(draw, Numbers::scene);
        // Indirect draw with command `command` of object culling. The GPU writes the instance count, and the object indices
        // into this range. With an empty range the command holds its first instance itself. A backend can merge consecutive
        // commands.
        to.counted(0u, ByteRange{});
        // Draws triangles collected by the GPU, with the indirect arguments at this byte offset. The program fetches the
        // vertices.
        to.gathered(std::uint64_t{});
        // Call after each list. Flushes pending draws and restores bindings that are set once per frame. The caller can
        // then change state shared by the next list, such as the stencil reference. After other code binds its own state in
        // the same pass, a new recorder is needed.
        to.end();
    };

} // namespace raysynapse::gpu::rhi
