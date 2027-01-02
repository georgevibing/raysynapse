#pragma once
// Action-based input. Actions map keys, mouse, gamepads and touch to what the game reacts to, and apply dead zones,
// response curves and press timing.
//
//     enum class Do { move, look, jump, pause };
//
//     raysynapse::input::Devices devices({.window = handle});
//     raysynapse::input::Actions input(devices, {
//         {Do::move, "move", Type::stick, {wasd, Pad::leftStick, Touch::stick}},
//         {Do::look, "look", Type::look, {Mouse::move, Pad::rightStick, Touch::look}},
//         {Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap}},
//     });
//
//     devices.poll();  // Once per frame.
//     input.update();
//     if (input.pressed(Do::jump)) ...
//     const glm::vec2 way = input.stick(Do::move), turn = input.look(Do::look); // `turn` is in radians.
//
// Invalid definitions throw in the constructor of Actions and in Actions::bind, and name the action. Queries do not
// throw.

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

namespace raysynapse::input {
// ---- Devices ----

// Handle of a device. It stays invalid after the device was disconnected.
struct Device {
    std::uint32_t slot = UINT32_MAX, version = 0;
    bool operator==(const Device&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; }
};
enum class DeviceKind : std::uint8_t { keyboard, mouse, touch, pad, joystick };
// Labels printed on the buttons.
enum class Family : std::uint8_t { generic, xbox, playstation, nintendo, steam };
struct DeviceInfo {
    DeviceKind kind = DeviceKind::pad;
    Family family = Family::generic;
    std::string name;
    std::uint16_t vendor = 0, product = 0; // USB IDs, or 0 when unknown.
    bool rumble = false, triggerRumble = false, motion = false, wireless = false; // Capabilities.
    float battery = -1; // 0 to 1, or -1 when unknown.
    Device id{};        // Set by Devices.
    bool operator==(const DeviceInfo&) const = default;
};

struct Event {
    enum class Type : std::uint8_t {
        control,   // The value of `control` changed, or, for a relative control, `value` is the distance moved.
        connected, // `device` is new.
        lost,      // `device` was disconnected. Its controls are released.
        focusLost, // The window lost the focus. All controls are released.
    };
    Type type = Type::control;
    double time = 0; // Seconds on the clock of Devices.
    Device device{};
    Control control{};
    glm::vec2 value{0}; // Buttons, triggers and axes use x. Up and right are positive.
};

// The window to read from. Only the member for the current platform is used.
struct Window {
    void* window = nullptr;        // Windows: the HWND.
    std::string canvas = "#view";  // Browser: a CSS selector.
    bool directPads = true;        // Windows: reads PlayStation and Switch gamepads directly when Steam does not provide them.
};
// A finger or a pen in contact with the picture.
struct Contact {
    std::uint32_t id = 0;
    glm::vec2 at{0};    // Pixels from the top left corner of the picture.
    float pressure = 0; // 0 to 1, or 0 when the screen does not report it.
    bool pen = false;
};
struct Rumble {
    float low = 0, high = 0;                 // Low-frequency and high-frequency motor, 0 to 1.
    float leftTrigger = 0, rightTrigger = 0; // Used only with DeviceInfo::triggerRumble.
    float seconds = .1f;
    bool operator==(const Rumble&) const = default;
};

namespace detail {
struct Backend;
}

// The connected devices and the events since the last frame. Applications with their own window code, tests and replays
// can connect devices and post events themselves.
class Devices {
  public:
    Devices(); // No platform devices. Use connect() and post().
    explicit Devices(const Window& window);
    ~Devices();
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;

    void poll();                  // Call once per frame before Actions::update. Uses the system clock.
    void advance(double seconds); // Alternative to poll() with a given time step, for tests and replays.
    [[nodiscard]] double now() const { return time; } // Time of the last poll() or advance(), s.
    [[nodiscard]] std::span<const Event> events() const { return current; } // Events since the previous poll() or advance().

    [[nodiscard]] std::span<const DeviceInfo> list() const { return infos; } // Connected devices.
    [[nodiscard]] const DeviceInfo* find(Device device) const;
    [[nodiscard]] Device keyboard() const { return infos[0].id; } // Keyboard, mouse and touch always exist.
    [[nodiscard]] Device mouse() const { return infos[1].id; }
    [[nodiscard]] Device touch() const { return infos[2].id; }

    Device connect(DeviceInfo info);
    void disconnect(Device device);
    // Without `at` the event happens now. Buttons and keys have the value 1 or 0. Repeated presses of a held key are
    // ignored.
    void post(Device device, Control control, glm::vec2 value, std::optional<double> at = {});
    void post(Device device, Control control, float value, std::optional<double> at = {}) { post(device, control, glm::vec2(value, 0), at); }
    void focusLost();

