#pragma once
// Saved data without the type it came from: what a migration changes, what an older game does not know,
// and what a tool shows. Every type that can be saved turns into a Value and back.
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

namespace engine::save {
using Bytes = std::vector<std::byte>;
using Problems = std::vector<std::string>; // One sentence each, with the place: "bag[3].count: 300 does not fit".

// How numbers in a row are stored, such as the heights of a terrain.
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
        unsigned version = 0; // Of its type. 0 has none.
        std::vector<std::string> names;
        std::vector<Value> values; // As many as names.
        bool operator==(const Object& other) const;
    };
    using Data = std::variant<std::monostate, bool, std::int64_t, std::uint64_t, float, double, std::string, Numbers, List, Object>;

    Value() = default; // Nothing.
    template <class T>
        requires(!std::is_same_v<std::remove_cvref_t<T>, Value>)
    Value(const T& value); // Anything that can be saved.
    [[nodiscard]] static Value of(Data data) {
        Value out;
        out.data = std::move(data);
        return out;
    }

    [[nodiscard]] Kind kind() const;
    [[nodiscard]] bool operator==(const Value&) const = default;
    explicit operator bool() const { return kind() != Kind::nothing; }

    // As a type of the game, or `otherwise` when it is something else.
    template <class T> [[nodiscard]] T get(T otherwise = {}) const;

    // ---- An object ----
    Value& operator[](std::string_view name); // Adds the member when there is none. Makes nothing an object.
    [[nodiscard]] const Value* find(std::string_view name) const;
    [[nodiscard]] Value* find(std::string_view name);
    bool remove(std::string_view name);
    bool rename(std::string_view from, std::string_view to); // Replaces a member that has the new name.
    [[nodiscard]] std::span<const std::string> names() const; // Empty for everything that is no object.

    // ---- A list ----
    [[nodiscard]] List& list(); // Makes nothing a list. Throws std::logic_error for anything else.
    [[nodiscard]] std::size_t size() const; // Of a list, of numbers, or the members of an object.

    [[nodiscard]] const Data& raw() const { return data; }
    [[nodiscard]] Data& raw() { return data; }

  private:
    Data data;
};

// Text that people can read. Numbers in a row become a list. `spaces` of 0 writes one line.
[[nodiscard]] std::string json(const Value& value, unsigned spaces = 2);
[[nodiscard]] std::optional<Value> fromJson(std::string_view text, std::string* problem = nullptr);

// What turns `from` into `to`, such as a level as you shipped it into the level as the player left it. Lists of
// objects that all have a member `id` are compared one by one, so the change of one door stays small.
[[nodiscard]] Value changes(const Value& from, const Value& to, std::string_view id = "id");
// Apply them to the same `from`, or to a newer one: what is no longer there is left out and named in `problems`.
[[nodiscard]] Value changed(Value from, const Value& changes, Problems* problems = nullptr);

// A number for some bytes, to see whether two are the same. XXH64.
[[nodiscard]] std::uint64_t fingerprint(std::span<const std::byte> bytes);
} // namespace engine::save

#include "fields.hpp" // Which types can be saved, and what the templates above do.
