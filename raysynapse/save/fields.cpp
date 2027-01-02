// Binary format of Fields. A pack consists of a byte 1, the length of the value, the value, and a table of the names it
// uses. A value is a type byte followed by its content. Strings, number arrays, lists and objects are prefixed with
// their length, so that a reader can skip unknown values.
#include "fields.hpp"
#include "pack.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <unordered_map>

namespace raysynapse::save {
namespace {
enum class Tag : std::uint8_t { nothing, no, yes, integer, natural, f32, f64, text, numbers, list, object };
constexpr std::size_t deepest = 200, most = 100; // Maximum nesting depth, which bounds the recursion, and maximum number of reported problems.
constexpr std::byte format{1};

struct Source {
    std::span<const std::byte> value;
    std::vector<std::string_view> names;
    Bytes own; // Data produced by a migration.
};
struct Frame {
    const Source* source = nullptr;
    const std::byte *begin = nullptr, *next = nullptr, *end = nullptr;
    unsigned version = 0;
    std::size_t asked = 0;             // Start of its range in State::asked.
    const Source* outside = nullptr;   // The parent source, restored at the end.
    const std::byte *resume = nullptr, *limit = nullptr;
};
struct Step {
    const char* name = nullptr; // Null for an element of a list.
    std::size_t index = 0;
};

bool number(const std::byte*& at, const std::byte* end, std::uint64_t& out) {
    out = 0;
    for (unsigned shift = 0; shift < 64 && at < end; shift += 7) {
        const auto byte = std::to_integer<std::uint64_t>(*at++);
        out |= (byte & 127) << shift;
        if (byte < 128)
            return shift < 63 || byte < 2;
    }
    return false;
}
std::int64_t folded(std::uint64_t n) { // Zigzag decoding: 0, 1, 2, 3 are 0, -1, 1, -2.
    return std::int64_t(n >> 1) ^ -std::int64_t(n & 1);
}
// Returns the end of the value at `at`, or null when it is invalid. `inside` also validates the contents of lists and
// objects.
const std::byte* past(const Source& source, const std::byte* at, const std::byte* end, bool inside, std::size_t depth = 0) {
    if (at >= end || depth > deepest)
        return nullptr;
    const auto tag = Tag(*at++);
    const auto step = [&](std::uint64_t bytes) { return bytes <= std::uint64_t(end - at) ? at + bytes : nullptr; };
    std::uint64_t n = 0;
    switch (tag) {
    case Tag::nothing:
    case Tag::no:
    case Tag::yes:
        return at;
    case Tag::integer:
    case Tag::natural:
        return number(at, end, n) ? at : nullptr;
    case Tag::f32:
        return step(4);
    case Tag::f64:
        return step(8);
    case Tag::text:
        return number(at, end, n) ? step(n) : nullptr;
    case Tag::numbers: {
        if (at >= end || *at > std::byte(Number::f64))
            return nullptr;
        const auto each = sizeOf(Number(*at++));
        return number(at, end, n) && n <= SIZE_MAX / 8 ? step(n * each) : nullptr;
    }
    case Tag::list:
    case Tag::object: {
        if (end - at < 4)
            return nullptr;
        const auto size = detail::load<std::uint32_t>(at);
        at += 4;
        const auto* stop = step(size);
        if (!stop || (tag == Tag::object && size < 2))
            return nullptr;
        if (!inside)
            return stop;
        std::uint64_t count = 0;
        if (tag == Tag::object)
            at += 2;
        else if (!number(at, stop, count))
            return nullptr;
        for (std::uint64_t i = 0; tag == Tag::object ? at < stop : i < count; ++i)
            if ((tag == Tag::object && (!number(at, stop, n) || n >= source.names.size())) || !(at = past(source, at, stop, true, depth + 1)))
                return nullptr;
        return at == stop ? at : nullptr;
    }
    }
    return nullptr;
}
const char* called(Tag tag) {
    switch (tag) {
    case Tag::nothing: return "nothing";
    case Tag::no:
    case Tag::yes: return "true or false";
    case Tag::integer:
    case Tag::natural:
    case Tag::f32:
    case Tag::f64: return "a number";
    case Tag::text: return "a text";
    case Tag::numbers: return "an array of numbers";
    case Tag::list: return "a list";
    case Tag::object: return "an object";
    }
    return "something else";
}
bool parse(std::span<const std::byte> bytes, Source& out) {
    if (bytes.size() < 6 || bytes[0] != format)
        return false;
    const auto size = detail::load<std::uint32_t>(bytes.data() + 1);
    if (size > bytes.size() - 5)
        return false;
    out.value = bytes.subspan(5, size);
    const auto *at = bytes.data() + 5 + size, *end = bytes.data() + bytes.size();
    std::uint64_t count = 0;
    if (!number(at, end, count) || count > std::uint64_t(end - at))
        return false;
    out.names.reserve(std::size_t(count));
    for (std::uint64_t i = 0, length = 0; i < count; ++i) {
        if (!number(at, end, length) || length > std::uint64_t(end - at))
            return false;
        out.names.emplace_back(reinterpret_cast<const char*>(at), std::size_t(length));
        at += length;
    }
    return at == end;
}
struct Known { // Target of a pointer.
    void* at = nullptr;
    const void* type = nullptr;
    std::shared_ptr<void> shared;
};
struct Pointer {
    void* slot;
    std::int64_t id;
    const void* type;
    void (*set)(void*, void*);
    const char* name;
};
} // namespace

struct Fields::State {
    // ---- Saving ----
    Bytes out;
    std::size_t used = 0, depth = 0;
    std::deque<std::string> names;
    std::unordered_map<std::string_view, std::uint32_t> places;
    struct Recent {
        const char* name = nullptr;
        std::uint32_t place = 0;
    };
    std::array<Recent, 64> recent{};
    std::vector<std::size_t> objects; // Start offsets of the open objects.
    std::map<std::pair<const void*, const void*>, std::pair<std::int64_t, bool>> ids; // ID of each object, and whether it is part of the pack.
    const char* failed = nullptr;

