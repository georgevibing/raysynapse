// Rebinding of controls, and serialization of the changes.
#include "table.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace raysynapse::input {
namespace {
using detail::sourceOf;

// Index of the binding for a slot of a source, or the number of bindings.
std::size_t place(const Action& action, Source source, unsigned slot) {
    std::size_t i = 0;
    for (; i < action.bindings.size(); ++i)
        if (sourceOf(action.bindings[i].parts[0]) == source && !slot--)
            break;
    return i;
}
bool uses(const Action& action, Control control) {
    return std::ranges::any_of(action.bindings, [&](const Binding& b) { return std::ranges::find(b.parts, control) != b.parts.end(); });
}

// All settings with their names in saved controls and their valid ranges.
template <class S, class F> void each(S& s, F f) {
    for (auto* stick : {&s.leftStick, &s.rightStick}) {
        const std::string side = stick == &s.leftStick ? "leftStick." : "rightStick.";
        f(side + "inner", stick->inner, 0.f, .9f), f(side + "outer", stick->outer, 0.f, .9f), f(side + "curve", stick->curve, .1f, 10.f);
        f(side + "invertX", stick->invertX), f(side + "invertY", stick->invertY);
    }
    f("swapSticks", s.swapSticks);
    f("triggers.press", s.triggers.press, .01f, 1.f), f("triggers.release", s.triggers.release, 0.f, 1.f);
    f("mouseTurn", s.mouseTurn, 0.f, 1.f), f("touchTurn", s.touchTurn, 0.f, 1.f);
    f("stickTurn.x", s.stickTurn.x, 0.f, 100.f), f("stickTurn.y", s.stickTurn.y, 0.f, 100.f), f("lookCurve", s.lookCurve, .1f, 10.f);
    f("invertLookX", s.invertLookX), f("invertLookY", s.invertLookY);
    f("hold", s.hold, 0.f, 10.f), f("tap", s.tap, 0.f, 10.f), f("doubleTap", s.doubleTap, 0.f, 10.f);
    f("touchTap", s.touchTap, 0.f, 10.f), f("touchMove", s.touchMove, 0.f, 1000.f);
    f("repeatDelay", s.repeatDelay, 0.f, 10.f), f("repeatEvery", s.repeatEvery, .01f, 10.f);
    f("rumble", s.rumble, 0.f, 1.f);
}
std::string written(float value) { return detail::shortest(value); }
std::string written(bool value) { return value ? "on" : "off"; }

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    return first == text.npos ? "" : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}
// Returns the text before a separator and removes it from `text`.
std::string_view until(std::string_view& text, char mark) {
    const auto end = std::min(text.find(mark), text.size());
    const auto part = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return part;
}
constexpr std::string_view header = "controls ";
} // namespace

std::size_t Actions::index(Id action, const char* question) const {
    if (action.value < table->byId.size() && table->byId[action.value] != detail::Table::none)
        return table->byId[action.value];
    table->report(action, std::string(question) + "() got action " + std::to_string(action.value) + ", which is not in the list of actions");
    return table->actions.size();
}

// ---- Listening ----

void Actions::listen(Id action, Source source, unsigned slot, unsigned part, float seconds) {
    chosen.reset();
    waiting.reset();
    if (index(action, "listen") == table->actions.size())
        return;
    cancel({}); // Controls that are held now are cancelled and not captured.
    if (stepping)
        steps.cancel({});
    pending.clear();
    waiting = Wait{action, source, slot, part, time + std::max(seconds, .1f), {}, 0};
}
void Actions::stopListening() { waiting.reset(); }
float Actions::listening() const { return waiting ? std::max(float(waiting->until - time), 1e-3f) : 0; }
std::optional<Change> Actions::heard() { return std::exchange(chosen, std::nullopt); }

