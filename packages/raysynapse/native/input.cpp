// The input module as the npm package calls it. ../src/input.ts owns the public API. It assigns the
// numbers of actions and sets, so no lookup by name is needed here.

#include "input.gen.hpp"
#include "desk.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace emscripten;
using namespace raysynapse::input;
using package::address, package::given, package::keep, package::Address, package::Text;

// A device as one number, so a script can compare it and use it as a key. -1 is none.
double number(Device device) { return device ? double(device.version) * 0x1p32 + device.slot : -1; }
double number(std::optional<Device> device) { return device ? number(*device) : -1; }
Device device(double number) {
    if (!(number >= 0 && number < 0x1p53))
        return {};
    const auto all = std::uint64_t(number);
    return {.slot = std::uint32_t(all), .version = std::uint32_t(all >> 32)};
}
Id id(unsigned number) { return Id(std::uint16_t(number)); }
std::string text(Control control) { return control ? name(control) : ""; }
std::string text(const Binding& binding) { return binding.parts[0] ? name(binding) : ""; }
Control control(Text name) {
    if (const auto found = controlFromName(name))
        return *found;
    throw std::invalid_argument("\"" + name + "\" is not a control");
}
// One in each line.
std::vector<Binding> bindings(Text action, Text lines) {
    std::vector<Binding> out;
    for (std::size_t at = 0; at < lines.size();) {
        const auto end = std::min(lines.find('\n', at), lines.size());
        const auto one = lines.substr(at, end - at);
        const auto binding = bindingFromName(one);
        if (!binding)
            throw std::invalid_argument("The action \"" + action + "\" has \"" + one + "\", which is not a control");
        out.push_back(*binding);
        at = end + 1;
    }
    return out;
}
template <class List> val array(const List& list) {
    auto out = val::array();
    for (const auto& item : list)
        out.call<void>("push", item);
    return out;
}
val numbers(const std::vector<Id>& ids) {
    auto out = val::array();
    for (const auto one : ids)
        out.call<void>("push", unsigned(one.value));
    return out;
}

struct Happened {
    unsigned type;
    double time, device;
    std::string control;
    glm::vec2 value;
};
struct Shown {
    std::string binding, text;
    unsigned source, family;
};
struct Chosen {
    unsigned action;
    std::string from, to, before, after;
    val others = val::undefined();
};

class Desk {
    static Window window() {
        Window out;
        out.canvas = "#raysynapse-input"; // The script names it in specialHTMLTargets.
        return out;
    }

  public:
    Devices devices{window()};

    void poll() { devices.poll(); }
    void advance(double seconds) { devices.advance(seconds); }
    double now() const { return devices.now(); }
    unsigned events() const { return unsigned(devices.events().size()); }
    Happened event(unsigned index) const {
        const auto& e = devices.events()[index];
        return {unsigned(e.type), e.time, number(e.device), text(e.control), e.value};
    }
    unsigned list() const { return unsigned(devices.list().size()); }
    double at(unsigned index) const { return number(devices.list()[index].id); }
    Address info(double which) const {
        const auto* found = devices.find(device(which));
        return found ? address(*found) : 0;
    }
    unsigned contacts() const { return unsigned(devices.contacts().size()); }
    Address contact(unsigned index) const { return address(devices.contacts()[index]); }
    double connect(unsigned kind, unsigned family, Text name) {
        DeviceInfo info;
        info.kind = DeviceKind(kind);
        info.family = Family(family);
        info.name = name;
        return number(devices.connect(std::move(info)));
    }
    void disconnect(double which) { devices.disconnect(device(which)); }
    void post(double which, Text name, float x, float y, double at) {
        devices.post(device(which), control(name), glm::vec2(x, y), at < 0 ? std::nullopt : std::optional(at));
    }
    void focusLost() { devices.focusLost(); }
    void capture(bool on) { devices.capture(on); }
    bool captured() const { return devices.captured(); }
    bool pointing() const { return devices.pointer().has_value(); }
    glm::vec2 pointer() const { return devices.pointer().value_or(glm::vec2(0)); }
    void rumble(double which) { devices.rumble(device(which), given<Rumble>()); }
    void stopRumble() { devices.stopRumble(); }
    double pressed() const { return number(devices.pressed()); }
    void record(bool on, double limit) { devices.record(on, std::size_t(std::clamp(limit, 0., 4294967295.))); }
    bool recordingFull() const { return devices.recordingFull(); }
    std::string recording() const { return devices.recording(); }
    bool play(Text recording) { return devices.play(recording); }
    void stop() { devices.stop(); }
    bool playing() const { return devices.playing(); }
    double interrupted() const { return number(devices.interrupted()); }
    std::string label(Text key) const {
        const auto found = control(key);
        return found.kind == Kind::key ? devices.label(Key(found.code)) : "";
    }
};

