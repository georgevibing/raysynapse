#pragma once
// Platform interface of Devices. Implemented by input-web.cpp and input-windows.cpp.
#include "input.hpp"

#include <array>

namespace raysynapse::input::detail {
inline void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80)
        out += char(c);
    else if (c < 0x800)
        out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
    else if (c < 0x10000)
        out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
    else
        out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 63)), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
}
struct Backend {
    Devices& devices;
    explicit Backend(Devices& devices) : devices(devices) {}
    virtual ~Backend() = default;
    static void attach(Devices& devices, std::unique_ptr<Backend> backend) { devices.backend = std::move(backend); } // For tests.
    virtual void poll() = 0; // Posts the events since the last call.
    virtual void capture(bool) {}
    virtual void rumble(Device, const Rumble&) {} // A duration of 0 stops the motors.
    virtual void use(Control) {}
    virtual void write(bool) {}

  protected:
    [[nodiscard]] double clock() const { return devices.clock(); }
    [[nodiscard]] double lastPoll() const { return devices.time; }
    void captured(bool on) { devices.holding = on; }
    void battery(Device device, float left) {
        for (auto& info : devices.infos)
            if (info.id == device)
                info.battery = left;
    }
    void pointer(std::optional<glm::vec2> at) { devices.pointerAt = at; }
    // Reports that a finger was lifted after this time and movement in pixels. A short touch without motion is a tap.
    void lifted(double seconds, float moved, double at) {
        if (seconds <= double(devices.tapSeconds) && moved <= devices.tapPixels)
            devices.post(devices.touch(), Touch::tap, 1, at), devices.post(devices.touch(), Touch::tap, 0.f, at);
    }
    void typed(char32_t letter) {
        if (devices.listens && devices.arriving.size() < 4096)
            appendUtf8(devices.arriving, letter);
    }
    void label(Key key, std::string text) {
        std::erase_if(devices.labels, [&](const auto& label) { return label.first == key; });
        devices.labels.emplace_back(key, std::move(text));
    }
    [[nodiscard]] std::vector<Contact>& contacts() { return devices.contactList; }
};
// Tracks the reported values of a gamepad. The reader passes the complete state at every poll and only changes are
// posted.
class Held {
    struct Entry {
        glm::vec2 value{0};
        bool skip = false;
    };
    std::array<Entry, 64> entries{};
    bool returning = false;

  public:
    // The window lost the focus. Buttons that are held when it returns are ignored until they are released. Sticks are
    // reported immediately.
    void away() {
        entries = {};
        returning = true;
    }
    void back() { returning = false; } // Called after the first complete state.
    void say(Devices& devices, Device device, Pad control, glm::vec2 value, double at) {
        auto& entry = entries[std::size_t(control)];
        const bool stick = control == Pad::leftStick || control == Pad::rightStick;
        if (returning && !stick && value.x > .3f)
            entry.skip = true;
        if (entry.skip) {
            entry.skip = value.x > .3f;
            return;
        }
        if (value != entry.value)
            devices.post(device, control, entry.value = value, at);
    }
};

// Returns null when there is no window.
std::unique_ptr<Backend> openBackend(Devices& devices, const Window& window);
} // namespace raysynapse::input::detail