void Actions::hear(const Event& event) {
    if (!waiting) // The remaining events of the frame that captured the control.
        return;
    if (event.type == Event::Type::focusLost)
        return waiting.reset();
    if (event.type != Event::Type::control)
        return;
    const auto& action = table->actions[index(waiting->action, "listen")];
    auto to = event.control;
    if (table->settings.swapSticks && to.kind == Kind::pad && shape(to) == Shape::stick)
        to = to == Control(Pad::leftStick) ? Pad::rightStick : Pad::leftStick;
    // Escape cancels, unless it is the control that is being replaced.
    if (to == Control(Key::escape) && event.value.x > 0 && !uses(action, Key::escape) &&
        !uses(table->defaults[std::size_t(&action - table->actions.data())], Key::escape))
        return waiting.reset();
    // These keys are reserved by the system, or only their release is reported.
    for (const Control never : {Control(Key::leftMeta), Control(Key::rightMeta), Control(Key::printScreen), Control(Pad::guide)})
        if (to == never)
            return;
    if (to == Control(Mouse::wheel)) {
        waiting->wheel += event.value.y;
        if (std::abs(waiting->wheel) < .999f)
            return;
        if (action.type != Type::axis || place(action, waiting->source, waiting->slot) == action.bindings.size())
            to = waiting->wheel > 0 ? Mouse::wheelUp : Mouse::wheelDown;
    }
    if (sourceOf(to) != waiting->source)
        return;
    const auto kind = shape(to);
    if (kind == Shape::amount && to != Control(Mouse::wheel))
        return;
    if (kind == Shape::button && event.control != Control(Mouse::wheel) && !(event.value.x > 0))
        return;
    if (kind == Shape::trigger || kind == Shape::axis || kind == Shape::stick) {
        // The rest position of an axis can be at one end, so the change from the first value is used.
        auto known = std::ranges::find_if(waiting->rest, [&](const Analog& a) { return a.device == event.device && a.control == to; });
        if (known == waiting->rest.end())
            known = waiting->rest.insert(known, {event.device, to, kind == Shape::axis ? event.value : glm::vec2(0)});
        const auto from = known->value;
        if (std::hypot(event.value.x - from.x, event.value.y - from.y) < .6f)
            return;
    }
    Change change;
    change.action = waiting->action, change.to = to;
    if (const auto at = place(action, waiting->source, waiting->slot); at < action.bindings.size()) {
        change.before = change.after = action.bindings[at];
        const auto part = std::min(waiting->part, change.before.size() - 1);
        change.from = change.before.parts[part];
        change.after.parts[part] = to;
        // Swaps the keys when the new one is already another part of the same binding.
        for (unsigned p = 0; p < change.after.size(); ++p)
            if (p != part && change.after.parts[p] == to)
                change.after.parts[p] = change.from;
    } else
        change.after = to;
    if (!detail::misfit(action, change.after).empty())
        return; // Not suitable for this type of action. Continues to listen.
    for (const auto& other : table->actions)
        if (other.id != action.id && other.set == action.set && std::ranges::any_of(other.bindings, [&](const Binding& b) {
                return b.with == change.after.with && std::ranges::find(b.parts, to) != b.parts.end();
            }))
            change.others.push_back(other.id);
    waiting.reset();
    chosen = std::move(change);
}

// ---- Changing ----

// The indices of the bindings changed, so all held controls are released.
void Actions::rebuilt() {
    const auto next = std::make_shared<const detail::Sets>(table->actions, sets->on);
    pending.clear();
    for (State* state : {static_cast<State*>(this), &steps}) {
        if (state == &steps && !stepping)
            continue;
        for (auto& h : state->held) {
            for (const auto claim : h.claims)
                if (!table->actions[claim.action].toggle)
                    state->drop(state->actions[claim.action]);
            h.claims.clear();
        }
        state->sets = next;
    }
    for (const auto& action : table->actions)
        for (const auto& binding : action.bindings) {
            for (const auto part : binding.parts)
                devices.use(part);
            for (const auto modifier : binding.with)
                devices.use(modifier);
        }
}
bool Actions::bind(const Change& change, bool share) {
    const auto at = index(change.action, "bind");
    if (at == table->actions.size())
        return false;
    auto& action = table->actions[at];
    if (!change.after.parts[0] || !detail::misfit(action, change.after).empty())
        return false;
    if (change.before.parts[0]) {
        const auto old = std::ranges::find(action.bindings, change.before);
        if (old == action.bindings.end())
            return false;
        // Removes duplicates within the action.
        *old = {};
        std::erase(action.bindings, change.after);
        *std::ranges::find(action.bindings, Binding()) = change.after;
    } else if (std::ranges::find(action.bindings, change.after) == action.bindings.end())
        action.bindings.push_back(change.after);
    if (!share)
        for (auto& other : table->actions) {
            if (other.set != action.set || other.id == action.id)
                continue;
            for (std::size_t i = other.bindings.size(); i--;) {
                auto& binding = other.bindings[i];
                const auto part = std::ranges::find(binding.parts, change.to);
                if (part == binding.parts.end() || binding.with != change.after.with)
                    continue;
                auto freed = binding;
                freed.parts[std::size_t(part - binding.parts.begin())] = change.from;
                if (change.from && detail::misfit(other, freed).empty())
                    binding = freed;
                else if (!change.from && binding.size() == 1 &&
                         std::ranges::count_if(other.bindings, [&](const Binding& b) { return sourceOf(b.parts[0]) == sourceOf(change.to); }) > 1)
                    other.bindings.erase(other.bindings.begin() + std::ptrdiff_t(i));
                // Otherwise both keep the control, so that no action is left without a binding.
            }
        }
    rebuilt();
    return true;
}
void Actions::bind(Id action, std::vector<Binding> bindings) {
    const auto at = index(action, "bind");
    if (at == table->actions.size())
        return;
    for (const auto& binding : bindings)
        if (const auto problem = detail::misfit(table->actions[at], binding); !problem.empty())
            throw std::invalid_argument(problem);
    table->actions[at].bindings = std::move(bindings);
    rebuilt();
}
void Actions::reset(Id action) {
    if (const auto at = index(action, "reset"); at < table->actions.size()) {
        toggle(action, table->defaults[at].toggle);
        table->actions[at].bindings = table->defaults[at].bindings;
        rebuilt();
    }
}
void Actions::reset() {
    for (std::size_t i = 0; i < table->actions.size(); ++i) {
        if (table->actions[i].type == Type::button)
            toggle(table->actions[i].id, table->defaults[i].toggle);
        table->actions[i].bindings = table->defaults[i].bindings;
    }
    rebuilt();
}
std::vector<Id> Actions::without(Source source) const {
    std::vector<Id> out;
    for (const auto& action : table->actions)
        if (std::ranges::none_of(action.bindings, [&](const Binding& b) { return sourceOf(b.parts[0]) == source; }))
            out.push_back(action.id);
    return out;
}

