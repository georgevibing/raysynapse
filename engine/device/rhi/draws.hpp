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

// How the draws of a scene reach a graphics API, so that the loop over them is written once. Each adapter has one type of
// this shape. It lives on the stack while one pass is open, remembers what it bound there and leaves out what is bound
// already. Handles are plain, and nothing here allocates, searches or is shared. Threads can record at the same time,
// each with its own recorder and its own commands. The pass can be one of the scene, a shadow page or the marks of an effect.
namespace engine::gpu::rhi {

// Where a draw finds the numbers of its objects, one for each copy.
enum class Numbers : std::uint8_t {
    scene,    // Every object has its place, so the first copy is object `base` itself.
    expected, // A list that the processor wrote. `base` is a place in it.
};
struct SceneDraw {
    unsigned object; // The first of the run in the scene.
    unsigned firstIndex, indexCount;
    unsigned base, copies;
};

// What a material needs: its program, and the tables that fit it.
template<class To>
struct Surface {
    typename To::Program program{};
    typename To::Table table{};
};

// Memory of a frame for draws that follow each other, one command each, so that one indirect call sends them all. The
// processor only writes it, from the front. For one thread.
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

// The draws that a recorder has not sent yet. They follow each other without a change of state.
template<class Command>
class WaitingDraws {
  public:
    // A choice. An indirect call costs more than a draw, so a few draws stay calls of their own. Correct from 2 on.
    static constexpr unsigned kFewest = 8;

    // Null: every draw is a call of its own.
    explicit WaitingDraws(DrawMemory<Command>* memory) : memory_(memory) {}

    // False where the draw finds no place. The recorder then flushes and draws it itself.
    [[nodiscard]] bool add(const SceneDraw& draw, const Command& command) {
        if (!memory_ || memory_->full())
            return false;
        memory_->add(command);
        if (count_ < few_.size())
            few_[count_] = draw;
        ++count_;
        return true;
    }
    // `each(draw)` for a few. `joined(first, count)` for more, from command `first` of the memory on.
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
    std::array<SceneDraw, kFewest - 1> few_{}; // The memory of the commands is slow to read.
    unsigned count_ = 0;
};

template<class To>
concept DrawRecorder =
    std::default_initializable<typename To::Program> && std::is_trivially_copyable_v<typename To::Program> &&
    std::default_initializable<typename To::Table> && std::is_trivially_copyable_v<typename To::Table> &&
    requires(To& to, const typename To::Program& program, const typename To::Table& table, const SceneDraw& draw) {
        // False without a program, for example while a browser has none for it. The caller then leaves its draws out.
        { to.program(program) } -> std::same_as<bool>;
        // After the program. An empty part of a table leaves what is bound.
        to.table(table);
        // Each kind of draw brings its own triangles and numbers. These are the triangles of the scene. An adapter can join
        // draws that follow each other.
        to.draw(draw, Numbers::scene);
        // Likewise, by command `command` of the object test. The graphics card says how many copies there are and writes
        // their numbers to these bytes. Without any the command names its first copy itself. An adapter can join commands that
        // follow each other.
        to.counted(0u, ByteRange{});
        // The triangles that the graphics card collected, by the command at this byte. The program finds its corners.
        to.gathered(std::uint64_t{});
        // After each list. Nothing waits any longer, and what the frame binds only once is back. The caller can then change
        // what all draws of the next list share, such as their stencil number. After others bound something of their own in
        // the same pass, it takes a new recorder.
        to.end();
    };

} // namespace engine::gpu::rhi
