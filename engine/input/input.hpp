#pragma once
// Ask for "jump", not for the space bar. Actions turn keys, mouse, gamepads and touch into what the player
// wants to do, with the feel of the sticks and the timing of presses taken care of.
//
//     enum class Do { move, look, jump, pause };
//
//     engine::input::Devices devices;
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

// What is plugged in, and what happened since the last frame. A game with its own window code, a test or a
// replay adds devices and events itself.
class Devices {
  public:
    Devices();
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

  private:
    std::vector<DeviceInfo> infos;
    std::vector<Event> incoming, current;
    double time = 0, begin = 0;
    std::uint32_t slots = 0;
    bool virtualTime = false;

    [[nodiscard]] double clock() const;
    void move();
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
    float touchTurn = .004f;     // Radians for each pixel of a finger.
    glm::vec2 stickTurn{3, 2};   // Radians a second at the edge of the stick, sideways and up.
    float lookCurve = 1.5f;      // For sticks that turn the camera. 1 is even.
    bool invertLookX = false, invertLookY = false;
    float hold = .4f, tap = .2f; // Seconds. A press is a tap up to `tap` and a long press from `hold`.
    float doubleTap = .3f;       // Longest pause between two taps.
    float repeatDelay = .5f, repeatEvery = .1f; // For menus.
    bool operator==(const Settings&) const = default;
};

namespace detail {
struct Table;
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
    };
    std::shared_ptr<detail::Table> table;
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
    void refresh();             // Sets or bindings changed.
    void forgetSticks();
    void press(Device device, Control control, double at);
    void release(Device device, Control control, double at);
    void setButton(Device device, Control control, bool down, double at);
    void begin(Now& action, bool toggle, double at);
    void end(Now& action, double at);
    void drop(Now& action);
    [[nodiscard]] bool holds(Control control, bool plain = false) const;
    [[nodiscard]] glm::vec2 read(Control control, Type type, bool amount) const;
    friend class Actions;
};

// What the player used last. Show the buttons of this one.
enum class Source : std::uint8_t { keyboard, pad, touch, joystick };
struct Prompt {
    Binding binding;     // Empty when the action has none for this source.
    Family family = Family::generic;
    std::string text;    // "Space", "A" or "Cross". Draw your own picture for it where you have one.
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
    void settings(const Settings& settings);
    void toggle(Id action, bool on); // See Action::toggle.
    [[nodiscard]] std::vector<std::string> problems() const; // Questions about actions that are not there or of another type.

    [[nodiscard]] Source source() const { return used; }
    [[nodiscard]] Prompt prompt(Id action) const { return prompt(action, used); }
    [[nodiscard]] Prompt prompt(Id action, Source source) const;

    // For several players. The first call limits this one to the devices that it owns.
    void own(Device device);
    void disown(Device device);

  private:
    Devices& devices;
    std::optional<std::vector<Device>> mine;
    State steps;
    std::vector<Event> pending;
    bool stepping = false;
    Source used = Source::keyboard, wanted = Source::keyboard;
    Device usedDevice{}, wantedDevice{};
    double switched = -1e9;

    void notice(const Event& event);
};
} // namespace engine::input