    // Captures the mouse for camera control: the pointer is hidden and its motion is unbounded. Browsers start the
    // capture at the next click. Escape or a loss of focus can end it at any time, in which case captured() returns
    // false.
    void capture(bool on);
    [[nodiscard]] bool captured() const { return holding; }
    // Position of the pointer, pixels from the top left. Empty while captured or outside of the window.
    [[nodiscard]] std::optional<glm::vec2> pointer() const { return holding ? std::nullopt : pointerAt; }
    [[nodiscard]] std::span<const Contact> contacts() const { return contactList; }

    // Simultaneous effects combine by maximum. They end after their duration and when the window loses the focus. Of more
    // than 32 the weakest is dropped.
    void rumble(Device device, Rumble effect);
    void stopRumble();

    // The device whose button or key was pressed since the last frame. Used to let additional players join.
    [[nodiscard]] std::optional<Device> pressed() const;

    // Records all events as text and plays them back, for tests, demos and bug reports. Keys that no action uses are
    // not recorded. During playback the events of real devices are ignored. The recording is kept in memory and ends by
    // itself when it is longer than `limit` bytes.
    void record(bool on, std::size_t limit = 256u << 20);
    [[nodiscard]] bool recordingFull() const { return full; } // The last recording ended at its limit. What was recorded can be played.
    [[nodiscard]] std::string recording() const; // The recording since record(true), up to record(false) or now.
    bool play(std::string_view recording);       // Returns false, without any change, when the text is not a valid recording.
    void stop();                                 // Ends the playback.
    [[nodiscard]] bool playing() const { return bool(played); }
    // The real device whose button was pressed during playback since the last frame. Use it to end a demo with stop().
    [[nodiscard]] std::optional<Device> interrupted() const { return interrupting; }

    // Text input, for names and consoles. typed() is the UTF-8 text since the last poll in the keyboard layout of the
    // user, with "\b" for backspace and "\n" for Enter. Held keys repeat. events() continues to report the keys.
    // Browser shortcuts with Ctrl and Cmd keep working. No on-screen keyboard is opened.
    void write(bool on);
    [[nodiscard]] bool writing() const { return listens; }
    [[nodiscard]] std::string_view typed() const { return written; }

    // Prevents the default action of the browser for a control, such as F1. Actions do this for their own controls.
    void use(Control control);

    // The label of a key in the keyboard layout of the user, when the system provides it. Key::w is "Z" on a French
    // keyboard.
    [[nodiscard]] std::string label(Key key) const;

  private:
    struct Motor {
        Device device;
        std::vector<std::pair<Rumble, double>> effects; // With their end times.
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
    std::shared_ptr<Tape> tape, played; // The recording in progress, and the one that is playing.
    std::string recorded;               // The last finished recording.
    bool full = false;                  // It ended at its limit.
    float tapSeconds = .3f, tapPixels = 10; // Limits of Touch::tap. From the settings of the player who uses the touchscreen.
    std::string arriving, written;      // Text for the next poll, and text of the last one.
    std::optional<Device> interrupting;
    std::array<bool, 256> needed{};     // Keys used by an action.
    bool virtualTime = true, wanted = false, holding = false, listens = false; // The time is virtual until a window or poll() provides the real one.
    std::unique_ptr<detail::Backend> backend; // Last member, so that it is destroyed first.

