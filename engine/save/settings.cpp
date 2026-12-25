// The settings of a player as one JSON text: a file on Windows, the storage of the site in a browser.
#include "settings.hpp"
#include "storage.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <map>
#include <stdexcept>

namespace engine::save {
struct Settings::State {
    detail::Place place;
    std::map<std::string, Value, std::less<>> all;
    std::map<std::string, bool, std::less<>> fresh; // Changed since the last write. False when it was removed.
    std::map<std::string, bool, std::less<>> late;  // The system refused these. They go along with the next change.
    std::chrono::steady_clock::time_point last{};
    bool told = false;
    Problems problems;
#ifndef __EMSCRIPTEN__
    std::future<bool> writing;
#endif

    static bool parse(const std::string& text, std::map<std::string, Value, std::less<>>& to, std::string* problem) {
        const auto value = fromJson(text, problem);
        if (!value || value->kind() != Value::Kind::object)
            return false;
        to.clear();
        for (const auto& name : value->names())
            to.insert_or_assign(name, *value->find(name));
        return true;
    }
    static std::string print(const std::map<std::string, Value, std::less<>>& all) {
        Value out = Value::of(Value::Object());
        for (const auto& [name, value] : all)
            out[name] = value;
        return save::json(out) + "\n";
    }
    // Another tab or another copy of the game may have written in the meantime. Only what changed here goes on top.
    static bool merge(const detail::Place& place, const std::map<std::string, bool, std::less<>>& fresh, std::map<std::string, Value, std::less<>> all) {
        if (place.memory)
            return true;
        if (std::map<std::string, Value, std::less<>> now; parse(detail::readText(place, false), now, nullptr)) {
            for (const auto& [name, there] : fresh)
                if (there)
                    now.insert_or_assign(name, std::move(all[name]));
                else
                    now.erase(name);
            all = std::move(now);
        }
        return detail::writeText(place, print(all));
    }
    std::map<std::string, bool, std::less<>> take() {
        fresh.merge(std::exchange(late, {}));
        late = fresh;
        return std::exchange(fresh, {});
    }
    bool settle() { // The one that is on its way.
#ifndef __EMSCRIPTEN__
        if (writing.valid())
            return written(writing.get());
#endif
        return true;
    }
    bool written(bool good) {
        if (good)
            return late.clear(), true;
        if (!std::exchange(told, true)) {
            problems.emplace_back("The settings could not be written. The disk is full, or the browser stores nothing");
            std::fprintf(stderr, "Save: %s\n", problems.back().c_str());
        }
        return false;
    }
    void touch(std::string_view name, bool there) {
        fresh.insert_or_assign(std::string(name), there);
        last = std::chrono::steady_clock::now();
    }
};

Settings::Settings(Options options) : state(std::make_unique<State>()) {
    if (options.game.empty())
        throw std::invalid_argument("Settings::Options::game is empty. Settings are found by the name of the game");
    if (!detail::goodName(options.name))
        throw std::invalid_argument("Settings::Options::name is \"" + options.name + "\". Use up to 64 small letters, digits, - and _");
    auto& s = *state;
    s.place = {std::move(options.game), std::move(options.studio), std::move(options.name), std::move(options.folder), options.device, options.memory};
    if (options.memory)
        return;
    const auto text = detail::readText(s.place, false);
    std::string problem;
    if ((text.empty() || !State::parse(text, s.all, &problem)) && !State::parse(detail::readText(s.place, true), s.all, nullptr))
        s.all.clear();
    if (!text.empty() && !problem.empty())
        s.problems.push_back("The settings are damaged" + std::string(s.all.empty() ? ", so the game starts with its own. " : ", and the ones before were loaded. ") + problem);
}
Settings::~Settings() {
    write();
}
const Value* Settings::find(std::string_view name) const {
    const auto at = state->all.find(name);
    return at == state->all.end() ? nullptr : &at->second;
}
void Settings::put(std::string_view name, Value value) {
    if (const auto* now = find(name); now && *now == value)
        return;
    state->all.insert_or_assign(std::string(name), std::move(value));
    state->touch(name, true);
}
bool Settings::remove(std::string_view name) {
    const auto at = state->all.find(name);
    if (at == state->all.end())
        return false;
    state->all.erase(at);
    state->touch(name, false);
    return true;
}
void Settings::clear() {
    for (const auto& name : names())
        remove(name);
}
std::vector<std::string> Settings::names() const {
    std::vector<std::string> out;
    for (const auto& [name, value] : state->all)
        out.push_back(name);
    return out;
}
void Settings::update() {
    auto& s = *state;
#ifdef __EMSCRIPTEN__
    if (!s.fresh.empty()) // Quick there, and the page can be gone at any time.
        write();
#else
    using namespace std::chrono_literals;
    if (s.writing.valid() && s.writing.wait_for(0s) == std::future_status::ready)
        s.settle();
    // Not while a slider moves, and not on this thread: a disk can take longer than a frame.
    if (!s.fresh.empty() && !s.writing.valid() && std::chrono::steady_clock::now() - s.last > 500ms)
        s.writing = std::async(std::launch::async, &State::merge, s.place, s.take(), s.all);
#endif
}
bool Settings::write() {
    auto& s = *state;
    const bool before = s.settle();
    if (s.fresh.empty())
        return before;
    return s.written(State::merge(s.place, s.take(), s.all));
}
std::string Settings::json() const {
    return State::print(state->all);
}
bool Settings::json(std::string_view text) {
    std::map<std::string, Value, std::less<>> all;
    if (!State::parse(std::string(text), all, nullptr))
        return false;
    clear();
    for (auto& [name, value] : all)
        put(name, std::move(value));
    return true;
}
const Problems& Settings::problems() const {
    return state->problems;
}
} // namespace engine::save
