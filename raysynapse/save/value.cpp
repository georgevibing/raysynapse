// Values without a C++ type: members, JSON and differences.
#include "pack.hpp"
#include "value.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>

#ifdef __EMSCRIPTEN__
#include <emscripten/em_js.h>
// clang-format off
// The number formatting of the standard library adds 100 kB of tables, so the browser does it. The shortest text of a
// float has fewer digits than that of the double in JavaScript.
EM_JS_DEPS(raysynapse_save_numbers, "$stringToUTF8,$UTF8ToString");
EM_JS(void, raysynapse_save_print, (double value, int single, char* out), {
  let text = String(value);
  for (let digits = 6; single && digits < 10; ++digits) {
    const short = Number(value.toPrecision(digits));
    if (Math.fround(short) === value) text = String(short), single = 0;
  }
  stringToUTF8(text, out, 40);
});
EM_JS(double, raysynapse_save_scan, (const char* text, unsigned size), {
  const read = UTF8ToString(text, size), value = Number(read);
  return read && read[0] !== '+' && Number.isFinite(value) ? value : NaN;
});
// clang-format on
#endif

namespace raysynapse::save {
std::size_t sizeOf(Number type) {
    constexpr std::array<std::size_t, 10> sizes{1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
    return std::size_t(type) < sizes.size() ? sizes[std::size_t(type)] : 1;
}

bool Value::Object::operator==(const Object& other) const {
    if (version != other.version || names.size() != other.names.size())
        return false;
    if (names == other.names)
        return values == other.values;
    for (std::size_t i = 0; i < names.size(); ++i) { // The order is ignored.
        const auto at = std::ranges::find(other.names, names[i]);
        if (at == other.names.end() || values[i] != other.values[std::size_t(at - other.names.begin())])
            return false;
    }
    return true;
}
Value::Kind Value::kind() const {
    constexpr std::array kinds{Kind::nothing, Kind::boolean, Kind::integer, Kind::integer, Kind::real,
                               Kind::real,    Kind::text,    Kind::numbers, Kind::list,    Kind::object};
    return kinds[data.index()];
}
const Value* Value::find(std::string_view name) const {
    const auto* all = std::get_if<Object>(&data);
    if (!all)
        return nullptr;
    const auto at = std::ranges::find(all->names, name);
    return at == all->names.end() ? nullptr : &all->values[std::size_t(at - all->names.begin())];
}
Value* Value::find(std::string_view name) {
    return const_cast<Value*>(std::as_const(*this).find(name));
}
Value& Value::operator[](std::string_view name) {
    if (kind() == Kind::nothing)
        data = Object{};
    if (auto* there = find(name))
        return *there;
    auto* all = std::get_if<Object>(&data);
    if (!all)
        throw std::logic_error("This saved value is not an object, so it has no member \"" + std::string(name) + "\"");
    all->names.emplace_back(name);
    return all->values.emplace_back();
}
bool Value::remove(std::string_view name) {
    const auto* there = find(name);
    if (!there)
        return false;
    auto& all = std::get<Object>(data);
    const auto i = there - all.values.data();
    all.names.erase(all.names.begin() + i);
    all.values.erase(all.values.begin() + i);
    return true;
}
bool Value::rename(std::string_view from, std::string_view to) {
    if (!find(from) || from == to)
        return find(from) != nullptr;
    remove(to);
    auto& all = std::get<Object>(data);
    *std::ranges::find(all.names, from) = to;
    return true;
}
std::span<const std::string> Value::names() const {
    const auto* all = std::get_if<Object>(&data);
    return all ? std::span<const std::string>(all->names) : std::span<const std::string>();
}
Value::List& Value::list() {
    if (kind() == Kind::nothing)
        data = List{};
    if (auto* all = std::get_if<List>(&data))
        return *all;
    throw std::logic_error("This saved value is not a list");
}
std::size_t Value::size() const {
    if (const auto* all = std::get_if<List>(&data))
        return all->size();
    if (const auto* row = std::get_if<Numbers>(&data))
        return row->bytes.size() / sizeOf(row->type);
    return names().size();
}

// ---- JSON ----
namespace {
constexpr unsigned deepest = 200;

template <class N> void number(std::string& out, N value) {
    if constexpr (std::is_floating_point_v<N>)
        if (!std::isfinite(value)) {
            out += "null"; // JSON has no representation for NaN and infinity.
            return;
        }
    std::array<char, 40> text{};
#ifdef __EMSCRIPTEN__
    if constexpr (std::is_floating_point_v<N>) {
        raysynapse_save_print(double(value), sizeof(N) == 4, text.data());
        out += text.data();
        return;
    } else
#endif
        out.append(text.data(), std::to_chars(text.data(), text.data() + text.size(), value).ptr);
}
void quoted(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text)
        if (c == '"' || c == '\\')
            out += '\\', out += c;
        else if (c == '\n')
            out += "\\n";
        else if (static_cast<unsigned char>(c) < 32) {
            constexpr std::string_view digits = "0123456789abcdef";
            out += "\\u00", out += digits[std::size_t(c) >> 4], out += digits[std::size_t(c) & 15];
        } else
            out += c;
    out += '"';
}
struct Print {
    std::string& out;
    unsigned spaces, depth = 0;

    void line() {
        if (spaces)
            out += '\n', out.append(std::size_t(depth) * spaces, ' ');
    }
    // Short number lists stay on one line.
    template <class F> void all(char open, char close, std::size_t count, bool flat, F each) {
        out += open;
        ++depth;
        for (std::size_t i = 0; i < count; ++i) {
            if (i)
                out += flat && spaces ? ", " : ",";
            if (!flat)
                line();
            each(i);
        }
        --depth;
        if (count && !flat)
            line();
        out += close;
    }
    void operator()(const Value& value) {
        std::visit(
            [&]<class T>(const T& v) {
                if constexpr (std::is_same_v<T, std::monostate>)
                    out += "null";
                else if constexpr (std::is_same_v<T, bool>)
                    out += v ? "true" : "false";
                else if constexpr (std::is_arithmetic_v<T>)
                    number(out, v);
                else if constexpr (std::is_same_v<T, std::string>)
                    quoted(out, v);
                else if constexpr (std::is_same_v<T, Value::Numbers>)
                    detail::eachNumber(v.type, [&]<class N>(N) {
                        all('[', ']', v.bytes.size() / sizeof(N), true, [&](std::size_t i) {
                            N one;
                            std::memcpy(&one, v.bytes.data() + i * sizeof(N), sizeof(N));
                            if constexpr (sizeof(N) == 1)
                                number(out, int(one));
                            else
                                number(out, one);
                        });
                    });
                else if constexpr (std::is_same_v<T, Value::List>)
                    all('[', ']', v.size(), std::ranges::all_of(v, [](const Value& one) { return one.kind() <= Value::Kind::real; }),
                        [&](std::size_t i) { (*this)(v[i]); });
                else
                    all('{', '}', v.names.size(), false, [&](std::size_t i) {
                        quoted(out, v.names[i]);
                        out += spaces ? ": " : ":";
                        (*this)(v.values[i]);
                    });
            },
            value.raw());
    }
};

struct Parse {
    std::string_view text;
    std::size_t at = 0;
    const char* wrong = nullptr;

    bool fail(const char* why) {
        if (!wrong)
            wrong = why;
        return false;
    }
    void blank() {
        while (at < text.size() && std::string_view(" \t\r\n").contains(text[at]))
            ++at;
    }
    bool take(char c) {
        blank();
        if (at >= text.size() || text[at] != c)
            return false;
        ++at;
        return true;
    }
    bool word(std::string_view expected) {
        if (!text.substr(at).starts_with(expected))
            return fail("Unknown word");
        at += expected.size();
        return true;
    }
    bool four(unsigned& out) {
        const auto digits = text.substr(at, 4);
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), out, 16);
        if (error != std::errc() || digits.size() != 4 || end != digits.data() + 4)
            return fail("\\u needs four digits");
        at += 4;
        return true;
    }
    bool string(std::string& out) {
        for (++at; at < text.size() && text[at] != '"'; ++at) {
            if (static_cast<unsigned char>(text[at]) < 32)
                return fail("A string contains a line break or a control character");
            if (text[at] != '\\') {
                out += text[at];
                continue;
            }
            if (++at >= text.size())
                break;
            constexpr std::string_view marks = "\"\\/bfnrt", meant = "\"\\/\b\f\n\r\t";
            if (const auto i = marks.find(text[at]); i != marks.npos) {
                out += meant[i];
                continue;
            }
            if (text[at++] != 'u')
                return fail("Unknown escape character after \\");
            unsigned code = 0, low = 0;
            if (!four(code))
                return false;
            if (code >= 0xD800 && code < 0xDC00) {
                if (!text.substr(at).starts_with("\\u"))
                    return fail("Half a character");
                at += 2;
                if (!four(low))
                    return false;
                if (low < 0xDC00 || low > 0xDFFF)
                    return fail("Half a character");
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            } else if (code >= 0xDC00 && code < 0xE000)
                return fail("Half a character");
            --at;
            const auto put = [&](unsigned byte) { out += char(byte); };
            if (code < 0x80)
                put(code);
            else if (code < 0x800)
                put(0xC0 | code >> 6), put(0x80 | (code & 63));
            else if (code < 0x10000)
                put(0xE0 | code >> 12), put(0x80 | (code >> 6 & 63)), put(0x80 | (code & 63));
            else
                put(0xF0 | code >> 18), put(0x80 | (code >> 12 & 63)), put(0x80 | (code >> 6 & 63)), put(0x80 | (code & 63));
        }
        if (at >= text.size())
            return fail("A string has no closing quote");
        ++at;
        return true;
    }
    bool numeric(Value& out) {
        const auto rest = text.substr(at);
        const auto length = std::min(rest.find_first_not_of("+-.0123456789eE"), rest.size());
        const auto part = rest.substr(0, length);
        const auto whole = [&]<class N>(N& value) {
            const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
            return !part.empty() && error == std::errc() && end == part.data() + part.size();
        };
        std::int64_t integer = 0;
        std::uint64_t natural = 0;
        double real = 0;
        if (whole(integer))
            out.raw() = integer;
        else if (whole(natural))
            out.raw() = natural;
#ifdef __EMSCRIPTEN__
        else if (real = raysynapse_save_scan(part.data(), unsigned(part.size())); !std::isnan(real))
#else
        else if (whole(real))
#endif
            out.raw() = real;
        else
            return fail(part.empty() ? "A value is missing" : "This is not a number");
        at += length;
        return true;
    }
    bool value(Value& out, unsigned depth) {
        blank();
        if (depth > deepest)
            return fail("Lists and objects are nested too deeply");
        if (at >= text.size())
            return fail("The text ends too early");
        switch (text[at]) {
        case 'n':
            return word("null");
        case 't':
            out.raw() = true;
            return word("true");
        case 'f':
            out.raw() = false;
            return word("false");
        case '"': {
            std::string inner;
            const bool good = string(inner);
            out.raw() = std::move(inner);
            return good;
        }
        case '[': {
            ++at;
            Value::List all;
            if (!take(']'))
                do {
                    if (!value(all.emplace_back(), depth + 1))
                        return false;
                } while (take(','));
            else {
                out.raw() = std::move(all);
                return true;
            }
            out.raw() = std::move(all);
            return take(']') || fail("A comma or ] is missing");
        }
        case '{': {
            ++at;
            Value::Object all;
            if (!take('}')) {
                do {
                    blank();
                    std::string name;
                    if (at >= text.size() || text[at] != '"')
                        return fail("A name in quotes is missing");
                    if (!string(name))
                        return false;
                    if (!take(':'))
                        return fail("A colon is missing");
                    Value member;
                    if (!value(member, depth + 1))
                        return false;
                    all.names.push_back(std::move(name));
                    all.values.push_back(std::move(member));
                } while (take(','));
                if (!take('}'))
                    return fail("A comma or } is missing");
            }
            out.raw() = std::move(all);
            return true;
        }
        default:
            return numeric(out);
        }
    }
};
} // namespace

