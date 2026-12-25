#pragma once
// What the actions of a player share with their steps. For the files of this module only.
#include "input.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace engine::input {
namespace detail {
// The shortest text that reads back as the same number.
std::string shortest(double value);
std::string shortest(float value);

struct Table {
    std::vector<Action> actions, defaults; // As they are now, and as the game made them.
    std::vector<std::uint16_t> byId;       // Index into actions, or none.
    Settings settings, defaultSettings;
    std::vector<std::string> foreign;      // Lines of saved controls that this version of the game does not know.
    std::vector<std::pair<Id, std::string>> problems; // Of questions that make no sense, once for each action.
    static constexpr std::uint16_t none = 0xFFFF;

    void report(Id action, std::string text) {
        if (problems.size() >= 64 || std::ranges::contains(problems, action, &std::pair<Id, std::string>::first))
            return;
        std::fputs(("Input: " + text + "\n").c_str(), stderr); // printf would be 8 kB of a page.
        problems.emplace_back(action, std::move(text));
    }
};
// The sets that are on. It never changes. Another one takes its place.
struct Sets {
    struct On {
        Id set;
        bool only;
    };
    std::vector<On> on;                          // The last one is asked first.
    std::vector<std::vector<std::uint8_t>> open; // Which parts of each binding no higher set takes away.

    Sets(const std::vector<Action>& actions, std::vector<On> list) : on(std::move(list)) {
        for (const auto& action : actions) {
            auto& bindings = open.emplace_back();
            const int at = level(action.set);
            for (const auto& binding : action.bindings) {
                std::uint8_t bits = 0;
                for (unsigned p = 0; p < binding.size(); ++p)
                    if (at >= 0 && !taken(actions, at, binding.parts[p]))
                        bits |= std::uint8_t(1u << p);
                bindings.push_back(bits);
            }
        }
    }
    [[nodiscard]] int level(Id set) const {
        for (std::size_t i = on.size(); i--;)
            if (on[i].set == set)
                return int(i);
        return -1;
    }

  private:
    // By a set above. A chord takes its last key only while the others are held, which press() looks after.
    [[nodiscard]] bool taken(const std::vector<Action>& actions, int below, Control control) const {
        for (auto i = std::size_t(below + 1); i < on.size(); ++i) {
            if (on[i].only)
                return true;
            for (const auto& action : actions)
                if (action.set == on[i].set)
                    for (const auto& binding : action.bindings)
                        for (unsigned p = 0; p < binding.size() && !binding.held(); ++p)
                            if (binding.parts[p] == control)
                                return true;
        }
        return false;
    }
};

inline bool fits(Type type, const Binding& binding) {
    const auto kind = shape(binding.parts[0]);
    const bool press = presses(binding.parts[0]);
    if (binding.form == Binding::Form::pair)
        return type == Type::axis;
    if (binding.form == Binding::Form::cross)
        return type == Type::stick || type == Type::look;
    switch (type) {
    case Type::button: return press;
    case Type::axis: return press || kind == Shape::axis || binding.parts[0] == Control(Mouse::wheel);
    case Type::stick: return kind == Shape::stick;
    case Type::look: return kind == Shape::stick || (kind == Shape::amount && binding.parts[0] != Control(Mouse::wheel));
    }
    return false;
}
inline constexpr std::string_view typeNames[]{"a button", "an axis", "a stick", "a look"};

// Why an action cannot use a control, or nothing.
inline std::string misfit(const Action& action, const Binding& binding) {
    const auto wrong = [&](const std::string& why) { return "The action \"" + action.name + "\" cannot use " + name(binding) + ": " + why; };
    for (unsigned p = 0; p < binding.size(); ++p) {
        if (!binding.parts[p])
            return wrong("a part of it is empty");
        if (binding.size() > 1 && !presses(binding.parts[p]))
            return wrong(name(binding.parts[p]) + " is not a button");
    }
    for (const auto held : binding.with)
        if (held && !presses(held))
            return wrong(name(held) + " cannot be held");
    return fits(action.type, binding) ? "" : wrong("it does not work as " + std::string(typeNames[std::size_t(action.type)]));
}
[[nodiscard]] constexpr Source sourceOf(Control control) {
    return control.kind == Kind::pad ? Source::pad : control.kind == Kind::touch ? Source::touch
           : control.kind == Kind::joystick ? Source::joystick : Source::keyboard;
}
inline bool saves(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.';
}
} // namespace detail
} // namespace engine::input
