#pragma once
// Ask for "jump", not for the space bar. Actions turn keys, mouse, gamepads and touch into what the player
// wants to do, with the feel of the sticks and the timing of presses taken care of.
//
//     enum class Do { move, look, jump, pause };
//
//     engine::input::Devices devices({.window = handle});
//     engine::input::Actions input(devices, {
//         {Do::move, "move", Type::stick, {wasd, Pad::leftStick, Touch::stick}},
//         {Do::look, "look", Type::look, {Mouse::move, Pad::rightStick, Touch::look}},
//         {Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap}},
//     });
//
//     devices.poll();  // Once a frame.
//     input.update();
//     if (input.pressed(Do::jump)) ...
//     const glm::vec2 way = input.stick(Do::move), turn = input.look(Do::look); // Turn is in radians.
//
// Wrong definitions throw where they are made and name the action. Nothing here throws while the game plays.

#include "controls.hpp"
#include "shape.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::input {
// ---- Devices ----

// Keep it to talk about one device. It stays invalid after the device was unplugged.
struct Device {
    std::uint32_t slot = UINT32_MAX, version = 0;
    bool operator==(const Device&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; }
};
enum class DeviceKind : std::uint8_t { keyboard, mouse, touch, pad, joystick };
// Whose letters are on the buttons.
enum class Family : std::uint8_t { generic, xbox, playstation, nintendo, steam };
struct DeviceInfo {
    DeviceKind kind = DeviceKind::pad;
    Family family = Family::generic;
    std::string name;
    std::uint16_t vendor = 0, product = 0; // USB numbers, or 0 where they are not known.
    bool rumble = false, triggerRumble = false, motion = false, wireless = false; // What this one can do.
    float battery = -1; // From 0 to 1, or -1 where it is not known.
    Device id{};        // Set by Devices.
    bool operator==(const DeviceInfo&) const = default;
};

struct Event {
    enum class Type : std::uint8_t {
        control,   // `control` of `device` changed to `value`, or moved by it.
        connected, // `device` is new.
        lost,      // `device` is gone. What it held is let go.
        focusLost, // The player looks at another window. Everything is let go.
    };
    Type type = Type::control;
    double time = 0; // Seconds on the clock of Devices.
    Device device{};
    Control control{};
    glm::vec2 value{0}; // Buttons, triggers and axes use x. Up and right are positive.
};

// The window of the game. Fill in the one of your platform.
struct Window {
    void* window = nullptr;        // Windows: the HWND.
    std::string canvas = "#view";  // Browser: a CSS selector.
    bool directPads = true;        // Windows: PlayStation and Switch gamepads that do not come through Steam.
};
// A finger or a pen on the picture.
struct Contact {
    std::uint32_t id = 0;
    glm::vec2 at{0};    // Pixels from the left and the top of the picture.
    float pressure = 0; // From 0 to 1, or 0 where the screen cannot tell.
    bool pen = false;
};
struct Rumble {
    float low = 0, high = 0;                 // The heavy and the light motor, from 0 to 1.
    float leftTrigger = 0, rightTrigger = 0; // Where DeviceInfo::triggerRumble says that there are motors.
    float seconds = .1f;
    bool operator==(const Rumble&) const = default;
};

namespace detail {
struct Backend;
}

// What is plugged in, and what happened since the last frame. A game with its own window code, a test or a
// replay adds devices and events itself.
class Devices {
  public:
    Devices(); // Without any. Add your own with connect and post.
    explicit Devices(const Window& window);
    ~Devices();
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;

    void poll();                  // Once a frame, before Actions::update. Takes the time from the computer.
    void advance(double seconds); // In place of poll, for tests and replays that bring their own time.
    [[nodiscard]] double now() const { return time; } // Seconds, at the last poll or advance.
    [[nodiscard]] std::span<const Event> events() const { return current; } // Since the one before.

