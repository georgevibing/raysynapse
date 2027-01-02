#pragma once
// Serialization of structs. One function lists the fields of a type and is used for both directions:
//
//     struct Player {
//         glm::vec3 at{0};
//         float health = 100;
//         std::vector<Item> bag;
//     };
//     void fields(raysynapse::save::Fields& f, Player& p) {
//         f("at", p.at);
//         f("health", p.health).was("hp"); // Name in older saves.
//         f("bag", p.bag);                 // Item needs its own fields function.
//     }
//
//     Bytes bytes = pack(player);
//     if (!unpack(bytes, player, &problems)) ... // `player` is unchanged.
//
// Every value is stored with its name and type. Fields missing in the data keep their initial value, unknown fields are
// skipped, and the order does not matter. Instead of a free function a type can have a member `void fields(Fields& f)`.
//
// Supported types: bool, numbers, enums, strings, glm vectors, matrices and quaternions, std::vector, array, deque,
// list, map, set, optional, pair, tuple, variant, unique_ptr, shared_ptr and Value.

#include "value.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <utility>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4459) // Local names in this header can hide global names of the application.
#endif

namespace raysynapse::save {
class Fields;
template <class T> [[nodiscard]] Bytes pack(const T& value, Problems* problems = nullptr);
// Returns false for damaged or unknown data. `value` changes only when it returns true, except for types that are not
// default-constructible or not movable. Values that no longer fit keep their initial value and are listed in
// `problems`.
template <class T> [[nodiscard]] bool unpack(std::span<const std::byte> bytes, T& value, Problems* problems = nullptr);

namespace detail {
template <class T> inline constexpr bool never = false;
template <class T> concept Numeric = std::is_arithmetic_v<T> && !std::is_same_v<T, bool> && sizeof(T) <= 8;
template <Numeric T> constexpr Number numberOf() {
    if constexpr (std::is_floating_point_v<T>)
        return sizeof(T) == 4 ? Number::f32 : Number::f64;
    else
        return Number((sizeof(T) == 1 ? 0 : sizeof(T) == 2 ? 2 : sizeof(T) == 4 ? 4 : 6) + (std::is_signed_v<T> ? 1 : 0));
}
// Types stored as contiguous numbers: a number, a vector, a matrix.
template <class T> struct Row {
    static constexpr std::size_t count = 0;
};
template <Numeric T> struct Row<T> {
    using One = T;
    static constexpr std::size_t count = 1;
};
template <> struct Row<std::byte> {
    using One = std::uint8_t;
    static constexpr std::size_t count = 1;
};
template <glm::length_t L, Numeric T, glm::qualifier Q> struct Row<glm::vec<L, T, Q>> {
    using One = T;
    static constexpr std::size_t count = std::size_t(L);
};
template <glm::length_t C, glm::length_t R, Numeric T, glm::qualifier Q> struct Row<glm::mat<C, R, T, Q>> {
    using One = T;
    static constexpr std::size_t count = std::size_t(C * R);
};
template <Numeric T, glm::qualifier Q> struct Row<glm::qua<T, Q>> {
    using One = T;
    static constexpr std::size_t count = 4; // In the memory order of glm.
};
template <class T> concept Rowed = Row<T>::count > 0 && sizeof(T) == Row<T>::count * sizeof(typename Row<T>::One);

template <class T, template <class...> class Of> inline constexpr bool is = false;
template <template <class...> class Of, class... A> inline constexpr bool is<Of<A...>, Of> = true;
template <class T> inline constexpr bool isArray = std::is_bounded_array_v<T>;
template <class T, std::size_t N> inline constexpr bool isArray<std::array<T, N>> = true;

template <class T> concept Own = requires(Fields& f, T& value) { value.fields(f); };
template <class T> concept Free = requires(Fields& f, T& value) { fields(f, value); };
template <class T> concept Map = requires { typename T::mapped_type; typename T::key_type; };
template <class T> concept Set = !Map<T> && requires(T& all, typename T::key_type key) { all.insert(std::move(key)); };
template <class T> concept Growing = requires(T& all) { all.emplace_back(); all.clear(); all.size(); };

template <class T> inline const char mark = 0; // Its address identifies the type.
struct Scalar {
    enum Kind : std::uint8_t { integer, natural, real } kind = integer;
    std::int64_t i = 0;
    std::uint64_t n = 0;
    double r = 0;
};
template <Numeric N> bool fits(const Scalar& from, N& to) {
    using Limits = std::numeric_limits<N>;
    if constexpr (std::is_floating_point_v<N>) {
        to = from.kind == Scalar::real ? N(from.r) : from.kind == Scalar::natural ? N(from.n) : N(from.i);
        return from.kind != Scalar::real || std::isfinite(to) || !std::isfinite(from.r);
    } else {
        // Character types are handled as numbers, which std::in_range does not accept.
        const auto small = [&](auto value) {
            using Wide = std::conditional_t<std::is_signed_v<N>, std::int64_t, std::uint64_t>;
            if (std::cmp_less(value, Wide(Limits::min())) || std::cmp_greater(value, Wide(Limits::max())))
                return false;
            to = N(value);
            return true;
        };
        if (from.kind == Scalar::integer)
            return small(from.i);
        if (from.kind == Scalar::natural)
            return small(from.n);
        if (!(from.r > -0x1p63 && from.r < 0x1p63))
            return false;
        return small(std::int64_t(from.r));
    }
}
} // namespace detail

// Maps the names in a save to the types derived from a base class:
//
//     const Kinds<Enemy> enemies = Kinds<Enemy>().add<Goblin>("goblin").add<Troll>("troll").gone("ghost");
//     f("enemies", world.enemies, enemies); // std::vector<std::unique_ptr<Enemy>>
template <class Base> class Kinds {
  public:
    struct One {
        std::string name;
        std::type_index type;
        std::unique_ptr<Base> (*make)();
        void (*save)(Fields&, const Base&);
        bool (*load)(Fields&, Base&);
    };
    template <std::derived_from<Base> T> Kinds& add(std::string name);
    Kinds& was(std::string name) { // An older name of the type added last.
        if (all.empty())
            throw std::logic_error("Call add before was");
        older.emplace_back(std::move(name), all.size() - 1);
        return *this;
    }
    Kinds& gone(std::string name) { // A type that no longer exists. Objects of it are dropped without a problem being reported.
        dropped.push_back(std::move(name));
        return *this;
    }
    [[nodiscard]] const One* find(const Base& object) const {
        const auto at = std::ranges::find(all, std::type_index(typeid(object)), &One::type);
        return at == all.end() ? nullptr : &*at;
    }
    [[nodiscard]] const One* find(std::string_view name) const {
        if (const auto at = std::ranges::find(all, name, &One::name); at != all.end())
            return &*at;
        const auto at = std::ranges::find(older, name, &std::pair<std::string, std::size_t>::first);
        return at == older.end() ? nullptr : &all[at->second];
    }
    [[nodiscard]] bool isGone(std::string_view name) const { return std::ranges::find(dropped, name) != dropped.end(); }

  private:
    std::vector<One> all;
    std::vector<std::pair<std::string, std::size_t>> older;
    std::vector<std::string> dropped;
};

// Returned by f("name", value) for further options of the field.
template <class T, class Read> class Field {
  public:
    Field(Fields& in, T& what, Read how, bool there) : f(in), value(what), read(how), found(there) {}
    Field& was(const char* name); // A name of the field in older saves. Can be called several times.
    // Clamps the loaded value. NaN becomes `low`.
    template <class N>
        requires detail::Numeric<T>
    Field& within(N low, N high);
    explicit operator bool() const { return found; } // True when the field was present in the data. Always true while saving.

  private:
    Fields& f;
    T& value;
    Read read;
    bool found;
};

class Fields {
  public:
    ~Fields();
    Fields(const Fields&) = delete;
    Fields& operator=(const Fields&) = delete;

