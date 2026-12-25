#pragma once
// What Devices asks of a platform. See input-web.cpp and input-windows.cpp.
#include "input.hpp"

#include <array>

namespace engine::input::detail {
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
    virtual void poll() = 0; // Post what happened.
    virtual void capture(bool) {}
    virtual void rumble(Device, const Rumble&) {} // Zero seconds stops it.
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
// What a pad holds. Its reader says everything at every poll, and only changes are passed on.
class Held {
    struct Entry {
        glm::vec2 value{0};
        bool skip = false;
    };
    std::array<Entry, 64> entries{};
    bool returning = false;

  public:
    // The player looks at another window. What they hold when they come back starts nothing here until it has
    // been let go. A stick goes on at once.
    void away() {
        entries = {};
        returning = true;
    }
    void back() { returning = false; } // After the first full reading.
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

// Null where there is no window to listen to.
std::unique_ptr<Backend> openBackend(Devices& devices, const Window& window);
} // namespace engine::input::detail