    [[nodiscard]] std::span<const DeviceInfo> list() const { return infos; } // Connected now.
    [[nodiscard]] const DeviceInfo* find(Device device) const;
    [[nodiscard]] Device keyboard() const { return infos[0].id; } // These three are always there.
    [[nodiscard]] Device mouse() const { return infos[1].id; }
    [[nodiscard]] Device touch() const { return infos[2].id; }

    Device connect(DeviceInfo info);
    void disconnect(Device device);
    // Without a time it happened now. A button or key is 1 or 0. Repeats of a held key are ignored.
    void post(Device device, Control control, glm::vec2 value, std::optional<double> at = {});
    void post(Device device, Control control, float value, std::optional<double> at = {}) { post(device, control, glm::vec2(value, 0), at); }
    void focusLost();

    // Hold the mouse for a camera that turns with it: the pointer hides and never reaches the edge of the screen.
    // A browser does so at the next click. Escape or another window ends it at any time, so show your menu when
    // captured() turns false.
    void capture(bool on);
    [[nodiscard]] bool captured() const { return holding; }
    // Where the pointer is, in pixels from the left and the top. Nothing while it is held or elsewhere.
    [[nodiscard]] std::optional<glm::vec2> pointer() const { return holding ? std::nullopt : pointerAt; }
    [[nodiscard]] std::span<const Contact> contacts() const { return contactList; }

    // Effects add up to the strongest. They stop by themselves, and when the player looks at another window.
    void rumble(Device device, Rumble effect);
    void stopRumble();

    // The device whose button or key went down since the last frame. Let a new player join with it.
    [[nodiscard]] std::optional<Device> pressed() const;

    // Write down all that happens, as text, and play it back: for a test, a demo or a report of a mistake.
    // Keys that no action uses are left out. While a recording plays, the real devices are not heard.
    void record(bool on);
    [[nodiscard]] std::string recording() const; // Since record(true), up to record(false) or now.
    bool play(std::string_view recording);       // False when this is none, and then nothing changes.
    void stop();                                 // Ends it. The player is heard again.
    [[nodiscard]] bool playing() const { return bool(played); }
    // The real device whose button went down since the last frame while a recording plays. End a demo with stop().
    [[nodiscard]] std::optional<Device> interrupted() const { return interrupting; }

    // Listen to what the player writes, for a name or a console. typed() is what came since the last poll, in
    // UTF-8 as their own keyboard makes it, with "\b" for backspace and "\n" for Enter. A held key repeats.
    // events() goes on as before, so let the game rest meanwhile. A browser keeps its shortcuts with Ctrl and Cmd.
    // It opens no keyboard on a touchscreen.
    void write(bool on);
    [[nodiscard]] bool writing() const { return listens; }
    [[nodiscard]] std::string_view typed() const { return written; }

    // Keeps the page from acting on a control, such as F1 for the help of the browser. Actions do so for theirs.
    void use(Control control);

    // What the player's own keyboard shows on this key, as far as the system tells. "W" is "Z" in France.
    [[nodiscard]] std::string label(Key key) const;

  private:
    struct Motor {
        Device device;
        std::vector<std::pair<Rumble, double>> effects; // Each until a time.
        Rumble sent{.seconds = 0};
        double at = 0;
    };
    std::vector<DeviceInfo> infos;
    std::vector<Event> incoming, current;
    std::vector<Contact> contactList;
    std::vector<Motor> motors;
    std::vector<std::pair<Key, std::string>> labels;
    std::optional<glm::vec2> pointerAt;
    double time = 0, zero = 0;
    std::uint32_t slots = 0;
    std::uint64_t polls = 0;
    struct Tape;
    std::shared_ptr<Tape> tape, played; // The one that is written and the one that plays.
    std::string recorded;               // The one that is finished.
    std::string arriving, written;      // Text for the next poll, and of the last one.
    std::optional<Device> interrupting;
    std::array<bool, 256> needed{};     // Keys that an action uses.
    bool virtualTime = true, wanted = false, holding = false, listens = false; // Its own time until a window or poll brings the real one.
    std::unique_ptr<detail::Backend> backend; // Goes first.