std::vector<Action>& waiting() {
    static std::vector<Action> list;
    return list;
}
void clearActions() { waiting().clear(); }
void addAction(Text name, unsigned type, Text lines, unsigned set, bool toggle) {
    const auto number = unsigned(waiting().size());
    waiting().push_back({.id = id(number), .name = name, .type = Type(type), .bindings = bindings(name, lines), .set = id(set), .toggle = toggle});
}

class Player {
    Actions actions;
    State* fixed = nullptr; // What step() returned.
    State& at(bool stepped) { return stepped && fixed ? *fixed : actions; }

  public:
    explicit Player(Desk& desk) : actions(desk.devices, std::exchange(waiting(), {}), Settings(given<Settings>())) {}

    void update() { actions.update(); }
    void step(float seconds) { fixed = &actions.step(seconds); }
    double now(bool stepped) { return at(stepped).now(); }

    unsigned presses(bool stepped, unsigned action) { return at(stepped).presses(id(action)); }
    bool down(bool stepped, unsigned action) { return at(stepped).down(id(action)); }
    bool released(bool stepped, unsigned action) { return at(stepped).released(id(action)); }
    bool cancelled(bool stepped, unsigned action) { return at(stepped).cancelled(id(action)); }
    float heldFor(bool stepped, unsigned action) { return at(stepped).heldFor(id(action)); }
    bool longPressed(bool stepped, unsigned action) { return at(stepped).longPressed(id(action)); }
    float longPress(bool stepped, unsigned action) { return at(stepped).longPress(id(action)); }
    bool tapped(bool stepped, unsigned action) { return at(stepped).tapped(id(action)); }
    bool doubleTapped(bool stepped, unsigned action) { return at(stepped).doubleTapped(id(action)); }
    bool repeated(bool stepped, unsigned action) { return at(stepped).repeated(id(action)); }
    bool take(bool stepped, unsigned action, float seconds) { return at(stepped).take(id(action), seconds); }
    float axis(bool stepped, unsigned action) { return at(stepped).axis(id(action)); }
    glm::vec2 stick(bool stepped, unsigned action) { return at(stepped).stick(id(action)); }
    glm::vec2 look(bool stepped, unsigned action) { return at(stepped).look(id(action)); }
    float change(bool stepped, unsigned action, float perSecond) { return at(stepped).change(id(action), perSecond); }
    glm::vec2 navigate(bool stepped, unsigned action) { return at(stepped).navigate(id(action)); }

    void enable(unsigned set, bool only) { actions.enable(id(set), only); }
    void disable(unsigned set) { actions.disable(id(set)); }
    bool enabled(unsigned set) const { return actions.enabled(id(set)); }
    Address settings() const { return address(actions.settings()); }
    void tune() { actions.settings(Settings(given<Settings>())); }
    void toggle(unsigned action, bool on) { actions.toggle(id(action), on); }
    bool toggles(unsigned action) const { return actions.list()[action].toggle; }
    val bindingsOf(unsigned action) const {
        auto out = val::array();
        for (const auto& binding : actions.list()[action].bindings)
            out.call<void>("push", text(binding));
        return out;
    }
    val problems() const { return array(actions.problems()); }

    unsigned source() const { return unsigned(actions.source()); }
    Shown prompt(unsigned action, int source) const {
        const auto out = source < 0 ? actions.prompt(id(action)) : actions.prompt(id(action), Source(source));
        return {text(out.binding), out.text, unsigned(out.source), unsigned(out.family)};
    }
    std::string words(Text binding) const {
        const auto found = bindingFromName(binding);
        return found ? actions.text(*found) : "";
    }

