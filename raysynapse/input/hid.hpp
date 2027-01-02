#pragma once
// Report formats of PlayStation and Nintendo gamepads. Pure functions without system calls, so that they can be tested
// on every platform. Internal to this module.
#include "input.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::input::detail::hid {
using Bytes = std::span<const std::uint8_t>;
enum class Model : std::uint8_t { dualShock4, dualSense, dualSenseEdge, switchPro };
struct Known {
    Model model;
    std::uint16_t vendor, product;
    Family family;
    const char* name;
};
[[nodiscard]] const Known* find(std::uint16_t vendor, std::uint16_t product);

// Extracts the vendor and product ID from a Windows device path, for USB and Bluetooth.
[[nodiscard]] std::optional<std::pair<std::uint16_t, std::uint16_t>> numbers(std::string_view path);
// True when a list such as "0x054c/0x0ce6,0x057e/0x2009" contains the device. Steam lists the gamepads that it emulates
// this way.
[[nodiscard]] bool listed(std::string_view list, std::uint16_t vendor, std::uint16_t product);

// Finds the physical gamepad behind an emulated one in Steam's device file: "[slot 0]", followed by lines such as
// "VID=0x054c".
struct Real {
    std::uint16_t vendor = 0, product = 0;
    std::string name;
};
[[nodiscard]] std::optional<Real> steamPad(std::string_view file, std::uint32_t slot);

// Complete state of a gamepad.
struct Reading {
    std::uint32_t buttons = 0; // One bit per Pad.
    glm::vec2 left{0}, right{0};
    float leftTrigger = 0, rightTrigger = 0;
    float battery = -1;
    bool operator==(const Reading&) const = default;
};
// Stick calibration from the memory of a Switch gamepad.
struct Calibration {
    struct Axis {
        float low = 1500, middle = 2048, high = 1500; // Distance from the centre to each end, and the centre.
    };
    std::array<Axis, 4> axes; // Left x and y, right x and y.
};
constexpr std::uint32_t leftStickMade = 0x603D, rightStickMade = 0x6046, leftStickOwn = 0x8010, rightStickOwn = 0x801B;
bool calibrate(Calibration& calibration, std::uint32_t address, Bytes data);

// Empty when the report contains no button state.
[[nodiscard]] std::optional<Reading> read(Model model, bool cable, Bytes report, const Calibration& calibration = {});
// Output report for the motors. `count` is the sequence number. `newer` selects the format of later DualSense firmware.
[[nodiscard]] std::vector<std::uint8_t> motors(Model model, bool cable, unsigned count, float low, float high, bool newer);
// A subcommand for a Switch gamepad.
[[nodiscard]] std::vector<std::uint8_t> order(unsigned count, std::uint8_t what, Bytes with);

[[nodiscard]] std::uint32_t checksum(std::uint8_t first, Bytes data); // CRC-32 at the end of Bluetooth reports.
} // namespace raysynapse::input::detail::hid
