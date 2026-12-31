// SPDX-License-Identifier: MIT
#pragma once

#include "types.hpp"
#include <concepts>
#include <type_traits>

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

template<class To>
concept DrawRecorder =
    std::default_initializable<typename To::Program> && std::is_trivially_copyable_v<typename To::Program> &&
    std::default_initializable<typename To::Table> && std::is_trivially_copyable_v<typename To::Table> &&
    requires(To& to, const typename To::Program& program, const typename To::Table& table, const SceneDraw& draw) {
        // False without a program, for example while a browser has none for it. The caller then leaves its draws out.
        { to.program(program) } -> std::same_as<bool>;
        // After the program. An empty part of a table leaves what is bound.
        to.table(table);
        // Each kind of draw brings its own triangles and numbers. These are the triangles of the scene.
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