std::string json(const Value& value, unsigned spaces) {
    std::string out;
    Print{out, std::min(spaces, 16u)}(value);
    return out;
}
std::optional<Value> fromJson(std::string_view text, std::string* problem) {
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    Parse parse{text};
    Value out;
    if (parse.value(out, 0)) {
        parse.blank();
        if (parse.at == text.size())
            return out;
        parse.fail("There is more text after the end");
    }
    if (problem) {
        const auto before = text.substr(0, std::min(parse.at, text.size()));
        *problem = "Line " + std::to_string(1 + std::ranges::count(before, '\n')) + ": " + (parse.wrong ? parse.wrong : "Unknown mistake");
    }
    return std::nullopt;
}

// ---- Differences ----
namespace {
// Indexes the objects of a list by id. Empty when an id is missing or not unique.
std::optional<std::map<std::string, std::size_t>> byId(const Value& value, std::string_view id) {
    const auto* all = std::get_if<Value::List>(&value.raw());
    if (!all)
        return std::nullopt;
    std::map<std::string, std::size_t> out;
    for (std::size_t i = 0; i < all->size(); ++i) {
        const auto* own = (*all)[i].find(id);
        if (!own || !out.emplace(json(*own, 0), i).second)
            return std::nullopt;
    }
    return out;
}
const Value& member(const Value& value, std::string_view name) {
    static const Value none;
    const auto* found = value.find(name);
    return found ? *found : none;
}
std::span<const Value> listed(const Value& value) {
    const auto* all = std::get_if<Value::List>(&value.raw());
    return all ? std::span<const Value>(*all) : std::span<const Value>();
}
void note(Problems* problems, const std::string& path, const char* what) {
    if (problems && problems->size() < 100)
        problems->push_back((path.empty() ? "" : path + ": ") + what);
}
Value apply(Value from, const Value& change, const std::string& path, Problems* problems) {
    if (change.kind() == Value::Kind::nothing)
        return from;
    if (const auto* is = change.find("is"))
        return *is;
    const auto inside = [&](const std::string& step) { return path.empty() ? step : path + "." + step; };
    if (const auto* by = change.find("by")) {
        const auto name = by->get<std::string>();
        auto places = byId(from, name);
        if (!places) {
            note(problems, path, "this is no longer a list of objects with ids, so its changes are lost");
            return from;
        }
        auto& all = from.list();
        std::vector<bool> gone(all.size());
        for (const auto& id : listed(member(change, "gone")))
            if (const auto at = places->find(json(id, 0)); at != places->end())
                gone[at->second] = true;
        for (const auto& one : listed(member(change, "in"))) {
            const auto pair = listed(one);
            if (pair.size() != 2)
                continue;
            const auto id = json(pair[0], 0);
            if (const auto at = places->find(id); at != places->end())
                all[at->second] = apply(std::move(all[at->second]), pair[1], path + "[" + id + "]", problems);
            else
                note(problems, path + "[" + id + "]", "this is no longer there, so its changes are lost");
        }
        Value::List out;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (!gone[i])
                out.push_back(std::move(all[i]));
        for (const auto& one : listed(member(change, "new")))
            if (places->contains(json(member(one, name), 0)))
                note(problems, path, "something new has an id that is taken, so it is left out");
            else
                out.push_back(one);
        if (const auto order = listed(member(change, "order")); !order.empty()) {
            std::map<std::string, std::size_t> rank;
            for (const auto& id : order)
                rank.emplace(json(id, 0), rank.size());
            std::ranges::stable_sort(out, {}, [&](const Value& one) {
                const auto at = rank.find(json(member(one, name), 0));
                return at == rank.end() ? rank.size() : at->second;
            });
        }
        return Value::of(std::move(out));
    }
    if (from.kind() != Value::Kind::object) {
        note(problems, path, "this is no longer an object, so its changes are lost");
        return from;
    }
    for (const auto& name : listed(member(change, "gone")))
        from.remove(name.get<std::string>());
    const auto& in = member(change, "in");
    for (const auto& name : in.names())
        if (auto* there = from.find(name))
            *there = apply(std::move(*there), *in.find(name), inside(name), problems);
        else
            note(problems, inside(name), "this is no longer there, so its changes are lost");
    const auto& set = member(change, "set");
    for (const auto& name : set.names())
        from[name] = *set.find(name);
    return from;
}
Value list(Value::List all) {
    return Value::of(std::move(all));
}
} // namespace