    [[nodiscard]] bool loading() const { return reading; }

    template <class T> auto operator()(const char* name, T& value) {
        return field(name, value, [](Fields& f, const T& v) { f.write(v); }, [](Fields& f, T& v) { return f.read(v); });
    }
    // Stores an enum by name. `names` lists the values from 0. This keeps saves valid when the order of the enum
    // changes.
    template <class E>
        requires std::is_enum_v<E>
    auto operator()(const char* name, E& value, std::initializer_list<const char*> names) {
        return field(name, value, [names](Fields& f, const E& v) { f.putChoice(std::int64_t(v), names); },
                     [names](Fields& f, E& v) {
                         std::int64_t out = 0;
                         return f.getChoice(out, names) && (v = E(out), true);
                     });
    }
    // Polymorphic objects: one std::unique_ptr, or a std::vector of them.
    template <class T, class Base> auto operator()(const char* name, T& value, const Kinds<Base>& kinds) {
        return field(name, value, [&kinds](Fields& f, const T& v) { f.writeKinds(v, kinds); },
                     [&kinds](Fields& f, T& v) { return f.readKinds(v, kinds); });
    }

    // Version of the type, for changes that was() cannot express. Has to be the first call. Returns the version of the
    // data. Data of an older version is passed to `migrate` before any field is read:
    //
    //     f.version(3, [](Value& old, unsigned from) {
    //         if (from < 2) old["speed"] = old["kmh"].get<float>() / 3.6f;
    //     });
    unsigned version(unsigned now, const std::function<void(Value& old, unsigned from)>& migrate = {});

