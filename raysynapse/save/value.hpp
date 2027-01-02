#pragma once
// Serialized data without its C++ type, for migrations, unknown fields and tools. Every serializable type converts to a
// Value and back.
//
//     Value door = Door{.open = true};
//     door["open"] = false;
//     door.rename("hp", "health");
//     Door again = door.get<Door>();

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace raysynapse::save {
using Bytes = std::vector<std::byte>;
using Problems = std::vector<std::string>; // One sentence each, with the path: "bag[3].count: 300 does not fit".

// Element type of stored number arrays, such as the heights of a terrain.
enum class Number : std::uint8_t { u8, i8, u16, i16, u32, i32, u64, i64, f32, f64 };
[[nodiscard]] std::size_t sizeOf(Number type);

class Value {
  public:
    enum class Kind : std::uint8_t { nothing, boolean, integer, real, text, numbers, list, object };
    using List = std::vector<Value>;
    struct Numbers {
        Number type = Number::u8;
        Bytes bytes;
        bool operator==(const Numbers&) const = default;
    };
    struct Object {
        unsigned version = 0; // Version of the type. 0 for none.
        std::vector<std::string> names;
        std::vector<Value> values; // In the order of `names`.
        bool operator==(const Object& other) const;
    };
    using Data = std::variant<std::monostate, bool, std::int64_t, std::uint64_t, float, double, std::string, Numbers, List, Object>;

    Value() = default; // Null.
    template <class T>
        requires(!std::is_same_v<std::remove_cvref_t<T>, Value>)
    Value(const T& value); // From any serializable type.
    [[nodiscard]] static Value of(Data data) {
        Value out;
        out.data = std::move(data);
        return out;
    }

    [[nodiscard]] Kind kind() const;
    [[nodiscard]] bool operator==(const Value&) const = default;
    explicit operator bool() const { return kind() != Kind::nothing; }

    // Converts to T, or returns `otherwise` when it does not fit.
    template <class T> [[nodiscard]] T get(T otherwise = {}) const;

    // ---- Objects ----
    Value& operator[](std::string_view name); // Adds a missing member. A null value becomes an object.
    [[nodiscard]] const Value* find(std::string_view name) const;
    [[nodiscard]] Value* find(std::string_view name);
    bool remove(std::string_view name);
    bool rename(std::string_view from, std::string_view to); // Replaces an existing member with the new name.
    [[nodiscard]] std::span<const std::string> names() const; // Empty when this is not an object.

    // ---- Lists ----
    [[nodiscard]] List& list(); // A null value becomes a list. Throws std::logic_error for other types.
    [[nodiscard]] std::size_t size() const; // Number of elements of a list or an array, or of members of an object.

    [[nodiscard]] const Data& raw() const { return data; }
    [[nodiscard]] Data& raw() { return data; }

  private:
    Data data;
};

// JSON. Number arrays become lists. `spaces` is the indentation, and 0 writes one line.
[[nodiscard]] std::string json(const Value& value, unsigned spaces = 2);
[[nodiscard]] std::optional<Value> fromJson(std::string_view text, std::string* problem = nullptr);

// The changes that turn `from` into `to`, such as a shipped level and its current state. Lists of objects with a member
// `id` are compared by id, which keeps the result small.
[[nodiscard]] Value changes(const Value& from, const Value& to, std::string_view id = "id");
// Applies changes to `from` or to a newer version of it. Changes to missing members are skipped and listed in
// `problems`.
[[nodiscard]] Value changed(Value from, const Value& changes, Problems* problems = nullptr);

// XXH64 hash, for comparisons.
[[nodiscard]] std::uint64_t fingerprint(std::span<const std::byte> bytes);
} // namespace raysynapse::save

#include "fields.hpp" // The serializable types, and the definitions of the templates above.
