#pragma once
// Inside the module: values one after the other, written or read by the same code, with a sum that finds damage.
#include "tile.hpp"

#include <cstring>
#include <type_traits>
#include <utility>

namespace engine::navigation::detail {
class Notes {
    std::vector<std::byte> bytes;
    std::size_t at = 0;
    bool writes, fine = true;

  public:
    Notes() : writes(true) {}
    explicit Notes(std::span<const std::byte> all) : bytes(all.begin(), all.end()), writes(false) {
        std::uint64_t sum = 0;
        if (!(fine = bytes.size() >= sizeof sum))
            return;
        std::memcpy(&sum, bytes.data() + bytes.size() - sizeof sum, sizeof sum);
        bytes.resize(bytes.size() - sizeof sum);
        fine = sum == hash(bytes);
    }
    std::vector<std::byte> sealed() {
        auto sum = hash(bytes);
        (*this)(sum);
        return std::move(bytes);
    }
    [[nodiscard]] bool writing() const { return writes; }
    [[nodiscard]] bool good() const { return fine; }
    [[nodiscard]] bool done() const { return fine && at == bytes.size(); }
    void fail() { fine = false; }

    template <class T>
        requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
    void operator()(T& value) {
        if (writes) {
            const auto from = bytes.size();
            bytes.resize(from + sizeof(T));
            std::memcpy(bytes.data() + from, &value, sizeof(T));
        } else if (fine = fine && bytes.size() - at >= sizeof(T); fine) {
            if constexpr (std::is_same_v<T, bool>)
                value = bytes[at] != std::byte(0);
            else
                std::memcpy(&value, bytes.data() + at, sizeof(T));
            if constexpr (std::is_floating_point_v<T>)
                fine = value == value;
            at += sizeof(T);
        }
    }
    void operator()(glm::vec2& v) { (*this)(v.x), (*this)(v.y); }
    void operator()(glm::vec3& v) { (*this)(v.x), (*this)(v.y), (*this)(v.z); }
    template <class T, std::size_t n> void operator()(std::array<T, n>& all) {
        for (auto& one : all)
            (*this)(one);
    }
    // The number of things that follow, each of at least `least` bytes.
    std::uint32_t count(std::size_t size, std::size_t least) {
        auto value = std::uint32_t(size);
        (*this)(value);
        if (!writes && fine && value > (bytes.size() - at) / least)
            fine = false;
        return fine ? value : 0;
    }
    template <class A, class B, class... Rest> void operator()(A& a, B& b, Rest&... rest) {
        (*this)(a), (*this)(b);
        ((*this)(rest), ...);
    }
};
} // namespace engine::navigation::detail