    [[nodiscard]] double clock() const;
    void move();
    void exchangeTape();
    friend struct detail::Backend;
    friend class Actions;
};

// ---- Actions ----

// Identifier of an action or a set. Converts from any enum.
struct Id {
    std::uint16_t value = 0;
    constexpr Id() = default;
    constexpr explicit Id(std::uint16_t value) : value(value) {}
    template <class T> requires std::is_enum_v<T> constexpr Id(T value) : value(std::uint16_t(value)) {}
    bool operator==(const Id&) const = default;
};

enum class Type : std::uint8_t {
    button, // For jump, fire or a menu.
    axis,   // One dimension with a sign, for throttle and brake or zoom.
    stick,  // Two dimensions with a magnitude up to 1, for movement and menu navigation.
    look,   // Camera rotation. look() combines the distance of a mouse with the speed of a stick.
};
struct Action {
    Id id;
    std::string name; // Identifier in saved controls. Letters, digits, spaces and - _ .
    Type type = Type::button;
    std::vector<Binding> bindings;
    Id set{};            // Actions of a set are enabled together. Set 0 is enabled initially.
    bool toggle = false; // A press turns the action on and the next press turns it off. Useful as an accessibility option for held actions.
};

// User preferences. Can be edited by a settings screen.
struct Settings {
    StickShape leftStick, rightStick;
    bool swapSticks = false;
    PressPoints triggers;        // Press and release points of triggers, and of sticks used as buttons.
    float mouseTurn = .001f;     // Radians per mouse count. A full turn is 20 cm at 800 dpi.
    float touchTurn = .004f;     // Radians per pixel of a touch or of a mouse drag.
    glm::vec2 stickTurn{3, 2};   // Radians per second at full deflection, horizontal and vertical.
    float lookCurve = 1.5f;      // Factor on StickShape::curve for sticks that turn the camera.
    bool invertLookX = false, invertLookY = false;
    float hold = .4f, tap = .2f; // Seconds. A press up to `tap` is a tap, and from `hold` a long press.
    float doubleTap = .3f;       // Maximum time between two taps, s.
    float touchTap = .3f;        // Maximum duration of a touch that counts as Touch::tap, s.
    float touchMove = 10;        // Maximum movement of a finger during Touch::tap, in pixels at a display scale of 100 %.
    float repeatDelay = .5f, repeatEvery = .1f; // Seconds, for repeated() and navigate().
    float rumble = 1;            // Factor on the strength. 0 turns it off.
    bool operator==(const Settings&) const = default;
};

namespace detail {
struct Table;
struct Sets;
}

// The state of the actions of one player at one moment. Copyable.
class State {
  public:
    // Buttons.
    [[nodiscard]] bool pressed(Id action) const { return presses(action) > 0; } // Pressed since the last update.
    [[nodiscard]] unsigned presses(Id action) const;  // Number of presses since the last update.
    [[nodiscard]] bool down(Id action) const;         // Held now, or at any time since the last update.
    [[nodiscard]] bool released(Id action) const;     // Released by the user.
    [[nodiscard]] bool cancelled(Id action) const;    // Ended for another reason, for example because its set was disabled or the device was disconnected.
    [[nodiscard]] float heldFor(Id action) const;     // Seconds, or 0 when released.
    [[nodiscard]] bool longPressed(Id action) const;  // True once, when it was held for Settings::hold.
    [[nodiscard]] float longPress(Id action) const;   // Progress towards a long press, 0 to 1.
    [[nodiscard]] bool tapped(Id action) const;       // Released within Settings::tap.
    [[nodiscard]] bool doubleTapped(Id action) const; // Pressed for the second of two taps.
    [[nodiscard]] bool repeated(Id action) const;     // True on the press and then at the repeat rate while held.
    // Returns true once for a press within the last `seconds`. Used to accept a jump that was pressed shortly before
    // landing.
    bool take(Id action, float seconds = .1f);

    // ---- Axes, sticks and camera ----
    [[nodiscard]] float axis(Id action) const;      // -1 to 1.
    [[nodiscard]] glm::vec2 stick(Id action) const; // Magnitude up to 1. Up and right are positive.
    [[nodiscard]] glm::vec2 look(Id action) const;  // Radians since the last update. Right and up are positive.
    // Amount since the last update: the notches of a wheel plus `perSecond` times the time for a held control.
    [[nodiscard]] float change(Id action, float perSecond = 5) const;
    // Menu navigation with a stick: -1, 0 or 1 to the right and up, repeated while held.
    [[nodiscard]] glm::ivec2 navigate(Id action) const;

    [[nodiscard]] double now() const { return time; }

  protected:
    struct Claim {
        std::uint16_t action, binding;
    };
    struct Held { // A pressed button.
        Device device;
        Control control;
        double since;
        bool chord; // Part of a chord. Other bindings ignore it.
        std::vector<Claim> claims;
    };
    struct Analog {
        Device device;
        Control control;
        glm::vec2 value;
    };
    struct Now { // State of one action.
        std::uint16_t holding = 0, presses = 0, releases = 0, taps = 0, streak = 0;
        bool down = false, cancelled = false, dropped = false, taken = true;
        double pressedAt = -1e9, releasedAt = -1e9;
        float before = 0, finished = 0; // Duration at the last update, and total duration at the release.
        glm::vec2 value{0}, amount{0};
        glm::ivec2 way{0}, moved{0};    // For navigate().
        double wayAt = 0;
        bool asleep = false;            // Held since before its set was enabled. Does not navigate until it is released.
    };
    std::shared_ptr<detail::Table> table;
    std::shared_ptr<const detail::Sets> sets; // The enabled sets at this moment. The steps can lag behind the frame.
    std::vector<Now> actions;
    std::vector<Held> held;
    std::vector<Analog> analogs, amounts;
    double time = 0, before = 0;
    bool updating = false;

