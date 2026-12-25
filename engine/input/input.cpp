#include "input.hpp"
#include "backend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace engine::input {
// ---- Devices ----

namespace {
double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

Devices::Devices() : zero(seconds()) {
    connect({.kind = DeviceKind::keyboard, .name = "Keyboard"});
    connect({.kind = DeviceKind::mouse, .name = "Mouse"});
    connect({.kind = DeviceKind::touch, .name = "Touch"});
    incoming.clear(); // Not news.
}
Devices::Devices(const Window& window) : Devices() {
    if (window.window || !window.canvas.empty())
        backend = detail::openBackend(*this, window);
}
Devices::~Devices() = default;
double Devices::clock() const {
    return virtualTime ? time : seconds() - zero;
}
void Devices::poll() {
    virtualTime = false;
    if (backend)
        backend->poll();
    time = std::max(time, clock());
    move();
}
void Devices::advance(double by) {
    virtualTime = true;
    time += std::isfinite(by) ? std::max(0., by) : 0.;
    zero = seconds() - time;
    move();
}
void Devices::move() {
    ++polls;
    // Devices report on their own threads, so their events can arrive a little out of order.
    std::ranges::stable_sort(incoming, {}, &Event::time);
    const auto later = std::ranges::upper_bound(incoming, time, {}, &Event::time);
    current.assign(incoming.begin(), later);
    incoming.erase(incoming.begin(), later);
    // The strongest of what shakes now. A motor is told when that changes and again before it would stop.
    for (auto& motor : motors) {
        std::erase_if(motor.effects, [&](const auto& effect) { return effect.second <= time; });
        Rumble sum{.seconds = .5f};
        for (const auto& [effect, until] : motor.effects) {
            sum.low = std::max(sum.low, effect.low);
            sum.high = std::max(sum.high, effect.high);
            sum.leftTrigger = std::max(sum.leftTrigger, effect.leftTrigger);
            sum.rightTrigger = std::max(sum.rightTrigger, effect.rightTrigger);
        }
        if (motor.effects.empty())
            sum.seconds = 0;
        if (backend && (sum != motor.sent || (sum.seconds > 0 && time - motor.at > .25)))
            backend->rumble(motor.device, sum), motor.at = time;
        motor.sent = sum;
    }
    std::erase_if(motors, [](const auto& motor) { return motor.effects.empty(); });
}
void Devices::rumble(Device device, Rumble effect) {
    const auto* info = find(device);
    if (!info || !info->rumble || !(effect.seconds > 0))
        return;
    for (float* part : {&effect.low, &effect.high, &effect.leftTrigger, &effect.rightTrigger})
        *part = *part > 0 ? std::min(*part, 1.f) : 0.f;
    auto motor = std::ranges::find(motors, device, &Motor::device);
    if (motor == motors.end())
        motors.emplace_back().device = device, motor = motors.end() - 1;
    if (motor->effects.size() < 32)
        motor->effects.emplace_back(effect, time + std::min(effect.seconds, 60.f));
}
void Devices::stopRumble() {
    for (auto& motor : motors)
        motor.effects.clear();
}
void Devices::capture(bool on) {
    wanted = on;
    if (backend)
        backend->capture(on);
}
std::string Devices::label(Key key) const {
    if (const auto found = std::ranges::find(labels, key, &std::pair<Key, std::string>::first); found != labels.end())
        return found->second;
    const auto* entry = info(key);
    return entry ? std::string(entry->label) : "";
}
void Devices::use(Control control) {
    if (backend)
        backend->use(control);
}
const DeviceInfo* Devices::find(Device device) const {
    const auto found = std::ranges::find(infos, device, &DeviceInfo::id);
    return device && found != infos.end() ? &*found : nullptr;
}
Device Devices::connect(DeviceInfo info) {
    info.id = {slots++, 1};
    infos.push_back(info);
    incoming.push_back({.type = Event::Type::connected, .time = clock(), .device = info.id});
    return info.id;
}
void Devices::disconnect(Device device) {
    const auto found = std::ranges::find(infos, device, &DeviceInfo::id);
    if (!device || found == infos.end() || found - infos.begin() < 3)
        return;
    infos.erase(found);
    std::erase_if(motors, [&](const Motor& motor) { return motor.device == device; });
    incoming.push_back({.type = Event::Type::lost, .time = clock(), .device = device});
}
void Devices::post(Device device, Control control, glm::vec2 value, std::optional<double> at) {
    if (!find(device) || !control || !std::isfinite(value.x) || !std::isfinite(value.y))
        return;
    incoming.push_back({.time = at.value_or(clock()), .device = device, .control = control, .value = value});
}
void Devices::focusLost() {
    stopRumble();
    contactList.clear();
    incoming.push_back({.type = Event::Type::focusLost, .time = clock()});
}

// ---- What the actions of a player share ----

namespace detail {
struct Table {
    std::vector<Action> actions;
    std::vector<std::uint16_t> byId; // Index into actions, or none.
    Settings settings;
    std::vector<std::pair<Id, std::string>> problems; // Of questions that make no sense, once for each action.
    static constexpr std::uint16_t none = 0xFFFF;