    // Pointers between objects. The target calls self() and the pointers call refer(). Both have to be in the same
    // pack. Use IDs for references between packs.
    template <class T> void self(T* me) { declare(me, &detail::mark<T>); }
    template <class T> void refer(const char* name, T*& target) {
        point(name, target, &target, &detail::mark<T>, [](void* slot, void* to) { *static_cast<T**>(slot) = static_cast<T*>(to); });
    }

    // Loads the fields that this version does not know into `unknown` and writes them back when saving. Has to be the
    // last call.
    void rest(Value& unknown);
    // Stores the memory of trivially copyable structs directly. Fast and compact, but not readable after any change to
    // the struct.
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void raw(const char* name, std::vector<T>& all) {
        if (!reading)
            return key(name), putNumbers(Number::u8, all.data(), all.size() * sizeof(T));
        if (!seek(name))
            return;
        std::size_t bytes = 0;
        if (const auto* from = rawBytes(bytes, sizeof(T))) {
            all.resize(bytes / sizeof(T));
            copy(all.data(), from, bytes);
        }
        done();
    }
    // Called after all data is loaded and all pointers are set. `object` is at its final address.
    template <class T, class F> void after(T& object, F call) {
        if (reading)
            later(&object, [call = std::move(call)](void* at) { call(*static_cast<T*>(at)); });
    }
    void problem(std::string_view what); // Adds a problem with the current path in the data.

  private:
    struct State;
    std::unique_ptr<State> state;
    bool reading = false;

    Fields();                                          // For saving.
    explicit Fields(std::span<const std::byte> bytes); // For loading.
    template <class T> friend Bytes pack(const T&, Problems*);
    template <class T> friend bool unpack(std::span<const std::byte>, T&, Problems*);
    template <class T> friend class Kinds;
    template <class T, class Read> friend class Field;

    // ---- Saving ----
    void key(const char* name);
    void putNothing();
    void putBool(bool value);
    void putInteger(std::int64_t value);
    void putNatural(std::uint64_t value);
    void putFloat(float value);
    void putDouble(double value);
    void putText(std::string_view text);
    void putNumbers(Number type, const void* from, std::size_t count);
    void putChoice(std::int64_t value, std::initializer_list<const char*> names);
    void putValue(const Value& value);
    std::size_t open(bool object, std::size_t count = 0); // Returns the value to pass to close().
    void close(std::size_t mark);
    std::int64_t share(const void* object, const void* type, bool& fresh);
    Bytes finish(Problems* problems);

