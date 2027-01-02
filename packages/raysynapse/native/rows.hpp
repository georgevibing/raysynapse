#pragma once
// Passes poses, lists of numbers and results between JavaScript and the optional WebAssembly modules.

#include <emscripten/val.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace package {
template <class T> std::span<const T> view(std::uintptr_t at, std::size_t count) { return {reinterpret_cast<const T*>(at), count}; }
inline std::span<const std::byte> bytes(std::uintptr_t at, std::size_t size) { return view<std::byte>(at, size); }
inline emscripten::val array(std::span<const std::byte> from) { // Returns a copy in JavaScript memory.
    return emscripten::val::global("Uint8Array").new_(emscripten::typed_memory_view(from.size(), reinterpret_cast<const unsigned char*>(from.data())));
}

// The numbers of a result. They stay valid until the row is filled again.
class Row {
    std::vector<double> all;

  public:
    Row& start() {
        all.clear();
        return *this;
    }
    template <class... T> Row& add(T... numbers) {
        (all.push_back(double(numbers)), ...);
        return *this;
    }
    Row& add(glm::vec3 at) { return add(at.x, at.y, at.z); }
    Row& add(glm::quat turn) { return add(turn.x, turn.y, turn.z, turn.w); }
    [[nodiscard]] std::uintptr_t at() const { return reinterpret_cast<std::uintptr_t>(all.data()); }
};

// Ten floats: a position, a rotation as x, y, z and w, and a scale.
struct Placed {
    glm::vec3 at;
    glm::quat turn;
    glm::vec3 scale;
    explicit Placed(std::uintptr_t from) {
        const auto n = view<float>(from, 10);
        at = {n[0], n[1], n[2]}, turn = glm::quat(n[6], n[3], n[4], n[5]), scale = {n[7], n[8], n[9]};
    }
};

// A handle as one double: slot + version * 2^32. 0 is the null handle.
template <class Handle> double pack(const Handle& handle) { return handle.version ? double(handle.slot) + double(handle.version) * 4294967296. : 0; }
template <class Handle> Handle unpack(double key) {
    Handle out;
    if (key > 0) {
        out.version = std::uint32_t(key / 4294967296.);
        out.slot = std::uint32_t(key - double(out.version) * 4294967296.);
    }
    return out;
}
} // namespace package