    [[nodiscard]] double clock() const;
    void move();
    void exchangeTape();
    friend struct detail::Backend;
    friend class Actions;
};

// ---- Actions ----

// The number of an action or of a set of actions. Any enum of yours works.
struct Id {
    std::uint16_t value = 0;
    constexpr Id() = default;
    constexpr explicit Id(std::uint16_t value) : value(value) {}
    template <class T> requires std::is_enum_v<T> constexpr Id(T value) : value(std::uint16_t(value)) {}
    bool operator==(const Id&) const = default;
};

enum class Type : std::uint8_t {
    button, // Jump, fire, open the menu.
    axis,   // One direction and its opposite: throttle and brake, zoom.
    stick,  // Two directions with a strength: walk, steer a cursor through a menu.
    look,   // Turn a camera. A mouse says how far, a stick how fast, and look() joins them.
};
struct Action {
    Id id;
    std::string name; // In saved controls. Letters, digits, spaces and - _ .
    Type type = Type::button;
    std::vector<Binding> bindings;
    Id set{};            // Sets can be turned on and off together. Set 0 is on from the start.
    bool toggle = false; // One press starts it and the next one ends it. Offer this for everything that is held.
};

// What a player can tune. Copy it into your settings screen.
struct Settings {
    StickShape leftStick, rightStick;
    bool swapSticks = false;
    PressPoints triggers;        // Triggers, and sticks used as buttons.
    float mouseTurn = .001f;     // Radians for each count of the mouse. A full turn is 20 cm at 800 dpi.
    float touchTurn = .004f;     // Radians for each pixel of a finger, or of a mouse that drags.
    glm::vec2 stickTurn{3, 2};   // Radians a second at the edge of the stick, sideways and up.
    float lookCurve = 1.5f;      // For sticks that turn the camera. 1 is even.
    bool invertLookX = false, invertLookY = false;
    float hold = .4f, tap = .2f; // Seconds. A press is a tap up to `tap` and a long press from `hold`.
    float doubleTap = .3f;       // Longest pause between two taps.
    float repeatDelay = .5f, repeatEvery = .1f; // For menus.
    float rumble = 1;            // 0 turns it off. Offer this.
    bool operator==(const Settings&) const = default;
};

namespace detail {
struct Table;
struct Sets;
}

// The actions of one player at one moment. Copy it to keep the moment.
class State {
  public:
    // Buttons.
    [[nodiscard]] bool pressed(Id action) const { return presses(action) > 0; } // Went down since the last update.
    [[nodiscard]] unsigned presses(Id action) const;  // How often. A slow frame can hold two.
    [[nodiscard]] bool down(Id action) const;         // Is held, or was for a moment since the last update.
    [[nodiscard]] bool released(Id action) const;     // The player let go.
    [[nodiscard]] bool cancelled(Id action) const;    // It ended without the player: a menu opened or the pad is gone.
    [[nodiscard]] float heldFor(Id action) const;     // Seconds. 0 when it is up.
    [[nodiscard]] bool longPressed(Id action) const;  // True once, when it has been held for Settings::hold.
    [[nodiscard]] float longPress(Id action) const;   // From 0 to 1 on the way there, to draw a ring that fills.
    [[nodiscard]] bool tapped(Id action) const;       // Let go within Settings::tap.
    [[nodiscard]] bool doubleTapped(Id action) const; // The second of two taps went down.
    [[nodiscard]] bool repeated(Id action) const;     // On the press and then again and again while it is held.
    // True once for a press up to `seconds` ago. Ask while the character can jump, and a jump that was pressed
    // just before landing still counts.
    bool take(Id action, float seconds = .1f);