Value changes(const Value& from, const Value& to, std::string_view id) {
    Value out;
    if (from == to)
        return out;
    const auto* before = std::get_if<Value::Object>(&from.raw());
    const auto* after = std::get_if<Value::Object>(&to.raw());
    if (before && after && before->version == after->version) {
        Value::List gone;
        for (const auto& name : before->names)
            if (!to.find(name))
                gone.push_back(Value(name));
        if (!gone.empty())
            out["gone"] = list(std::move(gone));
        for (std::size_t i = 0; i < after->names.size(); ++i) {
            const auto& name = after->names[i];
            const auto* old = from.find(name);
            if (!old)
                out["set"][name] = after->values[i];
            else if (auto change = changes(*old, after->values[i], id))
                out["in"][name] = std::move(change);
        }
        return out; // Null when only the order differs.
    }
    const auto was = byId(from, id), is = byId(to, id);
    if (was && is && !was->empty() && !is->empty()) {
        out["by"] = std::string(id);
        Value::List gone, in, fresh, order;
        std::vector<std::string> expected;
        const auto old = listed(from), now = listed(to);
        for (const auto& one : old)
            if (const auto key = json(*one.find(id), 0); is->contains(key))
                expected.push_back(key);
            else
                gone.push_back(*one.find(id));
        std::vector<std::string> real;
        for (const auto& one : now) {
            const auto key = json(*one.find(id), 0);
            order.push_back(*one.find(id));
            real.push_back(key);
            if (const auto at = was->find(key); at == was->end()) {
                fresh.push_back(one);
                expected.push_back(key);
            } else if (auto change = changes(old[at->second], one, id))
                in.push_back(list({*one.find(id), std::move(change)}));
        }
        for (auto [name, all] : {std::pair("gone", &gone), std::pair("in", &in), std::pair("new", &fresh)})
            if (!all->empty())
                out[name] = list(std::move(*all));
        if (real != expected)
            out["order"] = list(std::move(order));
        return out;
    }
    out["is"] = to;
    return out;
}
Value changed(Value from, const Value& changes, Problems* problems) {
    return apply(std::move(from), changes, "", problems);
}