    void report(Id action, std::string text) {
        if (problems.size() >= 64 || std::ranges::contains(problems, action, &std::pair<Id, std::string>::first))
            return;
        std::fprintf(stderr, "Input: %s\n", text.c_str());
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

namespace {
bool fits(Type type, const Binding& binding) {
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
constexpr std::string_view typeNames[]{"a button", "an axis", "a stick", "a look"};

void check(const Action& action, const Binding& binding) {
    const auto wrong = [&](const std::string& why) {
        throw std::invalid_argument("The action \"" + action.name + "\" cannot use " + name(binding) + ": " + why);
    };
    for (unsigned p = 0; p < binding.size(); ++p) {
        if (!binding.parts[p])
            wrong("a part of it is empty");
        if (binding.size() > 1 && !presses(binding.parts[p]))
            wrong(name(binding.parts[p]) + " is not a button");
    }
    for (const auto held : binding.with)
        if (held && !presses(held))
            wrong(name(held) + " cannot be held");
    if (!fits(action.type, binding))
        wrong("it does not work as " + std::string(typeNames[std::size_t(action.type)]));
}
bool saves(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.';
}
} // namespace
} // namespace detail

// ---- State ----

namespace {
// How often something that is held repeats in this time, after the first press.
double repeats(double held, const Settings& settings) {
    return held < settings.repeatDelay ? 0. : 1 + std::floor((held - settings.repeatDelay) / std::max(settings.repeatEvery, .01f));
}
} // namespace

const State::Now* State::find(Id action, Type type, const char* question) const {
    if (action.value >= table->byId.size() || table->byId[action.value] == detail::Table::none) {
        table->report(action, std::string(question) + "() was asked about action " + std::to_string(action.value) + ", which is not in the list");
        return nullptr;
    }
    const auto index = table->byId[action.value];
    if (const auto& known = table->actions[index]; known.type != type) {
        table->report(action, std::string(question) + "() was asked about \"" + known.name + "\", which is " +
                                  std::string(detail::typeNames[std::size_t(known.type)]));
        return nullptr;
    }
    return &actions[index];
}
void State::start(double now) {
    updating = true;
    before = time;
    time = std::max(time, now);
    amounts.clear();
    for (auto& a : actions) {
        a.before = a.down ? float(before - a.pressedAt) : 0;
        a.presses = a.releases = a.taps = 0;
        a.finished = 0;
        a.cancelled = std::exchange(a.dropped, false);
        a.amount = glm::vec2(0);
        a.moved = glm::ivec2(0);
    }
}
bool State::holds(Control control, bool plain) const {
    return std::ranges::any_of(held, [&](const Held& h) { return h.control == control && !(plain && h.chord); });
}
void State::begin(Now& a, bool toggle, double at) {
    if (toggle && a.down)
        return end(a, at);
    if (!toggle && a.holding++)
        return; // Another control holds it already.
    const auto& settings = table->settings;
    const bool quick = at - a.releasedAt <= settings.doubleTap && a.releasedAt - a.pressedAt <= settings.tap;
    a.streak = quick ? std::uint16_t(a.streak + 1) : std::uint16_t(1);
    ++a.presses;
    a.down = true;
    a.taken = false;
    a.pressedAt = at;
    a.before = 0;
}
void State::end(Now& a, double at) {
    if (!a.down)
        return;
    a.down = false;
    a.releasedAt = std::max(at, a.pressedAt);
    a.finished = float(a.releasedAt - a.pressedAt);
    ++a.releases;
    a.taps += a.finished <= table->settings.tap;
}
// It ends without the player. Between two updates it waits for the next one, or nobody would hear of it.
void State::drop(Now& a) {
    (updating ? a.cancelled : a.dropped) |= a.down;
    a.down = false;
    a.taken = true;
    a.holding = a.streak = 0;
}
void State::press(Device device, Control control, double at) {
    if (std::ranges::any_of(held, [&](const Held& h) { return h.device == device && h.control == control; }))
        return; // A repeat.
    Held entry{device, control, at, false, {}};
    // The highest set that uses this control gets it, and in that set the binding with the most held keys.
    for (auto i = sets->on.size(); i--;) {
        const auto [set, only] = sets->on[i];
        bool uses = false;
        unsigned longest = 0;
        for (std::size_t a = 0; a < table->actions.size(); ++a) {
            const auto& action = table->actions[a];
            if (action.set != set)
                continue;
            for (std::size_t b = 0; b < action.bindings.size(); ++b) {
                const auto& binding = action.bindings[b];
                const auto end = binding.parts.begin() + binding.size();
                if (std::find(binding.parts.begin(), end, control) == end)
                    continue;
                if (!std::ranges::all_of(binding.with, [&](Control c) { return !c || holds(c); }))
                    continue;
                uses = true;
                if (action.type != Type::button)
                    continue;
                if (binding.held() > longest)
                    entry.claims.clear(), longest = binding.held();
                if (binding.held() == longest)
                    entry.claims.push_back({std::uint16_t(a), std::uint16_t(b)});
            }
        }
        entry.chord = longest > 0;
        if (uses || only)
            break;
    }
    for (const auto claim : entry.claims)
        begin(actions[claim.action], table->actions[claim.action].toggle, at);
    held.push_back(std::move(entry));
}
void State::release(Device device, Control control, double at) {
    const auto found = std::ranges::find_if(held, [&](const Held& h) { return h.device == device && h.control == control; });
    if (found == held.end())
        return;
    const auto claims = std::move(found->claims);
    held.erase(found);
    const auto letGo = [&](Claim claim) {
        auto& a = actions[claim.action];
        if (!table->actions[claim.action].toggle && a.holding && !--a.holding)
            end(a, at);
    };
    for (const auto claim : claims)
        letGo(claim);
    if (holds(control))
        return;
    // A chord ends with the first of its keys. The others start nothing until they are pressed again.
    for (auto& h : held)
        std::erase_if(h.claims, [&](Claim claim) {
            const auto& with = table->actions[claim.action].bindings[claim.binding].with;
            if (std::ranges::find(with, control) == with.end())
                return false;
            letGo(claim);
            return true;
        });
}
void State::cancel(Device device) {
    end([&](Device one) { return !device || one == device; });
}
void State::keep(std::span<const Device> mine) {
    end([&](Device one) { return std::ranges::find(mine, one) == mine.end(); });
}
template <class Gone> void State::end(const Gone& gone) {
    for (const auto& h : held)
        if (gone(h.device))
            for (const auto claim : h.claims) {
                auto& a = actions[claim.action];
                if (!table->actions[claim.action].toggle && a.holding && !--a.holding)
                    drop(a);
            }
    std::erase_if(held, [&](const Held& h) { return gone(h.device); });
    std::erase_if(analogs, [&](const Analog& a) { return gone(a.device); });
}
// The sticks changed places. Both start again from the middle.
void State::forgetSticks() {
    std::vector<std::pair<Device, Control>> down;
    for (const auto& h : held)
        if (h.control.kind == Kind::pad && h.control.code >= std::uint8_t(Pad::leftStickUp))
            down.emplace_back(h.device, h.control);
    for (const auto& [device, control] : down)
        release(device, control, time);
    std::erase_if(analogs, [](const Analog& a) { return a.control.kind == Kind::pad && shape(a.control) == Shape::stick; });
}
void State::use(std::shared_ptr<const detail::Sets> next) {
    if (sets == next)
        return;
    const auto last = std::exchange(sets, std::move(next));
    for (auto& h : held)
        std::erase_if(h.claims, [&](Claim claim) {
            if (sets->open[claim.action][claim.binding])
                return false;
            auto& a = actions[claim.action];
            if (!table->actions[claim.action].toggle && a.holding && !--a.holding)
                drop(a);
            return true;
        });
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto set = table->actions[i].set;
        const bool was = last->level(set) >= 0, is = sets->level(set) >= 0;
        if (was && !is && table->actions[i].toggle)
            drop(actions[i]);
        if (!was && is)
            actions[i].asleep = strength(i) != glm::vec2(0);
    }
}
void State::setButton(Device device, Control control, bool down, double at) {
    down ? press(device, control, at) : release(device, control, at);
}
void State::process(const Event& event) {
    if (event.type == Event::Type::lost)
        return cancel(event.device);
    if (event.type == Event::Type::focusLost)
        return cancel({});
    if (event.type != Event::Type::control)
        return;
    const auto& settings = table->settings;
    const double at = std::min(event.time, time); // On the clock of this state.
    auto control = event.control;
    if (settings.swapSticks && shape(control) == Shape::stick && control.kind == Kind::pad)
        control = control == Control(Pad::leftStick) ? Pad::rightStick : Pad::leftStick;
    const auto kind = shape(control);
    if (kind == Shape::button)
        return setButton(event.device, control, event.value.x > 0, at);
    const auto was = [&](Control button) {
        return std::ranges::any_of(held, [&](const Held& h) { return h.device == event.device && h.control == button; });
    };
    if (kind == Shape::amount) {
        const auto slot = std::ranges::find_if(amounts, [&](const Analog& a) { return a.control == control; });
        if (slot == amounts.end())
            amounts.push_back({event.device, control, event.value});
        else
            slot->value += event.value;
        if (control != Control(Mouse::wheel))
            return;
        // Fine wheels send parts of a notch. Whole ones press the four buttons of the wheel.
        auto turned = std::ranges::find_if(analogs, [&](const Analog& a) { return a.device == event.device && a.control == control; });
        if (turned == analogs.end())
            turned = analogs.insert(analogs.end(), {event.device, control, glm::vec2(0)});
        const auto notches = [&](float& rest, float by, Mouse plus, Mouse minus) {
            if (rest * by < 0)
                rest = 0; // It turned back.
            rest += std::clamp(by, -32.f, 32.f);
            for (; std::abs(rest) > .999f; rest -= rest > 0 ? 1.f : -1.f) {
                press(event.device, rest > 0 ? plus : minus, at);
                release(event.device, rest > 0 ? plus : minus, at);
            }
        };
        auto rest = turned->value;
        notches(rest.y, event.value.y, Mouse::wheelUp, Mouse::wheelDown);
        notches(rest.x, event.value.x, Mouse::wheelRight, Mouse::wheelLeft);
        turned->value = rest;
        return;
    }
    const auto slot = std::ranges::find_if(analogs, [&](const Analog& a) { return a.device == event.device && a.control == control; });
    if (slot == analogs.end())
        analogs.push_back({event.device, control, event.value});
    else
        slot->value = event.value;
    if (kind == Shape::trigger)
        setButton(event.device, control, pressedAt(event.value.x, was(control), settings.triggers), at);
    if (kind == Shape::stick && control.kind == Kind::pad) {
        const bool left = control == Control(Pad::leftStick);
        const auto v = shapeStick(event.value, left ? settings.leftStick : settings.rightStick);
        const auto first = std::uint8_t(left ? Pad::leftStickUp : Pad::rightStickUp);
        const float ways[]{v.y, -v.y, -v.x, v.x}; // Up, down, left and right.
        for (std::uint8_t i = 0; i < 4; ++i) {
            const Control button(Kind::pad, std::uint8_t(first + i));
            setButton(event.device, button, pressedAt(ways[i], was(button), settings.triggers), at);
        }
    }
}
// What a control gives now, over all devices of the player.
glm::vec2 State::read(Control control, Type type, bool amount) const {
    const auto& settings = table->settings;
    glm::vec2 sum(0);
    if (amount) {
        for (const auto& a : amounts)
            if (a.control == control)
                sum += a.value;
        return sum;
    }
    const auto kind = shape(control);
    if (kind == Shape::button)
        return {holds(control, true) ? 1.f : 0.f, 0};
    for (const auto& a : analogs) {
        if (a.control != control)
            continue;
        if (kind == Shape::trigger)
            sum.x = std::max(sum.x, std::clamp(a.value.x, 0.f, 1.f));
        else if (kind == Shape::axis)
            sum.x += shapeAxis(a.value.x, settings.leftStick);
        else if (control.kind == Kind::touch)
            sum += a.value;
        else {
            auto shape = control == Control(Pad::leftStick) ? settings.leftStick : settings.rightStick;
            if (type == Type::look)
                shape.curve *= settings.lookCurve;
            sum += shapeStick(a.value, shape);
        }
    }
    return sum;
}
// How far everything that is held or pushed drives an action now, up to 1.
glm::vec2 State::strength(std::size_t i) const {
    const auto& action = table->actions[i];
    glm::vec2 value(0);
    for (std::size_t b = 0; b < action.bindings.size(); ++b) {
        const auto& binding = action.bindings[b];
        const auto open = sets->open[i][b];
        if (!open || !std::ranges::all_of(binding.with, [&](Control c) { return !c || holds(c); }))
            continue;
        const auto part = [&](unsigned p) { return open >> p & 1 ? read(binding.parts[p], action.type, false).x : 0.f; };
        if (binding.form == Binding::Form::pair)
            value.x += part(1) - part(0);
        else if (binding.form == Binding::Form::cross)
            value += glm::vec2(part(3) - part(1), part(0) - part(2));
        else if (shape(binding.parts[0]) != Shape::amount)
            value += read(binding.parts[0], action.type, false);
    }
    const float length = std::hypot(value.x, value.y);
    return length > 1 ? value / length : value;
}
void State::finish() {
    updating = false;
    const auto& settings = table->settings;
    const float seconds = float(std::clamp(time - before, 0., .1)); // A long pause must not spin the camera.
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto& action = table->actions[i];
        if (action.type == Type::button)
            continue;
        auto& a = actions[i];
        const auto value = strength(i);
        glm::vec2 amount(0);
        for (std::size_t b = 0; b < action.bindings.size(); ++b) {
            const auto& binding = action.bindings[b];
            const auto control = binding.parts[0];
            if (!sets->open[i][b] || binding.form != Binding::Form::single || shape(control) != Shape::amount ||
                !std::ranges::all_of(binding.with, [&](Control c) { return !c || holds(c); }))
                continue;
            // Ctrl and the wheel zooms, so the wheel alone must not scroll with it.
            const bool longer = std::ranges::any_of(table->actions, [&](const Action& other) {
                return sets->level(other.set) >= sets->level(action.set) && std::ranges::any_of(other.bindings, [&](const Binding& rival) {
                    return rival.parts[0] == control && rival.held() > binding.held() &&
                           std::ranges::all_of(rival.with, [&](Control c) { return !c || holds(c); });
                });
            });
            if (longer)
                continue;
            const auto moved = read(control, action.type, true);
            if (control == Control(Mouse::wheel))
                amount.x += moved.y;
            else
                amount += moved * (control == Control(Mouse::move) ? settings.mouseTurn : settings.touchTurn);
        }
        a.value = value;
        a.amount = amount;
        if (action.type == Type::look) {
            a.amount += value * settings.stickTurn * seconds;
            a.amount *= glm::vec2(settings.invertLookX ? -1 : 1, settings.invertLookY ? -1 : 1);
        }
        if (action.type == Type::stick) {
            // One step at once, then again and again. The stronger direction wins, and it must weaken to end.
            const auto on = [&](float v, int was) {
                return pressedAt(v, was > 0, settings.triggers) ? 1 : pressedAt(-v, was < 0, settings.triggers) ? -1 : 0;
            };
            glm::ivec2 way(on(value.x, a.way.x), on(value.y, a.way.y));
            if (way.x && way.y)
                (std::abs(value.x) >= std::abs(value.y) ? way.y : way.x) = 0;
            a.asleep &= way != glm::ivec2(0);
            if (a.asleep)
                a.way = way, a.wayAt = time;
            else if (way != a.way)
                a.way = a.moved = way, a.wayAt = time;
            else if (repeats(time - a.wayAt, settings) > repeats(before - a.wayAt, settings))
                a.moved = way;
        }
    }
}

unsigned State::presses(Id action) const {
    const auto* a = find(action, Type::button, "presses");
    return a ? a->presses : 0;
}
bool State::down(Id action) const {
    const auto* a = find(action, Type::button, "down");
    return a && (a->down || a->presses);
}
bool State::released(Id action) const {
    const auto* a = find(action, Type::button, "released");
    return a && a->releases;
}
bool State::cancelled(Id action) const {
    const auto* a = find(action, Type::button, "cancelled");
    return a && a->cancelled;
}
float State::heldFor(Id action) const {
    const auto* a = find(action, Type::button, "heldFor");
    return a && a->down ? float(time - a->pressedAt) : 0;
}
bool State::longPressed(Id action) const {
    const auto* a = find(action, Type::button, "longPressed");
    const float hold = table->settings.hold;
    return a && a->before < hold && ((a->down && float(time - a->pressedAt) >= hold) || a->finished >= hold);
}
float State::longPress(Id action) const {
    const float hold = table->settings.hold;
    return hold > 0 ? std::min(heldFor(action) / hold, 1.f) : float(down(action));
}
bool State::tapped(Id action) const {
    const auto* a = find(action, Type::button, "tapped");
    return a && a->taps;
}
bool State::doubleTapped(Id action) const {
    const auto* a = find(action, Type::button, "doubleTapped");
    return a && a->presses && a->streak % 2 == 0;
}
bool State::repeated(Id action) const {
    const auto* a = find(action, Type::button, "repeated");
    return a && (a->presses || (a->down && repeats(time - a->pressedAt, table->settings) > repeats(a->before, table->settings)));
}
bool State::take(Id action, float seconds) {
    const auto* found = find(action, Type::button, "take");
    if (!found || found->taken || time - found->pressedAt > seconds)
        return false;
    return actions[std::size_t(found - actions.data())].taken = true;
}
float State::axis(Id action) const {
    const auto* a = find(action, Type::axis, "axis");
    return a ? a->value.x : 0;
}
glm::vec2 State::stick(Id action) const {
    const auto* a = find(action, Type::stick, "stick");
    return a ? a->value : glm::vec2(0);
}
glm::vec2 State::look(Id action) const {
    const auto* a = find(action, Type::look, "look");
    return a ? a->amount : glm::vec2(0);
}
float State::change(Id action, float perSecond) const {
    const auto* a = find(action, Type::axis, "change");
    return a ? a->amount.x + a->value.x * perSecond * float(std::clamp(time - before, 0., .1)) : 0;
}
glm::ivec2 State::navigate(Id action) const {
    const auto* a = find(action, Type::stick, "navigate");
    return a ? a->moved : glm::ivec2(0);
}

// ---- Actions ----

Actions::Actions(Devices& devices, std::vector<Action> list, const Settings& settings) : devices(devices) {
    table = std::make_shared<detail::Table>();
    table->settings = settings;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& action = list[i];
        if (action.name.empty() || !std::ranges::all_of(action.name, detail::saves) || action.name.front() == ' ' || action.name.back() == ' ')
            throw std::invalid_argument("The name \"" + action.name + "\" of an action needs letters, digits, spaces or - _ .");
        if (std::ranges::count(list, action.name, &Action::name) > 1)
            throw std::invalid_argument("Two actions are called \"" + action.name + "\"");
        if (action.id.value >= 4096)
            throw std::invalid_argument("The action \"" + action.name + "\" has the number " + std::to_string(action.id.value) + ". Stay below 4096");
        if (table->byId.size() <= action.id.value)
            table->byId.resize(action.id.value + 1u, detail::Table::none);
        auto& index = table->byId[action.id.value];
        if (index != detail::Table::none)
            throw std::invalid_argument("The actions \"" + list[index].name + "\" and \"" + action.name + "\" have the same number");
        index = std::uint16_t(i);
        for (const auto& binding : action.bindings)
            detail::check(action, binding);
    }
    table->actions = std::move(list);
    sets = std::make_shared<const detail::Sets>(table->actions, std::vector<detail::Sets::On>{{Id(), false}});
    actions.resize(table->actions.size());
    time = before = devices.now();
    for (const auto& action : table->actions)
        for (const auto& binding : action.bindings) {
            for (const auto part : binding.parts)
                devices.use(part);
            for (const auto modifier : binding.with)
                devices.use(modifier);
        }
}
void Actions::update() {
    const auto accept = [&](const Event& event) {
        return !event.device || !mine || std::ranges::find(*mine, event.device) != mine->end();
    };
    // A paused game takes no steps. What happened meanwhile must not start anything when it goes on.
    if (stepping && time - steps.time > std::max(.25, 2 * stepLength))
        hand(time);
    start(devices.now());
    // Without a new poll nothing has happened since, and a press must not count twice.
    const bool news = std::exchange(seen, devices.polls) != devices.polls;
    for (const auto& event : news ? devices.events() : std::span<const Event>())
        if (accept(event)) {
            notice(event);
            process(event);
            if (stepping)
                pending.push_back({event, sets});
        }
    finish();
    // Prompts follow the player, but not back and forth while both hands are busy.
    if (wanted != used ? time - switched >= .25 : wantedDevice != usedDevice) {
        if (wanted != used)
            switched = time;
        used = wanted;
        usedDevice = wantedDevice;
    }
}
State& Actions::step(float seconds) {
    if (!stepping) { // The first one sees what this frame saw.
        steps = *this;
        stepping = true;
        return steps;
    }
    // Its clock follows the real one and never runs ahead of it. After a long pause it catches up at once.
    const double now = devices.now(), next = steps.time + std::max(seconds, 0.f);
    stepLength = std::max(seconds, 0.f);
    hand(next < now - .25 ? now : std::min(next, now));
    return steps;
}
void Actions::hand(double now) {
    steps.start(now);
    for (const auto& [event, then] : pending) {
        steps.use(then); // A button that closed a menu belongs to the menu, also when the menu is gone by now.
        steps.process(event);
    }
    pending.clear();
    steps.use(sets);
    steps.finish();
}
// Which device the player uses. Only what is done on purpose counts: a bumped mouse, a stick that drifts and a
// parked throttle do not change the prompts.
void Actions::notice(const Event& event) {
    if (event.type != Event::Type::control)
        return;
    const auto kind = shape(event.control);
    const float size = std::hypot(event.value.x, event.value.y);
    if (kind == Shape::axis || (kind == Shape::amount && event.control.kind == Kind::mouse) || size < .5f)
        return;
    wanted = event.control.kind == Kind::pad ? Source::pad : event.control.kind == Kind::touch ? Source::touch
             : event.control.kind == Kind::joystick ? Source::joystick : Source::keyboard;
    wantedDevice = event.device;
}
void Actions::turn(Id set, bool on, bool only) {
    auto list = sets->on;
    std::erase_if(list, [&](const auto& entry) { return entry.set == set; });
    if (on)
        list.push_back({set, only});
    use(std::make_shared<const detail::Sets>(table->actions, std::move(list))); // The steps follow with their next one.
}
void Actions::enable(Id set, bool only) { turn(set, true, only); }
void Actions::disable(Id set) { turn(set, false, false); }
bool Actions::enabled(Id set) const { return sets->level(set) >= 0; }
std::span<const Action> Actions::list() const { return table->actions; }
const Settings& Actions::settings() const { return table->settings; }
std::vector<std::string> Actions::problems() const {
    std::vector<std::string> out;
    for (const auto& [action, text] : table->problems)
        out.push_back(text);
    return out;
}
void Actions::settings(const Settings& settings) {
    const bool swapped = settings.swapSticks != table->settings.swapSticks;
    table->settings = settings;
    if (swapped)
        for (State* state : {static_cast<State*>(this), &steps})
            state->forgetSticks();
}
void Actions::toggle(Id action, bool on) {
    const auto* found = find(action, Type::button, "toggle");
    if (!found)
        return;
    const auto index = std::size_t(found - actions.data());
    if (table->actions[index].toggle == on)
        return;
    table->actions[index].toggle = on;
    // It starts anew, or a key that is down now would count twice or never let go.
    for (State* state : {static_cast<State*>(this), &steps}) {
        if (state == &steps && !stepping)
            continue;
        for (auto& h : state->held)
            std::erase_if(h.claims, [&](Claim claim) { return claim.action == index; });
        state->drop(state->actions[index]);
    }
}
void Actions::own(Device device) {
    if (!mine)
        mine.emplace();
    if (device && std::ranges::find(*mine, device) == mine->end())
        mine->push_back(device);
    // Nobody will hear the others let go.
    keep(*mine);
    if (stepping)
        steps.keep(*mine);
    std::erase_if(pending, [&](const Pending& p) { return p.event.device && std::ranges::find(*mine, p.event.device) == mine->end(); });
}
void Actions::disown(Device device) {
    if (!mine)
        return;
    std::erase(*mine, device);
    if (!device)
        return;
    cancel(device);
    if (stepping)
        steps.cancel(device);
    std::erase_if(pending, [&](const Pending& p) { return p.event.device == device; });
}

std::optional<Id> Actions::action(std::string_view name) const {
    const auto found = std::ranges::find(table->actions, name, &Action::name);
    return found == table->actions.end() ? std::nullopt : std::optional(found->id);
}
void Actions::rumble(Rumble effect) {
    const float strength = table->settings.rumble;
    effect.low *= strength, effect.high *= strength, effect.leftTrigger *= strength, effect.rightTrigger *= strength;
    if (used == Source::pad && strength > 0)
        devices.rumble(usedDevice, effect);
}

namespace {
// What is printed on the buttons. South, east, west, north, then the bumpers, triggers, sticks and the small ones.
constexpr std::string_view letters[][4]{{"Bottom button", "Right button", "Left button", "Top button"},
                                        {"A", "B", "X", "Y"},
                                        {"Cross", "Circle", "Square", "Triangle"},
                                        {"B", "A", "Y", "X"},
                                        {"A", "B", "X", "Y"}};
constexpr std::string_view others[][10]{
    {"Left bumper", "Right bumper", "Left trigger", "Right trigger", "Left stick press", "Right stick press", "Start", "Select", "Guide", "Share"},
    {"LB", "RB", "LT", "RT", "Left stick press", "Right stick press", "Menu", "View", "Xbox button", "Share"},
    {"L1", "R1", "L2", "R2", "L3", "R3", "Options", "Create", "PS button", "Mute"},
    {"L", "R", "ZL", "ZR", "Left stick press", "Right stick press", "+", "-", "Home", "Capture"},
    {"L1", "R1", "L2", "R2", "L3", "R3", "Menu", "View", "Steam", "Quick access"}};
constexpr std::string_view padWords[]{"", "", "", "", "", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "", "", "", "", "", "", "", "", "", "", "Touchpad",
                                      "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4", "Left stick up", "Left stick down",
                                      "Left stick left", "Left stick right", "Right stick up", "Right stick down",
                                      "Right stick left", "Right stick right", "Left stick", "Right stick"};
constexpr std::string_view mouseWords[]{"", "Left mouse button", "Right mouse button", "Middle mouse button", "Mouse back",
                                        "Mouse forward", "Mouse 6", "Mouse 7", "Mouse 8", "Wheel up", "Wheel down",
                                        "Wheel left", "Wheel right", "Mouse", "Drag", "Mouse wheel"};
constexpr std::string_view touchWords[]{"", "Tap", "Button 1", "Button 2", "Button 3", "Button 4", "Button 5", "Button 6",
                                        "Button 7", "Button 8", "Stick", "Drag"};
static_assert(std::size(mouseWords) == std::size_t(Mouse::wheel) + 1 && std::size(touchWords) == std::size_t(Touch::look) + 1);
static_assert(std::size(padWords) == std::size_t(Pad::rightStick) + 1);

std::string label(const Devices& devices, Control control, Family family) {
    switch (control.kind) {
    case Kind::key: return devices.label(Key(control.code));
    case Kind::mouse: return std::string(mouseWords[control.code]);
    case Kind::touch: return std::string(touchWords[control.code]);
    case Kind::joystick:
        return (control.code < 128 ? "Button " : "Axis ") + std::to_string(control.code % 128 + 1);
    case Kind::pad:
        if (control.code <= std::uint8_t(Pad::north))
            return std::string(letters[std::size_t(family)][control.code - 1]);
        if (control.code >= std::uint8_t(Pad::leftBumper) && control.code <= std::uint8_t(Pad::share))
            return std::string(others[std::size_t(family)][control.code - std::uint8_t(Pad::leftBumper)]);
        return std::string(padWords[control.code]);
    default: return "";
    }
}
} // namespace

Prompt Actions::prompt(Id action) const {
    const auto best = prompt(action, used);
    if (best.text.empty())
        for (const auto other : {Source::keyboard, Source::pad, Source::touch, Source::joystick})
            if (auto out = prompt(action, other); !out.text.empty())
                return out;
    return best;
}
Prompt Actions::prompt(Id action, Source source) const {
    Prompt out;
    out.source = source;
    if (const auto* device = devices.find(usedDevice); device && device->kind == DeviceKind::pad)
        out.family = device->family;
    else // Before the first press, or while the keyboard is in use: the pad that is there.
        for (const auto& info : devices.list())
            if (info.kind == DeviceKind::pad) {
                out.family = info.family;
                break;
            }
    if (action.value >= table->byId.size() || table->byId[action.value] == detail::Table::none)
        return out;
    for (const auto& binding : table->actions[table->byId[action.value]].bindings) {
        const auto kind = binding.parts[0].kind;
        const auto from = kind == Kind::pad ? Source::pad : kind == Kind::touch ? Source::touch
                          : kind == Kind::joystick ? Source::joystick : Source::keyboard;
        if (from != source)
            continue;
        out.binding = binding;
        for (const auto modifier : binding.with)
            if (modifier)
                out.text += label(devices, modifier, out.family) + " + ";
        if (binding == dpad || binding == arrows) {
            out.text += binding == dpad ? "D-pad" : "Arrow keys";
            break;
        }
        if (const auto* device = devices.find(usedDevice); binding == Binding(Pad::select) && out.family == Family::playstation &&
                                                           device && (device->product == 0x05C4 || device->product == 0x09CC)) {
            out.text += "Share"; // The button of a DualShock 4. On a DualSense it is Create.
            break;
        }
        std::string together, apart; // "WASD", but "Page Up Page Down".
        bool single = true;
        for (unsigned p = 0; p < binding.size(); ++p) {
            const auto part = label(devices, binding.parts[p], out.family);
            single &= std::ranges::count_if(part, [](char c) { return (c & 0xC0) != 0x80; }) == 1;
            together += part;
            apart += (p ? " " : "") + part;
        }
        out.text += single ? together : apart;
        break;
    }
    return out;
}
} // namespace engine::input