    // ---- Loading ----
    [[nodiscard]] bool good() const;
    [[nodiscard]] bool intact(); // Validates the complete data before it is read in place.
    bool seek(const char* name); // Moves to the value of a field. Read it and then call done().
    void done();
    bool nothing(); // Reads an empty value, if there is one.
    bool getBool(bool& value);
    bool getScalar(detail::Scalar& value);
    bool getText(std::string& text);
    bool getChoice(std::int64_t& value, std::initializer_list<const char*> names);
    bool getValue(Value& value);
    // A row of numbers of any type. Returns the count, then each number.
    bool openNumbers(std::size_t& count, Number& type, const std::byte*& bytes);
    void closeNumbers();
    const std::byte* rawBytes(std::size_t& bytes, std::size_t each);
    bool openList(std::size_t& count);
    void closeList();
    bool openObject();
    void closeObject();
    void item(std::size_t index); // Sets the list index for the path in problems.
    bool room(std::size_t count, std::size_t each); // Limits allocations for damaged data.
    bool wrong(const char* expected); // Skips the value and reports its actual type.
    bool misfit(const char* what);
    static void copy(void* to, const std::byte* from, std::size_t bytes);
    static void convert(Number type, const std::byte* from, std::size_t index, detail::Scalar& to);
    void settle(void* from, std::size_t size, void* to, Problems* problems);
    void report(Problems* problems);
    std::shared_ptr<void>* shared(std::int64_t id, const void* type);

    void declare(void* me, const void* type);
    void point(const char* name, void* target, void* slot, const void* type, void (*set)(void*, void*));
    void later(void* object, std::function<void(void*)> call);

    template <class T, class Write, class Read> Field<T, Read> field(const char* name, T& value, Write save, Read load) {
        bool found = true;
        if (reading)
            found = take(name, value, load);
        else
            key(name), save(*this, value);
        return Field<T, Read>(*this, value, load, found);
    }
    template <class T, class Read> bool take(const char* name, T& value, Read& load) {
        if (!seek(name))
            return false;
        load(*this, value);
        done();
        return true;
    }

    template <class T> void write(const T& value) {
        using namespace detail;
        if constexpr (std::is_same_v<T, Value>)
            putValue(value);
        else if constexpr (std::is_same_v<T, bool>)
            putBool(value);
        else if constexpr (std::is_enum_v<T> && !std::is_same_v<T, std::byte>)
            write(static_cast<std::underlying_type_t<T>>(value));
        else if constexpr (Numeric<T>) {
            if constexpr (std::is_same_v<T, float>)
                putFloat(value);
            else if constexpr (std::is_floating_point_v<T>)
                putDouble(value);
            else if constexpr (std::is_signed_v<T>)
                putInteger(value);
            else
                putNatural(value);
        } else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view>)
            putText(value);
        else if constexpr (Rowed<T>)
            putNumbers(numberOf<typename Row<T>::One>(), &value, Row<T>::count);
        else if constexpr (is<T, std::vector> || isArray<T>) {
            using One = std::remove_cvref_t<decltype(*std::begin(value))>;
            if constexpr (std::is_same_v<T, std::vector<bool>>) {
                const std::vector<std::uint8_t> bytes(value.begin(), value.end());
                putNumbers(Number::u8, bytes.data(), bytes.size());
            } else if constexpr (Rowed<One>)
                putNumbers(numberOf<typename Row<One>::One>(), std::data(value), std::size(value) * Row<One>::count);
            else
                each(value, std::size(value));
        } else if constexpr (Map<T>) {
            const auto mark = open(false, value.size() * 2);
            for (const auto& [name, one] : value)
                write(name), write(one);
            close(mark);
        } else if constexpr (is<T, std::optional> || is<T, std::unique_ptr>) {
            if (value)
                write(*value);
            else
                putNothing();
        } else if constexpr (is<T, std::shared_ptr>) {
            if (!value)
                return putNothing();
            bool fresh = false; // Each object is written once.
            const auto id = share(value.get(), &detail::mark<typename T::element_type>, fresh);
            const auto mark = open(false, fresh ? 2 : 1);
            putInteger(id);
            if (fresh)
                write(*value);
            close(mark);
        } else if constexpr (is<T, std::pair> || is<T, std::tuple>) {
            const auto mark = open(false, std::tuple_size_v<T>);
            std::apply([&](const auto&... one) { (write(one), ...); }, value);
            close(mark);
        } else if constexpr (is<T, std::variant>) {
            const auto mark = open(false, 2);
            putNatural(value.index());
            std::visit([&](const auto& one) { write(one); }, value);
            close(mark);
        } else if constexpr (std::is_same_v<T, std::monostate>)
            putNothing();
        else if constexpr (Own<T> || Free<T>) {
            const auto mark = open(true);
            // The function is shared by saving and loading, so it takes a mutable reference.
            if constexpr (Own<T>)
                const_cast<T&>(value).fields(*this);
            else
                fields(*this, const_cast<T&>(value));
            close(mark);
        } else if constexpr (Set<T> || Growing<T>)
            each(value, value.size());
        else if constexpr (std::is_pointer_v<T>)
            static_assert(never<T>, "Save a pointer with f.refer(name, pointer), and call f.self(this) in what it points at");
        else
            static_assert(never<T>, "Write void fields(raysynapse::save::Fields& f, T& value) beside this type");
    }
    template <class T> void each(const T& all, std::size_t count) {
        const auto mark = open(false, count);
        for (const auto& one : all)
            write(one);
        close(mark);
    }