    void listen(unsigned action, unsigned source, unsigned slot, unsigned part, float seconds) { actions.listen(id(action), Source(source), slot, part, seconds); }
    void stopListening() { actions.stopListening(); }
    float listening() const { return actions.listening(); }
    val heard() {
        const auto change = actions.heard();
        if (!change)
            return val::null();
        return val(Chosen{change->action.value, text(change->from), text(change->to), text(change->before), text(change->after), numbers(change->others)});
    }
    bool bind(unsigned action, Text from, Text to, Text before, Text after, bool share) {
        const auto binding = [](Text text) { return text.empty() ? Binding() : bindingFromName(text).value_or(Binding()); };
        Change change;
        change.action = id(action);
        change.from = from.empty() ? Control() : control(from);
        change.to = control(to);
        change.before = binding(before);
        change.after = binding(after);
        return actions.bind(change, share);
    }
    void rebind(unsigned action, Text name, Text lines) { actions.bind(id(action), bindings(name, lines)); }
    void reset(int action) { action < 0 ? actions.reset() : actions.reset(id(unsigned(action))); }
    val without(unsigned source) const { return numbers(actions.without(Source(source))); }
    std::string save() const { return actions.save(); }
    val load(Text saved) { return array(actions.load(saved)); }

    void rumble() { actions.rumble(given<Rumble>()); }
    void own(double which) { actions.own(device(which)); }
    void disown(double which) { actions.disown(device(which)); }
};
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse_input) {
    package::bindDesk();
    function("clearActions", &clearActions);
    function("addAction", &addAction);
    value_array<glm::vec2>("vec2").element(&glm::vec2::x).element(&glm::vec2::y);
    value_object<Happened>("Happened").field("type", &Happened::type).field("time", &Happened::time).field("device", &Happened::device).field("control", &Happened::control).field("value", &Happened::value);
    value_object<Shown>("Shown").field("binding", &Shown::binding).field("text", &Shown::text).field("source", &Shown::source).field("family", &Shown::family);
    value_object<Chosen>("Chosen").field("action", &Chosen::action).field("from", &Chosen::from).field("to", &Chosen::to).field("before", &Chosen::before).field("after", &Chosen::after).field("others", &Chosen::others);
#define METHOD(name) .function(#name, &Desk::name)
    class_<Desk>("Devices").constructor<>()
        METHOD(poll) METHOD(advance) METHOD(now) METHOD(events) METHOD(event) METHOD(list) METHOD(at) METHOD(info) METHOD(contacts) METHOD(contact)
        METHOD(connect) METHOD(disconnect) METHOD(post) METHOD(focusLost) METHOD(capture) METHOD(captured) METHOD(pointing) METHOD(pointer) METHOD(rumble) METHOD(stopRumble)
        METHOD(pressed) METHOD(record) METHOD(recordingFull) METHOD(recording) METHOD(play) METHOD(stop) METHOD(playing) METHOD(interrupted) METHOD(label);
#undef METHOD
#define METHOD(name) .function(#name, &Player::name)
    class_<Player>("Actions").constructor<Desk&>()
        METHOD(update) METHOD(step) METHOD(now)
        METHOD(presses) METHOD(down) METHOD(released) METHOD(cancelled) METHOD(heldFor) METHOD(longPressed) METHOD(longPress) METHOD(tapped) METHOD(doubleTapped) METHOD(repeated) METHOD(take)
        METHOD(axis) METHOD(stick) METHOD(look) METHOD(change) METHOD(navigate)
        METHOD(enable) METHOD(disable) METHOD(enabled) METHOD(settings) METHOD(tune) METHOD(toggle) METHOD(toggles) METHOD(bindingsOf) METHOD(problems)
        METHOD(source) METHOD(prompt) METHOD(words) METHOD(listen) METHOD(stopListening) METHOD(listening) METHOD(heard) METHOD(bind) METHOD(rebind) METHOD(reset) METHOD(without) METHOD(save) METHOD(load)
        METHOD(rumble) METHOD(own) METHOD(disown);
}
