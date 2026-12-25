#pragma once
// What Devices asks of a platform. See input-web.cpp and input-windows.cpp.
#include "input.hpp"

namespace engine::input::detail {
struct Backend {
    Devices& devices;
    explicit Backend(Devices& devices) : devices(devices) {}
    virtual ~Backend() = default;
    virtual void poll() = 0; // Post what happened.
    virtual void capture(bool) {}
    virtual void rumble(Device, const Rumble&) {} // Zero seconds stops it.
    virtual void use(Control) {}

  protected:
    [[nodiscard]] double clock() const { return devices.clock(); }
    [[nodiscard]] double lastPoll() const { return devices.time; }
    void captured(bool on) { devices.holding = on; }
    void pointer(std::optional<glm::vec2> at) { devices.pointerAt = at; }
    void label(Key key, std::string text) {
        std::erase_if(devices.labels, [&](const auto& label) { return label.first == key; });
        devices.labels.emplace_back(key, std::move(text));
    }
    [[nodiscard]] std::vector<Contact>& contacts() { return devices.contactList; }
};
// Null where there is no window to listen to.
std::unique_ptr<Backend> openBackend(Devices& devices, const Window& window);
} // namespace engine::input::detail