    // Each overload consumes the whole value, also on a type mismatch. Returns false when `value` was not changed.
    template <class T> bool read(T& value) {
        using namespace detail;
        if constexpr (std::is_same_v<T, Value>)
            return getValue(value);
        else if constexpr (std::is_same_v<T, bool>)
            return getBool(value);
        else if constexpr (std::is_enum_v<T> && !std::is_same_v<T, std::byte>) {
            auto number = static_cast<std::underlying_type_t<T>>(value);
            return read(number) && (value = T(number), true);
        } else if constexpr (Numeric<T>) {
            Scalar from;
            T to{};
            if (!getScalar(from))
                return false;
            if (!fits(from, to))
                return misfit("this number does not fit");
            value = to;
            return true;
        } else if constexpr (std::is_same_v<T, std::string>)
            return getText(value);
        else if constexpr (Rowed<T>) {
            T fresh = value;
            return numbers(reinterpret_cast<typename Row<T>::One*>(&fresh), Row<T>::count, true) && (value = fresh, true);
        } else if constexpr (std::is_same_v<T, std::vector<bool>>) {
            std::vector<std::uint8_t> bytes;
            return read(bytes) && (value.assign(bytes.begin(), bytes.end()), true);
        } else if constexpr (is<T, std::vector>) {
            using One = typename T::value_type;
            if constexpr (Rowed<One>)
                return growing(value);
            else {
                std::size_t count = 0;
                if (!openList(count))
                    return false;
                value.clear();
                if (room(count, sizeof(One))) {
                    value.resize(count); // Resized first so that pointers to the elements stay valid.
                    for (std::size_t i = 0; i < count; ++i)
                        item(i), read(value[i]);
                }
                closeList();
                return true;
            }
        } else if constexpr (isArray<T>) {
            using One = std::remove_cvref_t<decltype(*std::begin(value))>;
            if constexpr (Rowed<One>)
                return numbers(reinterpret_cast<typename Row<One>::One*>(std::data(value)), std::size(value) * Row<One>::count, false);
            else {
                std::size_t count = 0;
                if (!openList(count))
                    return false;
                for (std::size_t i = 0; i < std::min(count, std::size(value)); ++i)
                    item(i), read(value[i]);
                closeList();
                if (count > std::size(value))
                    problem("there are more of them than this version of the game has");
                return true;
            }
        } else if constexpr (Map<T>) {
            std::size_t count = 0;
            if (!openList(count))
                return false;
            value.clear();
            if (room(count / 2, sizeof(typename T::value_type) + 32))
                for (std::size_t i = 0; i + 1 < count && good(); i += 2) {
                    typename T::key_type name{};
                    item(i / 2);
                    const bool named = read(name);
                    typename T::mapped_type spare{};
                    read(named ? value.try_emplace(std::move(name)).first->second : spare);
                }
            closeList();
            return true;
        } else if constexpr (is<T, std::optional> || is<T, std::unique_ptr>) {
            if (nothing())
                return value.reset(), true;
            if constexpr (is<T, std::optional>)
                value.emplace();
            else
                value = std::make_unique<typename T::element_type>();
            return read(*value);
        } else if constexpr (is<T, std::shared_ptr>) {
            using One = typename T::element_type;
            if (nothing())
                return value.reset(), true;
            std::size_t count = 0;
            if (!openList(count))
                return false;
            Scalar id;
            if (count && getScalar(id))
                if (auto* known = shared(id.i, &mark<One>)) {
                    const bool fresh = !*known;
                    if (fresh)
                        *known = std::make_shared<One>();
                    value = std::static_pointer_cast<One>(*known);
                    if (fresh && count > 1)
                        read(*value);
                }
            closeList();
            return true;
        } else if constexpr (is<T, std::pair> || is<T, std::tuple>) {
            std::size_t count = 0, i = 0;
            if (!openList(count))
                return false;
            std::apply([&](auto&... one) { ((i < count ? (item(i), ++i, void(read(one))) : void()), ...); }, value);
            closeList();
            return true;
        } else if constexpr (is<T, std::variant>) {
            std::size_t count = 0;
            if (!openList(count))
                return false;
            Scalar index;
            bool known = false;
            if (count > 1 && getScalar(index))
                known = alternative(value, std::size_t(index.i), std::make_index_sequence<std::variant_size_v<T>>());
            closeList();
            if (!known)
                problem("this version of the game does not know what this is");
            return known;
        } else if constexpr (std::is_same_v<T, std::monostate>)
            return nothing() || wrong("nothing");
        else if constexpr (Own<T> || Free<T>) {
            if (!openObject())
                return false;
            if constexpr (Own<T>)
                value.fields(*this);
            else
                fields(*this, value);
            closeObject();
            return true;
        } else if constexpr (Set<T>) {
            std::size_t count = 0;
            if (!openList(count))
                return false;
            value.clear();
            if (room(count, sizeof(typename T::value_type) + 32))
                for (std::size_t i = 0; i < count && good(); ++i) {
                    typename T::key_type one{};
                    item(i);
                    if (read(one))
                        value.insert(std::move(one));
                }
            closeList();
            return true;
        } else if constexpr (Growing<T>) {
            std::size_t count = 0;
            if (!openList(count))
                return false;
            value.clear();
            if (room(count, sizeof(typename T::value_type)))
                for (std::size_t i = 0; i < count && good(); ++i) {
                    item(i);
                    read(value.emplace_back());
                }
            closeList();
            return true;
        } else if constexpr (std::is_pointer_v<T>)
            static_assert(never<T>, "Load a pointer with f.refer(name, pointer), and call f.self(this) in what it points at");
        else
            static_assert(never<T>, "Write void fields(raysynapse::save::Fields& f, T& value) beside this type");
    }
    template <class T, std::size_t... I> bool alternative(T& value, std::size_t index, std::index_sequence<I...>) {
        return ((index == I ? (read(value.template emplace<I>()), true) : false) || ...);
    }
    template <class N> static void one(Number type, const std::byte* from, std::size_t count, N* to, bool& all) {
        if (type == detail::numberOf<N>())
            return copy(to, from, count * sizeof(N));
        for (std::size_t i = 0; i < count; ++i) {
            detail::Scalar value;
            convert(type, from, i, value);
            all &= detail::fits(value, to[i]);
        }
    }
    // The same from a list, as used by JSON. Returns the number of numeric entries and reports the others.
    template <class N> std::size_t listed(N* to, std::size_t count) {
        std::size_t right = 0;
        for (std::size_t i = 0; i < count && good(); ++i) {
            detail::Scalar value;
            item(i);
            if (getScalar(value))
                right += detail::fits(value, to[i]) || misfit("this number does not fit");
        }
        return right;
    }
    // Reads into a fixed size. `exact` rejects any other count.
    template <class N> bool numbers(N* to, std::size_t size, bool exact) {
        std::size_t count = 0;
        Number type{};
        const std::byte* from = nullptr;
        if (!openNumbers(count, type, from))
            return false;
        const auto used = std::min(count, size);
        const bool right = !exact || count == size;
        bool all = right;
        if (right && from)
            one(type, from, used, to, all);
        else if (right)
            all = listed(to, used) == used;
        closeNumbers();
        if (!right || (!all && from))
            problem(right ? "some of these numbers do not fit" : "the number of values does not match");
        else if (count > size)
            problem("there are more of them than this version of the game has");
        return all;
    }
    template <class T> bool growing(T& all) {
        using Row = detail::Row<typename T::value_type>;
        std::size_t count = 0;
        Number type{};
        const std::byte* from = nullptr;
        if (!openNumbers(count, type, from))
            return false;
        bool right = count % Row::count == 0, whole = true;
        if (!right)
            problem("the number of values does not match");
        else if ((right = room(count, sizeof(typename Row::One)))) {
            T fresh(count / Row::count);
            auto* to = reinterpret_cast<typename Row::One*>(fresh.data());
            if (from)
                one(type, from, count, to, whole);
            else
                right = listed(to, count) || !count;
            if (!whole)
                problem("some of these numbers do not fit");
            if (right)
                all = std::move(fresh);
        }
        closeNumbers();
        return right;
    }

