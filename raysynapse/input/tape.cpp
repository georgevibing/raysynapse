// Recording and playback of events as text.
#include "backend.hpp"
#include "table.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <span>
#include <utility>

#ifdef __EMSCRIPTEN__
#include <emscripten/em_js.h>
// std::to_chars would add 100 kB of tables, so the browser does the conversion. The shortest text of a float has fewer
// digits than that of the double in JavaScript.
EM_JS_DEPS(raysynapse_input_number, "$stringToUTF8");
EM_JS(void, raysynapse_input_number, (double value, int single, char* out), {
  let text = String(value);
  for (let digits = 6; single && digits < 10; ++digits) {
    const short = Number(value.toPrecision(digits));
    if (Math.fround(short) === value) text = String(short), single = 0;
  }
  stringToUTF8(text, out, 32);
});
#endif

namespace raysynapse::input {
namespace detail {
#ifdef __EMSCRIPTEN__
std::string shortest(double value) {
    std::array<char, 32> room{};
    raysynapse_input_number(value, 0, room.data());
    return room.data();
}
std::string shortest(float value) {
    std::array<char, 32> room{};
    raysynapse_input_number(double(value), 1, room.data());
    return room.data();
}
#else
template <class T> std::string write(T value) {
    std::array<char, 32> room{};
    return {room.data(), std::to_chars(room.data(), room.data() + room.size(), value).ptr};
}
std::string shortest(double value) { return write(value); }
std::string shortest(float value) { return write(value); }
#endif
} // namespace detail

struct Devices::Tape {
    struct Entry {
        Event event;     // The time is relative to the start, and the device has its number in the recording.
        DeviceInfo info; // Set for a connected device.
        double due = 0;  // Time of the frame that received the event.
    };
    double start = 0;
    std::string text;           // The text of a recording in progress.
    std::size_t limit = 0;      // Its maximum size in bytes.
    std::vector<Entry> entries; // The events of a recording that is playing.
    std::size_t next = 0;
    double end = 0;
    std::vector<std::pair<std::uint32_t, Device>> devices; // Maps the device numbers of the recording to current devices.
};

namespace {
constexpr std::string_view header = "input 1\n";
constexpr double same = 1e-9; // Tolerance for sums of time steps, s.

void add(std::string& out, double value, char after) { (out += detail::shortest(value)) += after; }
void add(std::string& out, float value, char after) { (out += detail::shortest(value)) += after; }
void add(std::string& out, unsigned value, char after) { (out += std::to_string(value)) += after; }
void addDevice(std::string& out, double at, std::uint32_t number, const DeviceInfo& info) {
    add(out, at, ' ');
    out += "on ";
    add(out, number, ' ');
    add(out, unsigned(info.kind), ' ');
    add(out, unsigned(info.family), ' ');
    for (const char c : info.name)
        out += c == '\n' || c == '\r' ? ' ' : c;
    out += '\n';
}
std::string_view word(std::string_view& line) {
    const auto end = std::min(line.find(' '), line.size());
    const auto out = line.substr(0, end);
    line.remove_prefix(std::min(end + 1, line.size()));
    return out;
}
template <class T> bool read(std::string_view text, T& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size();
}
} // namespace

Devices::~Devices() = default;

namespace {
std::optional<Device> whoPressed(std::span<const Event> events) {
    for (const auto& event : events)
        if (event.type == Event::Type::control && presses(event.control) && event.value.x >= .5f)
            return event.device;
    return {};
}
} // namespace

std::optional<Device> Devices::pressed() const { return whoPressed(current); }
void Devices::record(bool on, std::size_t limit) {
    if (!on) {
        recorded = recording();
        tape = nullptr;
        return;
    }
    recorded.clear();
    full = false;
    tape = std::make_shared<Tape>();
    tape->limit = limit;
    tape->start = time;
    tape->text = header;
    for (const auto& info : infos)
        if (info.id.slot > 2)
            addDevice(tape->text, 0, info.id.slot, info);
}
std::string Devices::recording() const {
    if (!tape)
        return recorded;
    auto out = tape->text;
    add(out, time - tape->start, ' ');
    return out + "end\n";
}
bool Devices::play(std::string_view recording) {
    if (!recording.starts_with(header))
        return false;
    auto next = std::make_shared<Tape>();
    double last = 0;
    bool ended = false;
    std::size_t framed = 0;
    for (recording.remove_prefix(header.size()); !recording.empty();) {
        const auto end = std::min(recording.find('\n'), recording.size());
        auto line = recording.substr(0, end);
        recording.remove_prefix(std::min(end + 1, recording.size()));
        Tape::Entry entry;
        auto& event = entry.event;
        if (ended || !read(word(line), event.time) || !std::isfinite(event.time) || event.time < 0)
            return false;
        const auto what = word(line);
        if (what == "frame" || what == "end") {
            for (auto i = next->entries.size(); i-- > framed;)
                next->entries[i].due = event.time;
            framed = next->entries.size();
            if (what == "end")
                last = event.time, ended = true;
            continue;
        }
        unsigned kind = 0, family = 0;
        if (what == "away")
            event.type = Event::Type::focusLost;
        else if (what == "on") {
            event.type = Event::Type::connected;
            if (!read(word(line), event.device.slot) || !read(word(line), kind) || !read(word(line), family) ||
                kind > unsigned(DeviceKind::joystick) || family > unsigned(Family::steam) || event.device.slot < 3)
                return false;
            entry.info = {.kind = DeviceKind(kind), .family = Family(family), .name = std::string(line)};
        } else if (what == "off") {
            event.type = Event::Type::lost;
            if (!read(word(line), event.device.slot))
                return false;
        } else {
            const auto control = controlFromName(word(line));
            if (!read(what, event.device.slot) || !control || !read(word(line), event.value.x) || !read(word(line), event.value.y) ||
                !std::isfinite(event.value.x) || !std::isfinite(event.value.y))
                return false;
            event.control = *control;
        }
        next->entries.push_back(std::move(entry));
    }
    if (!ended)
        return false;
    stop();
    next->start = time, next->end = last;
    for (const auto& info : std::span(infos).first(3))
        next->devices.emplace_back(info.id.slot, info.id);
    played = std::move(next);
    incoming.push_back({.type = Event::Type::focusLost, .time = time}); // Releases the controls that are held now.
    return true;
}

void Devices::stop() {
    if (!played)
        return;
    for (const auto& [number, device] : played->devices)
        if (number > 2) {
            std::erase_if(infos, [&](const DeviceInfo& one) { return one.id == device; });
            incoming.push_back({.type = Event::Type::lost, .time = time, .device = device});
        }
    incoming.push_back({.type = Event::Type::focusLost, .time = time});
    played.reset();
    interrupting.reset();
}

// Called once per frame. During playback it replaces the events of the real devices. During a recording it appends the
// events.
void Devices::exchangeTape() {
    if (played) {
        interrupting = whoPressed(current);
        // Only the focusLost event of play() is older than the first entry.
        std::erase_if(current, [&](const Event& event) {
            return event.type == Event::Type::control || (event.type == Event::Type::focusLost && event.time > played->start);
        });
        for (; played->next < played->entries.size(); ++played->next) {
            auto [event, info, due] = played->entries[played->next];
            if (played->start + due > time + same)
                break;
            event.time = std::min(event.time + played->start, time);
            const auto known = std::ranges::find(played->devices, event.device.slot, &std::pair<std::uint32_t, Device>::first);
            if (event.type == Event::Type::connected) {
                info.id = {slots++, 1};
                infos.push_back(info);
                played->devices.emplace_back(event.device.slot, info.id);
                event.device = info.id;
            } else if (event.type != Event::Type::focusLost) {
                if (known == played->devices.end())
                    continue;
                event.device = known->second;
                if (event.type == Event::Type::lost) {
                    std::erase_if(infos, [&](const DeviceInfo& one) { return one.id == event.device; });
                    played->devices.erase(known);
                }
            }
            current.push_back(event);
        }
        if (played->next == played->entries.size() && time > played->start + played->end + same) {
            for (const auto& [number, device] : played->devices)
                if (number > 2) {
                    std::erase_if(infos, [&](const DeviceInfo& one) { return one.id == device; });
                    current.push_back({.type = Event::Type::lost, .time = time, .device = device});
                }
            current.push_back({.type = Event::Type::focusLost, .time = time});
            played.reset();
            interrupting.reset();
        }
    }
    if (!tape)
        return;
    auto& out = tape->text;
    const auto before = out.size();
    for (const auto& event : current) {
        const double at = std::max(event.time - tape->start, 0.);
        const auto number = event.device.slot;
        if (event.type == Event::Type::control) {
            if (event.control.kind == Kind::key && !needed[event.control.code])
                continue;
            add(out, at, ' '), add(out, number, ' ');
            out += name(event.control) + ' ';
            add(out, event.value.x, ' '), add(out, event.value.y, '\n');
        } else if (event.type == Event::Type::connected) {
            if (const auto* info = find(event.device))
                addDevice(out, at, number, *info);
        } else {
            add(out, at, ' ');
            if (event.type == Event::Type::lost)
                out += "off ", add(out, number, '\n');
            else
                out += "away\n";
        }
    }
    if (out.size() != before)
        add(out, time - tape->start, ' '), out += "frame\n";
    if (out.size() > tape->limit)
        record(false), full = true;
}
} // namespace raysynapse::input