    [[nodiscard]] const Now* find(Id action, Type type, const char* question) const;
    void start(double now);
    void process(const Event& event);
    void finish();
    void cancel(Device device); // Cancels the controls of one device, or of all for an empty one.
    void keep(std::span<const Device> mine); // Cancels the controls of all other devices.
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

// The type of device used last. Shows which prompts to display.
enum class Source : std::uint8_t { keyboard, pad, touch, joystick };
struct Prompt {
    Binding binding;     // Empty when the action has no binding for this source.
    Source source = Source::keyboard;
    Family family = Family::generic;
    std::string text;    // "Space", "A" or "Cross". Applications can show an icon instead.
};

// The result of rebinding. See Actions::listen.
struct Change {
    Id action;
    Control from, to;       // The replaced and the new control. `from` is empty when a binding is added.
    Binding before, after;
    std::vector<Id> others; // Actions of the same set that already use the control.
};

// The actions of one player. The queries of State refer to the last update.
class Actions : public State {
  public:
    Actions(Devices& devices, std::vector<Action> actions, const Settings& settings = {});
    Actions(const Actions&) = delete;
    Actions& operator=(const Actions&) = delete;

    void update(); // Once per frame, after Devices::poll.
    // For a fixed time step: call it for each step and query the returned state. Each press is reported by exactly one
    // step, independent of the frame rate. Use update() for the camera.
    State& step(float seconds);

    // The set enabled last has the highest priority. Controls it uses are hidden from the lower sets. With `only`, all
    // controls are hidden from them, as for a modal menu. A button that is already held does not trigger actions of a
    // newly enabled set.
    void enable(Id set, bool only = false);
    void disable(Id set);
    [[nodiscard]] bool enabled(Id set) const;

    [[nodiscard]] std::span<const Action> list() const;
    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::optional<Id> action(std::string_view name) const; // Finds an action by its name.
    void settings(const Settings& settings);
    void toggle(Id action, bool on); // Changes Action::toggle of an action and releases it.
    [[nodiscard]] std::vector<std::string> problems() const; // Queries for unknown actions or with the wrong type.

    [[nodiscard]] Source source() const { return used; }
    // For the current source, or for another one when the action has no binding for it.
    [[nodiscard]] Prompt prompt(Id action) const;
    [[nodiscard]] Prompt prompt(Id action, Source source) const;

    // Display name of a control, empty for an empty one.
    [[nodiscard]] std::string text(const Binding& binding) const;

    // Interactive rebinding. After listen() the next suitable key, button or stick is captured and hidden from all
    // actions. Escape or the timeout cancels. `slot` is the index among the bindings of the action for this source; one
    // past the last adds a binding. `part` selects a control of a composite binding: 0 up, 1 left, 2 down, 3 right, or
    // 0 and 1 of a pair.
    void listen(Id action, Source source, unsigned slot = 0, unsigned part = 0, float seconds = 8);
    void stopListening();
    [[nodiscard]] float listening() const; // Seconds left, or 0 when it is not listening.
    [[nodiscard]] std::optional<Change> heard(); // Returns the result once. Check `others`, then call bind().
    // Conflicting actions receive the replaced control, so that they keep a binding. With `share` both use the new one.
    bool bind(const Change& change, bool share = false); // Returns false when the action has changed since listen().
    void bind(Id action, std::vector<Binding> bindings); // Replaces all bindings. Throws like the constructor.
    void reset(Id action); // Restores the default bindings.
    void reset();          // Restores all bindings and toggles. The settings do not change.
    [[nodiscard]] std::vector<Id> without(Source source) const; // Actions without a binding for this source.

    // Serializes the changes of the user and the settings as text. load() applies them to the defaults and returns the
    // entries that could not be used. Invalid text changes nothing.
    [[nodiscard]] std::string save() const;
    std::vector<std::string> load(std::string_view saved);

    void rumble(Rumble effect); // On the current gamepad, scaled by Settings::rumble.

    // For local multiplayer. Restricts this object to the given devices. Without a call it uses all.
    void own(Device device);
    void disown(Device device);

  private:
    Devices& devices;
    std::optional<std::vector<Device>> mine;
    State steps;
    struct Pending {
        Event event;
        std::shared_ptr<const detail::Sets> sets; // The enabled sets at the time of the event.
    };
    std::vector<Pending> pending;
    bool stepping = false;
    double stepLength = 0;
    Source used = Source::keyboard, wanted = Source::keyboard;
    Device usedDevice{}, wantedDevice{};
    double switched = -1e9;
    std::uint64_t seen = UINT64_MAX; // Number of the poll that the last update processed.

    void notice(const Event& event);
    void turn(Id set, bool on, bool only);
    void hand(double now); // Passes the pending events to the steps.
    struct Wait {
        Id action;
        Source source;
        unsigned slot, part;
        double until;
        std::vector<Analog> rest; // Initial values of triggers and sticks.
        float wheel = 0;
    };
    std::optional<Wait> waiting;
    std::optional<Change> chosen;
    void hear(const Event& event);
    void rebuilt(); // Called after the bindings changed.
    [[nodiscard]] std::string text(const Binding& binding, Family family) const;
    [[nodiscard]] std::size_t index(Id action, const char* question) const; // Returns the number of actions when it is not found.
};
} // namespace raysynapse::input