    template <class T, class Base> void writeKinds(const T& value, const Kinds<Base>& kinds) {
        if constexpr (detail::is<T, std::unique_ptr>) {
            if (!value)
                return putNothing();
            const auto* kind = kinds.find(*value);
            if (!kind) {
                problem("Kinds has no name for the type of this object, so it is not saved");
                return putNothing();
            }
            const auto mark = open(false, 2);
            putText(kind->name);
            kind->save(*this, *value);
            close(mark);
        } else {
            const auto mark = open(false, value.size());
            for (const auto& one : value)
                writeKinds(one, kinds);
            close(mark);
        }
    }
    template <class T, class Base> bool readKinds(T& value, const Kinds<Base>& kinds) {
        if constexpr (detail::is<T, std::unique_ptr>) {
            value.reset();
            if (nothing())
                return true;
            std::size_t count = 0;
            std::string name;
            if (!openList(count))
                return false;
            if (count == 2 && getText(name)) {
                if (const auto* kind = kinds.find(std::string_view(name))) {
                    value = kind->make();
                    kind->load(*this, *value);
                }
            }
            closeList();
            if (!value && good() && !kinds.isGone(name))
                problem("this version of the game has no \"" + name.substr(0, 64) + "\"");
            return value != nullptr;
        } else {
            std::size_t count = 0;
            if (!openList(count))
                return false;
            value.clear();
            if (room(count, sizeof(typename T::value_type)))
                for (std::size_t i = 0; i < count && good(); ++i) {
                    typename T::value_type one;
                    item(i);
                    if (readKinds(one, kinds))
                        value.push_back(std::move(one));
                }
            closeList();
            return true;
        }
    }
};