    std::byte* more(std::size_t bytes) {
        if (out.size() - used < bytes)
            out.resize(std::max(used + bytes, out.size() * 2));
        used += bytes;
        return out.data() + used - bytes;
    }
    void byte(std::uint8_t value) { *more(1) = std::byte(value); }
    void number(std::uint64_t value) {
        for (; value > 127; value >>= 7)
            byte(std::uint8_t(value | 128));
        byte(std::uint8_t(value));
    }
    template <class T> void plain(T value) { std::memcpy(more(sizeof(T)), &value, sizeof(T)); }
    void bytes(const void* from, std::size_t size) {
        if (size)
            std::memcpy(more(size), from, size);
    }

    // ---- Loading ----
    std::deque<Source> sources;
    const Source* source = nullptr;
    const std::byte *at = nullptr, *end = nullptr;
    bool broken = false, row = false; // `row`: the current numbers are read from a list.
    std::vector<Frame> frames;
    std::vector<const std::byte*> asked;
    std::vector<Step> path;
    std::uint64_t memory = 0;
    std::unordered_map<std::int64_t, Known> known;
    std::vector<Pointer> pointers;
    std::vector<std::pair<void*, std::function<void(void*)>>> hooks;

    Problems problems;

    Tag tag() {
        if (at >= end)
            broken = true;
        return broken ? Tag::nothing : Tag(*at);
    }
    bool skip() {
        const auto* next = broken ? nullptr : past(*source, at, end, false);
        broken = !next;
        if (next)
            at = next;
        return next != nullptr;
    }
    bool length(std::uint64_t& to) {
        if (!broken && !raysynapse::save::number(at, end, to))
            broken = true;
        return !broken;
    }
    std::string place() const {
        std::string text;
        for (const auto& step : path)
            if (step.name)
                text += (text.empty() ? "" : ".") + std::string(step.name);
            else
                text += "[" + std::to_string(step.index) + "]";
        return text;
    }
    void push(bool object) {
        const auto size = detail::load<std::uint32_t>(at + 1);
        Frame frame{.source = source, .asked = asked.size(), .outside = source, .limit = end};
        frame.begin = frame.next = at + 5 + (object ? 2 : 0);
        frame.end = frame.resume = at + 5 + size;
        if (object)
            frame.version = detail::load<std::uint16_t>(at + 5);
        frames.push_back(frame);
        at = frame.begin, end = frame.end;
        if (frames.size() > deepest)
            broken = true;
    }
    void pop() {
        const auto& frame = frames.back();
        asked.resize(frame.asked);
        source = frame.outside, at = frame.resume, end = frame.limit;
        frames.pop_back();
    }
    bool decode(Value& value) {
        const auto kind = tag();
        if (broken || !past(*source, at, end, false))
            return broken = true, false;
        const auto text = [&](std::uint64_t size) {
            std::string taken(reinterpret_cast<const char*>(at), std::size_t(size));
            at += size;
            return taken;
        };
        std::uint64_t n = 0;
        switch (kind) {
        case Tag::nothing: value.raw() = std::monostate(); return ++at, true;
        case Tag::no: value.raw() = false; return ++at, true;
        case Tag::yes: value.raw() = true; return ++at, true;
        case Tag::integer: ++at, length(n), value.raw() = folded(n); break;
        case Tag::natural: ++at, length(n), value.raw() = n; break;
        case Tag::f32: value.raw() = detail::load<float>(at + 1), at += 5; break;
        case Tag::f64: value.raw() = detail::load<double>(at + 1), at += 9; break;
        case Tag::text: ++at, length(n), value.raw() = text(n); break;
        case Tag::numbers: {
            Value::Numbers all{.type = Number(at[1]), .bytes = {}};
            at += 2, length(n);
            const auto size = std::size_t(n) * sizeOf(all.type);
            all.bytes.assign(at, at + size);
            at += size;
            value.raw() = std::move(all);
            break;
        }
        case Tag::list: {
            Value::List all;
            push(false);
            for (length(n); n && !broken; --n)
                decode(all.emplace_back());
            pop();
            value.raw() = std::move(all);
            break;
        }
        case Tag::object: {
            Value::Object all;
            push(true);
            all.version = frames.back().version;
            while (at < end && !broken)
                if (length(n) && n < source->names.size()) {
                    all.names.emplace_back(source->names[std::size_t(n)]);
                    decode(all.values.emplace_back());
                } else
                    broken = true;
            pop();
            value.raw() = std::move(all);
            break;
        }
        }
        return !broken;
    }
};

Fields::Fields() : state(std::make_unique<State>()) {
    state->out.resize(256);
    state->used = 5;
}
Fields::Fields(std::span<const std::byte> bytes) : state(std::make_unique<State>()), reading(true) {
    auto& s = *state;
    s.source = &s.sources.emplace_back();
    s.broken = !parse(bytes, s.sources.back());
    s.at = s.source->value.data(), s.end = s.at + s.source->value.size();
    s.memory = (std::uint64_t(256) << 20) + 32 * std::uint64_t(bytes.size());
}
Fields::~Fields() = default;

void Fields::problem(std::string_view what) {
    if (state->problems.size() >= most)
        return;
    const auto place = state->place();
    state->problems.push_back((place.empty() ? "" : place + ": ") + std::string(what));
}

// ---- Saving ----
void Fields::key(const char* name) {
    auto& s = *state;
    auto& recent = s.recent[(reinterpret_cast<std::uintptr_t>(name) >> 2 ^ reinterpret_cast<std::uintptr_t>(name) >> 9) % 64];
    if (recent.name != name || s.names[recent.place] != name) { // The same address can hold another text in the meantime.
        auto at = s.places.find(name);
        if (at == s.places.end())
            at = s.places.emplace(s.names.emplace_back(name), std::uint32_t(s.places.size())).first;
        recent = {name, at->second};
    }
    s.number(recent.place);
}
void Fields::putNothing() {
    state->byte(std::uint8_t(Tag::nothing));
}
void Fields::putBool(bool value) {
    state->byte(std::uint8_t(value ? Tag::yes : Tag::no));
}
void Fields::putInteger(std::int64_t value) {
    state->byte(std::uint8_t(Tag::integer));
    state->number(std::uint64_t(value) << 1 ^ std::uint64_t(value >> 63));
}
void Fields::putNatural(std::uint64_t value) {
    if (value <= std::uint64_t(INT64_MAX))
        return putInteger(std::int64_t(value));
    state->byte(std::uint8_t(Tag::natural));
    state->number(value);
}
void Fields::putFloat(float value) {
    state->byte(std::uint8_t(Tag::f32));
    state->plain(value);
}
void Fields::putDouble(double value) {
    state->byte(std::uint8_t(Tag::f64));
    state->plain(value);
}
void Fields::putText(std::string_view text) {
    state->byte(std::uint8_t(Tag::text));
    state->number(text.size());
    state->bytes(text.data(), text.size());
}
void Fields::putNumbers(Number type, const void* from, std::size_t count) {
    state->byte(std::uint8_t(Tag::numbers));
    state->byte(std::uint8_t(type));
    state->number(count);
    state->bytes(from, count * sizeOf(type));
}
void Fields::putChoice(std::int64_t value, std::initializer_list<const char*> names) {
    if (value >= 0 && std::size_t(value) < names.size())
        putText(names.begin()[value]);
    else
        putInteger(value);
}
void Fields::putValue(const Value& value) {
    std::visit(
        [&]<class T>(const T& v) {
            if constexpr (std::is_same_v<T, std::monostate>)
                putNothing();
            else if constexpr (std::is_same_v<T, bool>)
                putBool(v);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                putInteger(v);
            else if constexpr (std::is_same_v<T, std::uint64_t>)
                putNatural(v);
            else if constexpr (std::is_same_v<T, float>)
                putFloat(v);
            else if constexpr (std::is_same_v<T, double>)
                putDouble(v);
            else if constexpr (std::is_same_v<T, std::string>)
                putText(v);
            else if constexpr (std::is_same_v<T, Value::Numbers>)
                putNumbers(v.type, v.bytes.data(), v.bytes.size() / sizeOf(v.type));
            else if constexpr (std::is_same_v<T, Value::List>) {
                const auto mark = open(false, v.size());
                for (const auto& one : v)
                    putValue(one);
                close(mark);
            } else {
                const auto mark = open(true);
                if (v.version)
                    version(v.version);
                for (std::size_t i = 0; i < v.names.size(); ++i)
                    key(v.names[i].c_str()), putValue(v.values[i]);
                close(mark);
            }
        },
        value.raw());
}
std::size_t Fields::open(bool object, std::size_t count) {
    auto& s = *state;
    if (++s.depth > deepest)
        s.failed = "This is more than 200 levels deep. Save it as a list with numbers in place of pointers";
    s.byte(std::uint8_t(object ? Tag::object : Tag::list));
    const auto mark = s.used;
    s.plain(std::uint32_t(0));
    if (object) {
        s.objects.push_back(mark + 4);
        s.plain(std::uint16_t(0));
    } else
        s.number(count);
    return mark;
}
void Fields::close(std::size_t mark) {
    auto& s = *state;
    const auto size = s.used - mark - 4;
    if (size > UINT32_MAX)
        s.failed = "This is larger than 4 GB. Divide it";
    const auto written = std::uint32_t(size);
    std::memcpy(s.out.data() + mark, &written, 4);
    if (!s.objects.empty() && s.objects.back() == mark + 4)
        s.objects.pop_back();
    --s.depth;
}
std::int64_t Fields::share(const void* object, const void* type, bool& fresh) {
    auto& entry = state->ids.try_emplace({object, type}, std::int64_t(state->ids.size()), false).first->second;
    fresh = !std::exchange(entry.second, true);
    return entry.first;
}
Bytes Fields::finish(Problems* problems) {
    auto& s = *state;
    for (const auto& [object, id] : s.ids)
        if (!id.second) {
            problem("f.refer points at an object that is not in this pack, or that does not call f.self. It loads as null");
            break;
        }
    const auto size = s.used - 5;
    if (size > UINT32_MAX)
        s.failed = "This is larger than 4 GB. Divide it";
    if (s.failed)
        problem(s.failed);
    report(problems);
    if (s.failed)
        return {};
    s.out[0] = format;
    const auto written = std::uint32_t(size);
    std::memcpy(s.out.data() + 1, &written, 4);
    s.number(s.names.size());
    for (const auto& name : s.names)
        s.number(name.size()), s.bytes(name.data(), name.size());
    s.out.resize(s.used);
    return std::move(s.out);
}

// ---- Loading ----
bool Fields::good() const {
    return !state->broken;
}
bool Fields::intact() {
    auto& s = *state;
    s.broken = s.broken || past(*s.source, s.at, s.end, true) != s.end;
    return good();
}
bool Fields::seek(const char* name) {
    auto& s = *state;
    if (s.broken || s.frames.empty())
        return false;
    auto& frame = s.frames.back();
    const std::string_view wanted = name;
    // Fields are usually read in the order in which they were written, so the search starts at the next one.
    const auto look = [&](const std::byte* at, const std::byte* end) {
        while (at < end) {
            std::uint64_t place = 0;
            if (!number(at, frame.end, place) || place >= frame.source->names.size())
                return s.broken = true, false;
            if (frame.source->names[std::size_t(place)] == wanted) {
                s.at = at, s.end = frame.end;
                return true;
            }
            if (!(at = past(*frame.source, at, frame.end, false)))
                return s.broken = true, false;
        }
        return false;
    };
    if (!look(frame.next, frame.end) && (s.broken || !look(frame.begin, frame.next)))
        return false;
    s.asked.push_back(s.at);
    s.path.push_back({name, 0});
    return true;
}
void Fields::done() {
    state->frames.back().next = state->at;
    state->path.pop_back();
}
bool Fields::nothing() {
    if (state->tag() != Tag::nothing || state->broken)
        return false;
    ++state->at;
    return true;
}
bool Fields::wrong(const char* expected) {
    const auto tag = state->tag();
    if (state->skip())
        problem("this should be " + std::string(expected) + " and is " + called(tag));
    return false;
}
bool Fields::misfit(const char* what) {
    problem(what);
    return false;
}
bool Fields::getBool(bool& value) {
    const auto tag = state->tag();
    if (tag != Tag::no && tag != Tag::yes) {
        detail::Scalar from;
        if (tag != Tag::integer)
            return wrong("true or false");
        return getScalar(from) && (value = from.i != 0, true);
    }
    ++state->at;
    value = tag == Tag::yes;
    return true;
}
bool Fields::getScalar(detail::Scalar& value) {
    auto& s = *state;
    const auto tag = s.tag();
    std::uint64_t n = 0;
    switch (tag) {
    case Tag::no:
    case Tag::yes:
        value.i = tag == Tag::yes;
        return ++s.at, true;
    case Tag::integer:
        ++s.at, s.length(n);
        value.i = folded(n);
        return !s.broken;
    case Tag::natural:
        ++s.at, s.length(n);
        value.kind = detail::Scalar::natural, value.n = n;
        return !s.broken;
    case Tag::f32:
    case Tag::f64: {
        const auto* from = s.at + 1;
        if (!s.skip())
            return false;
        value.kind = detail::Scalar::real;
        value.r = tag == Tag::f32 ? double(detail::load<float>(from)) : detail::load<double>(from);
        return true;
    }
    default:
        return s.broken ? false : wrong("a number");
    }
}
bool Fields::getText(std::string& text) {
    auto& s = *state;
    if (s.tag() != Tag::text)
        return s.broken ? false : wrong("a text");
    const auto* from = s.at + 1;
    std::uint64_t size = 0;
    if (!s.skip() || !number(from, s.at, size))
        return false;
    text.assign(reinterpret_cast<const char*>(from), std::size_t(size));
    return true;
}
bool Fields::getChoice(std::int64_t& value, std::initializer_list<const char*> names) {
    if (state->tag() != Tag::text) {
        detail::Scalar from;
        return getScalar(from) && (value = from.kind == detail::Scalar::real ? std::int64_t(0) : from.i, true);
    }
    std::string name;
    if (!getText(name))
        return false;
    const auto at = std::ranges::find(names, std::string_view(name), [](const char* one) { return std::string_view(one); });
    if (at == names.end())
        return misfit(("this version of the game has no \"" + name.substr(0, 64) + "\"").c_str());
    value = at - names.begin();
    return true;
}
bool Fields::getValue(Value& value) {
    return state->decode(value);
}
bool Fields::openNumbers(std::size_t& count, Number& type, const std::byte*& bytes) {
    auto& s = *state;
    const auto tag = s.tag();
    s.row = tag == Tag::list;
    if (s.row)
        return openList(count);
    if (s.broken || tag != Tag::numbers)
        return s.broken ? false : wrong("an array of numbers");
    const auto* from = s.at + 1;
    std::uint64_t n = 0;
    if (!s.skip())
        return false;
    type = Number(*from++);
    number(from, s.at, n);
    bytes = from, count = std::size_t(n);
    return true;
}
void Fields::closeNumbers() {
    if (std::exchange(state->row, false))
        closeList();
}
const std::byte* Fields::rawBytes(std::size_t& bytes, std::size_t each) {
    Number type{};
    const std::byte* from = nullptr;
    if (!openNumbers(bytes, type, from))
        return nullptr;
    closeNumbers();
    if (!from || type != Number::u8 || bytes % each) {
        problem("the struct has another size now, so these are lost");
        return nullptr;
    }
    return from;
}
bool Fields::openList(std::size_t& count) {
    auto& s = *state;
    if (s.tag() != Tag::list)
        return s.broken ? false : wrong("a list");
    if (!past(*s.source, s.at, s.end, false))
        return s.broken = true, false;
    s.push(false);
    std::uint64_t n = 0;
    // An element has at least one byte, which limits the count for damaged data.
    if (!s.length(n) || n > std::uint64_t(s.end - s.at))
        return s.broken = true, false;
    count = std::size_t(n);
    s.path.push_back({});
    return true;
}
void Fields::closeList() {
    state->path.pop_back();
    state->pop();
}
bool Fields::openObject() {
    auto& s = *state;
    if (s.tag() != Tag::object)
        return s.broken ? false : wrong("an object");
    if (!past(*s.source, s.at, s.end, false))
        return s.broken = true, false;
    s.push(true);
    return good();
}
void Fields::closeObject() {
    state->pop();
}
void Fields::item(std::size_t index) {
    state->path.back().index = index;
}
bool Fields::room(std::size_t count, std::size_t each) {
    const auto wanted = std::uint64_t(count) * each;
    if (wanted > state->memory)
        return state->broken = true, false;
    state->memory -= wanted;
    return good();
}
void Fields::copy(void* to, const std::byte* from, std::size_t bytes) {
    if (bytes)
        std::memcpy(to, from, bytes);
}
void Fields::convert(Number type, const std::byte* from, std::size_t index, detail::Scalar& to) {
    detail::eachNumber(type, [&]<class N>(N) {
        const auto value = detail::load<N>(from + index * sizeof(N));
        if constexpr (std::is_floating_point_v<N>)
            to.kind = detail::Scalar::real, to.r = double(value);
        else if constexpr (std::is_signed_v<N>)
            to.i = value;
        else
            to.kind = detail::Scalar::natural, to.n = value;
    });
}
unsigned Fields::version(unsigned now, const std::function<void(Value&, unsigned)>& migrate) {
    auto& s = *state;
    if (now > UINT16_MAX)
        throw std::logic_error("Versions of a type go up to 65535");
    if (!reading) {
        const auto written = std::uint16_t(now);
        if (!s.objects.empty())
            std::memcpy(s.out.data() + s.objects.back(), &written, 2);
        return now;
    }
    if (s.broken || s.frames.empty())
        return now;
    const auto was = s.frames.back().version;
    if (was > now)
        problem("a newer version of the game saved this");
    if (was >= now || !migrate)
        return was;
    // The object is converted to a Value, migrated and serialized again, and then read as current data.
    const auto frame = s.frames.back();
    Value::Object all;
    s.at = frame.begin, s.end = frame.end;
    while (s.at < s.end && !s.broken) {
        std::uint64_t place = 0;
        if (!s.length(place) || place >= s.source->names.size()) {
            s.broken = true;
            break;
        }
        all.names.emplace_back(s.source->names[std::size_t(place)]);
        s.decode(all.values.emplace_back());
    }
    if (s.broken)
        return was;
    all.version = now;
    auto old = Value::of(std::move(all));
    migrate(old, was);
    if (old.kind() != Value::Kind::object)
        throw std::logic_error("A migration must leave an object");
    Fields again;
    again.putValue(old);
    auto& source = s.sources.emplace_back();
    source.own = again.finish(nullptr);
    if (!parse(source.own, source))
        return s.broken = true, was;
    auto& current = s.frames.back();
    current.source = s.source = &source;
    current.begin = current.next = source.value.data() + 7;
    current.end = source.value.data() + source.value.size();
    s.at = current.begin, s.end = current.end;
    return was;
}
void Fields::rest(Value& unknown) {
    auto& s = *state;
    if (!reading) {
        if (const auto* all = std::get_if<Value::Object>(&unknown.raw()))
            for (std::size_t i = 0; i < all->names.size(); ++i)
                key(all->names[i].c_str()), putValue(all->values[i]);
        return;
    }
    if (s.broken || s.frames.empty())
        return;
    const auto frame = s.frames.back();
    Value::Object all;
    s.at = frame.begin, s.end = frame.end;
    while (s.at < s.end && !s.broken) {
        std::uint64_t place = 0;
        if (!s.length(place) || place >= s.source->names.size()) {
            s.broken = true;
            break;
        }
        const auto name = s.source->names[std::size_t(place)];
        if (name == "#self" || std::find(s.asked.begin() + std::ptrdiff_t(frame.asked), s.asked.end(), s.at) != s.asked.end()) {
            s.skip();
            continue;
        }
        all.names.emplace_back(name);
        s.decode(all.values.emplace_back());
    }
    unknown = all.names.empty() ? Value() : Value::of(std::move(all));
}

// ---- Pointers ----
void Fields::declare(void* me, const void* type) {
    if (!reading) {
        auto& entry = state->ids.try_emplace({me, type}, std::int64_t(state->ids.size()), false).first->second;
        entry.second = true;
        key("#self"), putInteger(entry.first);
        return;
    }
    if (!seek("#self"))
        return;
    detail::Scalar id;
    if (getScalar(id))
        state->known.insert_or_assign(id.i, Known{me, type, {}});
    done();
}
void Fields::point(const char* name, void* target, void* slot, const void* type, void (*set)(void*, void*)) {
    if (!reading) {
        key(name);
        if (target)
            putInteger(state->ids.try_emplace({target, type}, std::int64_t(state->ids.size()), false).first->second.first);
        else
            putNothing();
        return;
    }
    if (!seek(name))
        return;
    detail::Scalar id;
    set(slot, nullptr);
    if (!nothing() && getScalar(id))
        state->pointers.push_back({slot, id.i, type, set, name});
    done();
}
std::shared_ptr<void>* Fields::shared(std::int64_t id, const void* type) {
    auto& entry = state->known.try_emplace(id, Known{nullptr, type, {}}).first->second;
    if (entry.type == type)
        return &entry.shared;
    problem("this points at an object of another type");
    return nullptr;
}
void Fields::later(void* object, std::function<void(void*)> call) {
    state->hooks.emplace_back(object, std::move(call));
}
void Fields::settle(void* from, std::size_t size, void* to, Problems* problems) {
    auto& s = *state;
    // Pointers into the object itself are relocated. Heap addresses did not change.
    const auto moved = [&](void* p) -> void* {
        const auto place = reinterpret_cast<std::uintptr_t>(p), begin = reinterpret_cast<std::uintptr_t>(from);
        return from && place >= begin && place - begin < size ? static_cast<std::byte*>(to) + (place - begin) : p;
    };
    s.path.clear();
    for (const auto& pointer : s.pointers) {
        const auto at = s.known.find(pointer.id);
        if (at != s.known.end() && at->second.type == pointer.type && at->second.at)
            pointer.set(moved(pointer.slot), moved(at->second.at));
        else
            problem(std::string(pointer.name) + ": the object that it points at is not in the save");
    }
    for (const auto& [object, call] : s.hooks)
        call(moved(object));
    report(problems);
}
void Fields::report(Problems* problems) {
    if (reading && state->broken && state->problems.size() < most)
        state->problems.push_back("The data is damaged or is not a saved value");
    if (problems)
        problems->insert(problems->end(), std::make_move_iterator(state->problems.begin()), std::make_move_iterator(state->problems.end()));
    state->problems.clear();
}
} // namespace raysynapse::save
