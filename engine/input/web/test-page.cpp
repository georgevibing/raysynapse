// A page that is played with, for page.test.mjs. It counts what the actions said.
#include "../input.hpp"

#include <emscripten.h>

#include <array>
#include <string>

namespace {
using namespace engine::input;
enum class Do { move, look, jump, fire, zoom, pause, crouch, save, alt, count };
Devices* devices;
Actions* input;
struct Count {
    unsigned pressed = 0, released = 0, cancelled = 0;
};
std::array<Count, std::size_t(Do::count)> counts;
glm::vec2 turned{0};
float zoomed = 0;

std::string pair(glm::vec2 v) { return "[" + std::to_string(v.x) + "," + std::to_string(v.y) + "]"; }
} // namespace

extern "C" {
std::string written;
EMSCRIPTEN_KEEPALIVE void frame() {
    devices->poll();
    written += devices->typed();
    input->update();
    for (const auto action : {Do::jump, Do::fire, Do::pause, Do::crouch, Do::save, Do::alt}) {
        auto& count = counts[std::size_t(action)];
        count.pressed += input->presses(action), count.released += input->released(action), count.cancelled += input->cancelled(action);
    }
    turned += input->look(Do::look);
    zoomed += input->change(Do::zoom);
}
EMSCRIPTEN_KEEPALIVE void capture(int on) { devices->capture(on != 0); }
EMSCRIPTEN_KEEPALIVE void write(int on) { devices->write(on != 0), written.clear(); }
EMSCRIPTEN_KEEPALIVE const char* typed() { return written.c_str(); }
EMSCRIPTEN_KEEPALIVE void rumble(float low, float high, float trigger, float seconds) { input->rumble({low, high, trigger, 0, seconds}); }
EMSCRIPTEN_KEEPALIVE void leavePage() {
    delete input, delete devices;
    input = nullptr, devices = nullptr;
}
EMSCRIPTEN_KEEPALIVE const char* json() {
    static std::string text;
    text = "{";
    for (const auto& action : input->list())
        if (action.type == Type::button) {
            const auto& count = counts[action.id.value];
            text += "\"" + action.name + "\":[" + std::to_string(count.pressed) + "," + std::to_string(count.released) + "," +
                    std::to_string(count.cancelled) + "," + (input->down(action.id) ? "1" : "0") + "],";
        }
    text += "\"move\":" + pair(input->stick(Do::move)) + ",\"turned\":" + pair(turned) + ",\"zoomed\":" + std::to_string(zoomed) +
            ",\"source\":" + std::to_string(int(input->source())) + ",\"prompt\":\"" + input->prompt(Do::jump).text + "\",\"forward\":\"" +
            devices->label(Key::w) + "\",\"captured\":" + (devices->captured() ? "true" : "false");
    if (const auto at = devices->pointer())
        text += ",\"pointer\":" + pair(*at);
    text += ",\"contacts\":[";
    for (const auto& contact : devices->contacts())
        text += (text.back() == '[' ? "" : ",") + pair(contact.at);
    text += "],\"devices\":[";
    for (const auto& device : devices->list())
        if (device.kind >= DeviceKind::pad)
            text += std::string(text.back() == '[' ? "" : ",") + "{\"name\":\"" + device.name + "\",\"kind\":" + std::to_string(int(device.kind)) +
                    ",\"family\":" + std::to_string(int(device.family)) + ",\"vendor\":" + std::to_string(device.vendor) + ",\"product\":" +
                    std::to_string(device.product) + ",\"rumble\":" + (device.rumble ? "true" : "false") + "}";
    text += "]}";
    return text.c_str();
}
}

int main() {
    devices = new Devices({.canvas = "#canvas"});
    input = new Actions(*devices, {{Do::move, "move", Type::stick, {wasd, dpad, Pad::leftStick, Touch::stick}},
                                   {Do::look, "look", Type::look, {Mouse::move, Mouse::drag, Pad::rightStick, Touch::look}},
                                   {Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap, Touch::button1}},
                                   {Do::fire, "fire", Type::button, {Mouse::left, Pad::rightTrigger}},
                                   {Do::zoom, "zoom", Type::axis, {Mouse::wheel}},
                                   {Do::pause, "pause", Type::button, {Key::escape, Pad::start}},
                                   {Do::crouch, "crouch", Type::button, {Key::leftControl, Pad::east}},
                                   {Do::save, "save", Type::button, {chord(Key::leftMeta, Key::k), Pad::touchpad}},
                                   {Do::alt, "alt", Type::button, {Key::rightAlt, Mouse::back, joystickButton(2)}}});
}