    // The other types.
    [[nodiscard]] float axis(Id action) const;      // From -1 to 1.
    [[nodiscard]] glm::vec2 stick(Id action) const; // Up to 1 long. Up and right are positive.
    [[nodiscard]] glm::vec2 look(Id action) const;  // Radians since the last update. Right and up are positive.
    // Of an axis since the last update: the notches of a wheel, and `perSecond` for each second at full strength.
    [[nodiscard]] float change(Id action, float perSecond = 5) const;
    // Steps through a menu from a stick: -1, 0 or 1 to the right and up, repeated while it is held.
    [[nodiscard]] glm::ivec2 navigate(Id action) const;

    [[nodiscard]] double now() const { return time; }

  protected:
    struct Claim {
        std::uint16_t action, binding;
    };
    struct Held { // A button that is down.
        Device device;
        Control control;
        double since;
        bool chord; // It belongs to a chord, so nothing else sees it.
        std::vector<Claim> claims;
    };
    struct Analog {
        Device device;
        Control control;
        glm::vec2 value;
    };
    struct Now { // One action.
        std::uint16_t holding = 0, presses = 0, releases = 0, taps = 0, streak = 0;
        bool down = false, cancelled = false, dropped = false, taken = true;
        double pressedAt = -1e9, releasedAt = -1e9;
        float before = 0, finished = 0; // Seconds held at the last update, and in all when it ended.
        glm::vec2 value{0}, amount{0};
        glm::ivec2 way{0}, moved{0};    // For navigate.
        double wayAt = 0;
        bool asleep = false;            // Pushed since before its set was turned on, so it moves no cursor yet.
    };
    std::shared_ptr<detail::Table> table;
    std::shared_ptr<const detail::Sets> sets; // Those of its own moment. A step runs a little behind.
    std::vector<Now> actions;
    std::vector<Held> held;
    std::vector<Analog> analogs, amounts;
    double time = 0, before = 0;
    bool updating = false;

    [[nodiscard]] const Now* find(Id action, Type type, const char* question) const;
    void start(double now);
    void process(const Event& event);
    void finish();
    void cancel(Device device); // Of one device, or of all for a device that is none.
    void keep(std::span<const Device> mine); // And cancel all others.
    void use(std::shared_ptr<const detail::Sets> next);
    void forgetSticks();
    void press(Device device, Control control, double at);
    void release(Device device, Control control, double at);
    void setButton(Device device, Control control, bool down, double at);
    void begin(Now& action, bool toggle, double at);
    void end(Now& action, double at);
    template <class Gone> void end(const Gone& gone);
    void drop(Now& action);
    [[nodiscard]] bool holds(Control control, bool plain = false) const;
    [[nodiscard]] glm::vec2 read(Control control, Type type, bool amount) const;
    [[nodiscard]] glm::vec2 strength(std::size_t action) const;
    friend class Actions;
};

// What the player used last. Show the buttons of this one.
enum class Source : std::uint8_t { keyboard, pad, touch, joystick };
struct Prompt {
    Binding binding;     // Empty when the action has none for this source.
    Source source = Source::keyboard;
    Family family = Family::generic;
    std::string text;    // "Space", "A" or "Cross". Draw your own picture for it where you have one.
};

// A new control that a player chose. See Actions::listen.
struct Change {
    Id action;
    Control from, to;       // Which button, key or stick gave way to which. `from` is empty when one is added.
    Binding before, after;
    std::vector<Id> others; // Actions of the same set that use the new one already.
};

// The actions of one player. The questions of State are answered for the last update.
class Actions : public State {
  public:
    Actions(Devices& devices, std::vector<Action> actions, const Settings& settings = {});
    Actions(const Actions&) = delete;
    Actions& operator=(const Actions&) = delete;