// ---- Keeping ----

std::string Actions::save() const {
    std::string out = std::string(header) + "1\n";
    for (std::size_t i = 0; i < table->actions.size(); ++i) {
        const auto &now = table->actions[i], &was = table->defaults[i];
        if (now.bindings != was.bindings) {
            out += "bind " + now.name + ":";
            for (const auto& binding : now.bindings)
                out += (&binding == now.bindings.data() ? " " : ", ") + name(binding);
            out += "\n";
        }
        if (now.toggle != was.toggle)
            out += "toggle " + now.name + ": " + written(now.toggle) + "\n";
    }
    std::vector<std::pair<std::string, std::string>> was;
    each(table->defaultSettings, [&](const std::string& key, auto value, auto...) { was.emplace_back(key, written(value)); });
    std::size_t i = 0;
    each(table->settings, [&](const std::string& key, auto value, auto...) {
        if (const auto text = written(value); text != was[i++].second)
            out += "set " + key + ": " + text + "\n";
    });
    for (const auto& line : table->foreign)
        out += line + "\n";
    return out;
}
std::vector<std::string> Actions::load(std::string_view saved) {
    std::string_view rest = saved;
    unsigned version = 0;
    if (const auto first = trimmed(until(rest, '\n')); first.starts_with(header)) {
        const auto number = first.substr(header.size());
        if (std::from_chars(number.data(), number.data() + number.size(), version).ec != std::errc())
            version = 0;
    }
    if (!version || saved.size() > 64 * 1024)
        return {"The text is not a saved control set. The controls are unchanged"};
    auto list = table->defaults;
    auto settings = table->defaultSettings;
    std::vector<std::string> problems, foreign;
    while (!rest.empty()) {
        const auto line = trimmed(until(rest, '\n'));
        if (line.empty())
            continue;
        auto value = line;
        const auto key = trimmed(until(value, ':'));
        value = trimmed(value);
        const auto word = key.substr(0, key.find(' ')), what = trimmed(key.substr(word.size()));
        const auto on = value == "on" ? std::optional(true) : value == "off" ? std::optional(false) : std::nullopt;
        const auto bad = [&] { problems.push_back("\"" + std::string(line.substr(0, 80)) + "\" is not valid here. The default is kept"); };
        bool known = false;
        if (word == "bind" || word == "toggle") {
            const auto action = std::ranges::find(list, what, &Action::name);
            if (known = action != list.end(); known && word == "toggle")
                on && action->type == Type::button ? void(action->toggle = *on) : bad();
            else if (known) {
                std::vector<Binding> bindings;
                bool good = true;
                while (good && !value.empty()) {
                    const auto binding = bindingFromName(trimmed(until(value, ',')));
                    good = binding && bindings.size() < 16 && detail::misfit(*action, *binding).empty();
                    if (good)
                        bindings.push_back(*binding);
                }
                good ? void(action->bindings = std::move(bindings)) : bad();
            }
        } else if (word == "set")
            each(settings, [&](const std::string& setting, auto& field, auto... limits) {
                if (setting != what)
                    return;
                known = true;
                if constexpr (sizeof...(limits) == 0)
                    on ? void(field = *on) : bad();
                else {
                    float number = 0;
                    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
                    error == std::errc() && end == value.data() + value.size() && std::isfinite(number) ? void(field = std::clamp(number, limits...)) : bad();
                }
            });
        // Possibly from another version of the application. It is kept and saved again.
        if (!known && foreign.size() < 256)
            foreign.emplace_back(line.substr(0, 1024));
    }
    settings.triggers.release = std::min(settings.triggers.release, settings.triggers.press);
    for (const auto& action : list)
        if (action.type == Type::button)
            toggle(action.id, action.toggle);
    table->actions = std::move(list);
    table->foreign = std::move(foreign);
    this->settings(settings);
    rebuilt();
    return problems;
}
} // namespace raysynapse::input
