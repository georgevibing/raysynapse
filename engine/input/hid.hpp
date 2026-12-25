#pragma once
// The gamepads of PlayStation and Nintendo speak their own languages. This is what their bytes mean, without any call
// to a system, so every computer can test it. For the files of this module only.
#include "input.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::input::detail::hid {
using Bytes = std::span<const std::uint8_t>;
enum class Model : std::uint8_t { dualShock4, dualSense, dualSenseEdge, switchPro };
struct Known {
    Model model;
    std::uint16_t vendor, product;
    Family family;
    const char* name;
};
[[nodiscard]] const Known* find(std::uint16_t vendor, std::uint16_t product);

// Vendor and product out of the name that Windows gives a device, by cable or by Bluetooth.
[[nodiscard]] std::optional<std::pair<std::uint16_t, std::uint16_t>> numbers(std::string_view path);
// Whether a list such as "0x054c/0x0ce6,0x057e/0x2009" has it. Steam names the pads there that it passes on itself.
[[nodiscard]] bool listed(std::string_view list, std::uint16_t vendor, std::uint16_t product);

// Who is behind a pad of Steam, from the file that it writes for games. "[slot 0]", then lines like "VID=0x054c".
struct Real {
    std::uint16_t vendor = 0, product = 0;
    std::string name;
};
[[nodiscard]] std::optional<Real> steamPad(std::string_view file, std::uint32_t slot);

// All that a pad holds at one moment.
struct Reading {
    std::uint32_t buttons = 0; // One bit for each Pad.
    glm::vec2 left{0}, right{0};
    float leftTrigger = 0, rightTrigger = 0;
    float battery = -1;
    bool operator==(const Reading&) const = default;
};
// Where the sticks of a Switch pad rest and end, as its memory says.
struct Calibration {
    struct Axis {
        float low = 1500, middle = 2048, high = 1500; // How far it goes down and up from the middle.
    };
    std::array<Axis, 4> axes; // Left x and y, right x and y.
};
constexpr std::uint32_t leftStickMade = 0x603D, rightStickMade = 0x6046, leftStickOwn = 0x8010, rightStickOwn = 0x801B;
bool calibrate(Calibration& calibration, std::uint32_t address, Bytes data);

// Nothing when these bytes say nothing about buttons.
[[nodiscard]] std::optional<Reading> read(Model model, bool cable, Bytes report, const Calibration& calibration = {});
// The bytes that turn the motors. `count` goes up with each. `newer` is a DualSense with later firmware.
[[nodiscard]] std::vector<std::uint8_t> motors(Model model, bool cable, unsigned count, float low, float high, bool newer);
// A question or an order to a Switch pad.
[[nodiscard]] std::vector<std::uint8_t> order(unsigned count, std::uint8_t what, Bytes with);

[[nodiscard]] std::uint32_t checksum(std::uint8_t first, Bytes data); // CRC-32, as Bluetooth reports end with it.
} // namespace engine::input::detail::hid
