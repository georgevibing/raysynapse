#pragma once
// Serialization for Ragdoll::save and Breakables::save: consecutive values, followed by a checksum.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace raysynapse::physics::detail {
// Writes values, or reads them in the same order.
class Notes {
    std::vector<std::byte> bytes;
    std::size_t at = 0;
    bool writes, fine = true;
    static std::uint64_t sum(std::span<const std::byte> all) {
        std::uint64_t hash = 14695981039346656037u;
        for (const auto byte : all)
            hash = (hash ^ std::uint64_t(byte)) * 1099511628211u;
        return hash;
    }

  public:
    Notes() : writes(true) {}
    explicit Notes(std::span<const std::byte> all) : bytes(all.begin(), all.end()), writes(false) {
        std::uint64_t check = 0;
        fine = bytes.size() >= sizeof(check);
        if (!fine)
            return;
        std::memcpy(&check, bytes.data() + bytes.size() - sizeof(check), sizeof(check));
        bytes.resize(bytes.size() - sizeof(check));
        fine = check == sum(bytes);
    }
    std::vector<std::byte> sealed() {
        auto check = sum(bytes);
        (*this)(check);
        return std::move(bytes);
    }
    [[nodiscard]] bool writing() const { return writes; }
    [[nodiscard]] bool good() const { return fine; }
    [[nodiscard]] bool done() const { return at == bytes.size(); }
    void refuse() { fine = false; }
    template <class T> void operator()(T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (writes) {
            const auto* from = reinterpret_cast<const std::byte*>(&value);
            bytes.insert(bytes.end(), from, from + sizeof(T));
        } else if (fine && sizeof(T) <= bytes.size() - at) {
            std::memcpy(&value, bytes.data() + at, sizeof(T));
            at += sizeof(T);
        } else {
            fine = false;
        }
    }
    // Reads the length of a list. `each` is the minimum size of an entry in bytes, which limits the length to the
    // remaining data.
    std::uint32_t count(std::size_t size, std::size_t each) {
        auto out = std::uint32_t(size);
        (*this)(out);
        if (!writes && (!fine || out > (bytes.size() - at) / each))
            return refuse(), 0;
        return out;
    }
    template <class T> void list(std::vector<T>& values) {
        values.resize(count(values.size(), sizeof(T)));
        for (auto& value : values)
            (*this)(value);
    }
};
} // namespace raysynapse::physics::detail