template <class T, class Read> Field<T, Read>& Field<T, Read>::was(const char* name) {
    if (!found)
        found = f.take(name, value, read);
    return *this;
}
template <class T, class Read>
template <class N>
    requires detail::Numeric<T>
Field<T, Read>& Field<T, Read>::within(N low, N high) {
    if (f.loading() && found && !(value >= T(low) && value <= T(high)))
        value = value > T(high) ? T(high) : T(low);
    return *this;
}
template <class Base> template <std::derived_from<Base> T> Kinds<Base>& Kinds<Base>::add(std::string name) {
    if (find(std::string_view(name)))
        throw std::logic_error("Two kinds have the name \"" + name + "\"");
    all.push_back({std::move(name), typeid(T), []() -> std::unique_ptr<Base> { return std::make_unique<T>(); },
                   [](Fields& f, const Base& value) { f.write(static_cast<const T&>(value)); },
                   [](Fields& f, Base& value) { return f.read(static_cast<T&>(value)); }});
    return *this;
}

template <class T> Bytes pack(const T& value, Problems* problems) {
    Fields f;
    f.write(value);
    return f.finish(problems);
}
template <class T> bool unpack(std::span<const std::byte> bytes, T& value, Problems* problems) {
    Fields f(bytes);
    if constexpr (std::default_initializable<T> && std::is_move_assignable_v<T>) {
        const auto fresh = std::make_unique<T>();
        if (!f.read(*fresh) || !f.good())
            return f.report(problems), false;
        value = std::move(*fresh);
        f.settle(fresh.get(), sizeof(T), &value, problems);
    } else {
        if (!f.intact() || !f.read(value))
            return f.report(problems), false;
        f.settle(nullptr, 0, nullptr, problems);
    }
    return true;
}

template <class T>
    requires(!std::is_same_v<std::remove_cvref_t<T>, Value>)
Value::Value(const T& value) {
    if constexpr (std::is_convertible_v<const T&, std::string_view>)
        data = std::string(std::string_view(value));
    else
        (void)unpack(pack(value), *this);
}
template <class T> T Value::get(T otherwise) const {
    (void)unpack(pack(*this), otherwise);
    return otherwise;
}
} // namespace raysynapse::save
#ifdef _MSC_VER
#pragma warning(pop)
#endif