// ---- XXH64, from its public specification ----
std::uint64_t fingerprint(std::span<const std::byte> bytes) {
    constexpr std::uint64_t p1 = 0x9E3779B185EBCA87, p2 = 0xC2B2AE3D27D4EB4F, p3 = 0x165667B19E3779F9, p4 = 0x85EBCA77C2B2AE63,
                            p5 = 0x27D4EB2F165667C5;
    const auto round = [&](std::uint64_t sum, std::uint64_t lane) { return std::rotl(sum + lane * p2, 31) * p1; };
    const auto word = [&](std::size_t i) { return detail::load<std::uint64_t>(bytes.data() + i); };
    std::size_t i = 0;
    std::uint64_t hash = p5;
    if (bytes.size() >= 32) {
        std::uint64_t a = p1 + p2, b = p2, c = 0, d = 0 - p1;
        for (; i + 32 <= bytes.size(); i += 32)
            a = round(a, word(i)), b = round(b, word(i + 8)), c = round(c, word(i + 16)), d = round(d, word(i + 24));
        hash = std::rotl(a, 1) + std::rotl(b, 7) + std::rotl(c, 12) + std::rotl(d, 18);
        for (const auto lane : {a, b, c, d})
            hash = (hash ^ round(0, lane)) * p1 + p4;
    }
    hash += bytes.size();
    for (; i + 8 <= bytes.size(); i += 8)
        hash = std::rotl(hash ^ round(0, word(i)), 27) * p1 + p4;
    if (i + 4 <= bytes.size()) {
        hash = std::rotl(hash ^ detail::load<std::uint32_t>(bytes.data() + i) * p1, 23) * p2 + p3;
        i += 4;
    }
    for (; i < bytes.size(); ++i)
        hash = std::rotl(hash ^ std::to_integer<std::uint64_t>(bytes[i]) * p5, 11) * p1;
    hash = (hash ^ hash >> 33) * p2;
    hash = (hash ^ hash >> 29) * p3;
    return hash ^ hash >> 32;
}
} // namespace raysynapse::save