    void update(); // Once a frame, after Devices::poll.
    // For a game that moves in steps of the same length: call it for each step and ask what it returns.
    // Every press reaches exactly one step, at any frame rate. Turn the camera from update() all the same.
    State& step(float seconds);

    // A set that is turned on later is asked first. What it uses, the sets below it do not see. With `only` they see
    // nothing at all, as under a menu. A button that is already down starts nothing in a new set.
    void enable(Id set, bool only = false);
    void disable(Id set);
    [[nodiscard]] bool enabled(Id set) const;

    [[nodiscard]] std::span<const Action> list() const;
    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::optional<Id> action(std::string_view name) const; // From a file or a text.
    void settings(const Settings& settings);
    void toggle(Id action, bool on); // See Action::toggle.
    [[nodiscard]] std::vector<std::string> problems() const; // Questions about actions that are not there or of another type.

    [[nodiscard]] Source source() const { return used; }
    // For the device in use, or for another one where this action has nothing on it.
    [[nodiscard]] Prompt prompt(Id action) const;
    [[nodiscard]] Prompt prompt(Id action, Source source) const;

    // The words for a control, as in a prompt. "" for an empty one.
    [[nodiscard]] std::string text(const Binding& binding) const;

    // Let players choose their controls. After listen() the next key, button or stick that fits is the new one,
    // and nothing else hears it. Escape or the time ends the wait. `slot` counts the controls that the action has
    // for this source, and one more than there are adds one. `part` is the direction of four keys: 0 up, 1 left,
    // 2 down, 3 right. Of a pair it is 0 or 1.
    void listen(Id action, Source source, unsigned slot = 0, unsigned part = 0, float seconds = 8);
    void stopListening();
    [[nodiscard]] float listening() const; // Seconds that are left. 0 when it is over.
    [[nodiscard]] std::optional<Change> heard(); // Once. Look at `others`, ask the player and call bind.
    // The others get the control that became free, so nobody is left without one. With `share` both use the new one.
    bool bind(const Change& change, bool share = false); // False when the action has changed since.
    void bind(Id action, std::vector<Binding> bindings); // All of them. Throws like the constructor.
    void reset(Id action); // To what the game made.
    void reset();          // All controls and toggles. The settings stay.
    [[nodiscard]] std::vector<Id> without(Source source) const; // Actions that this source cannot reach.

    // The player's changes and settings as text. Keep it where your game keeps its files. Loading starts from what
    // the game made and returns what could not be used. When the text is no saved controls, nothing changes.
    [[nodiscard]] std::string save() const;
    std::vector<std::string> load(std::string_view saved);

    void rumble(Rumble effect); // On the pad that the player uses, as strong as the settings allow.

    // For several players. The first call limits this one to the devices that it owns.
    void own(Device device);
    void disown(Device device);

  private:
    Devices& devices;
    std::optional<std::vector<Device>> mine;
    State steps;
    struct Pending {
        Event event;
        std::shared_ptr<const detail::Sets> sets; // As they were when it happened.
    };
    std::vector<Pending> pending;
    bool stepping = false;
    double stepLength = 0;
    Source used = Source::keyboard, wanted = Source::keyboard;
    Device usedDevice{}, wantedDevice{};
    double switched = -1e9;
    std::uint64_t seen = UINT64_MAX; // The poll that the last update read.

    void notice(const Event& event);
    void turn(Id set, bool on, bool only);
    void hand(double now); // What waits, to the steps.
    struct Wait {
        Id action;
        Source source;
        unsigned slot, part;
        double until;
        std::vector<Analog> rest; // Where triggers and sticks were at first.
        float wheel = 0;
    };
    std::optional<Wait> waiting;
    std::optional<Change> chosen;
    void hear(const Event& event);
    void rebuilt(); // The controls are others now.
    [[nodiscard]] std::string text(const Binding& binding, Family family) const;
    [[nodiscard]] std::size_t index(Id action, const char* question) const; // Or as many as there are.
};
} // namespace engine::input
