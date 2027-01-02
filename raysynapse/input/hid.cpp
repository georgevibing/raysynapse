// Report formats of PlayStation and Nintendo gamepads, as documented by the Linux and SDL drivers. The manufacturers
// have not published a specification.
#include "hid.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace raysynapse::input::detail::hid {
namespace {
constexpr std::array pads{
    Known{Model::dualShock4, 0x054C, 0x05C4, Family::playstation, "DualShock 4"},
    Known{Model::dualShock4, 0x054C, 0x09CC, Family::playstation, "DualShock 4"},
    Known{Model::dualSense, 0x054C, 0x0CE6, Family::playstation, "DualSense"},
    Known{Model::dualSenseEdge, 0x054C, 0x0DF2, Family::playstation, "DualSense Edge"},
    Known{Model::switchPro, 0x057E, 0x2009, Family::nintendo, "Switch Pro Controller"},
};
struct Bit {
    unsigned byte, mask;
    Pad control;
};
void hold(Reading& out, Pad control, bool on = true) {
    if (on)
        out.buttons |= 1u << unsigned(control);
}
template <std::size_t N> void hold(Reading& out, Bytes bytes, const std::array<Bit, N>& bits) {
    for (const auto& bit : bits)
        hold(out, bit.control, (bytes[bit.byte] & bit.mask) != 0);
}
// The three button bytes are identical in all Sony gamepads.
void sony(Reading& out, Bytes bytes, bool edge) {
    constexpr std::array bits{Bit{0, 0x10, Pad::west}, Bit{0, 0x20, Pad::south}, Bit{0, 0x40, Pad::east}, Bit{0, 0x80, Pad::north},
                              Bit{1, 0x01, Pad::leftBumper}, Bit{1, 0x02, Pad::rightBumper}, Bit{1, 0x10, Pad::select}, Bit{1, 0x20, Pad::start},
                              Bit{1, 0x40, Pad::leftStickPress}, Bit{1, 0x80, Pad::rightStickPress}, Bit{2, 0x01, Pad::guide}, Bit{2, 0x02, Pad::touchpad}};
    // Upper paddles first, as on other gamepads, then the two function buttons below the sticks.
    constexpr std::array more{Bit{2, 0x80, Pad::paddle1}, Bit{2, 0x40, Pad::paddle2}, Bit{2, 0x20, Pad::paddle3}, Bit{2, 0x10, Pad::paddle4}};
    hold(out, bytes, bits);
    if (edge)
        hold(out, bytes, more);
    const unsigned way = bytes[0] & 0x0F; // Direction pad, clockwise from up. 8 is released.
    hold(out, Pad::up, way == 7 || way <= 1), hold(out, Pad::right, way >= 1 && way <= 3);
    hold(out, Pad::down, way >= 3 && way <= 5), hold(out, Pad::left, way >= 5 && way <= 7);
}
glm::vec2 stick(std::uint8_t x, std::uint8_t y) { return {(float(x) - 127.5f) / 127.5f, (127.5f - float(y)) / 127.5f}; }

float along(const Calibration::Axis& axis, unsigned raw) {
    const float by = float(raw) - axis.middle;
    return std::clamp(by / (by < 0 ? axis.low : axis.high), -1.f, 1.f);
}
constexpr std::array<std::uint8_t, 8> still{0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40}; // Rumble data of a Switch gamepad with both motors off.

// Encodes an amplitude for a Switch gamepad. The scale is logarithmic.
unsigned strength(float amount) {
    if (amount <= 0)
        return 0;
    const float steps = amount > .23f ? std::log2(amount * 8.7f) * 32 : std::log2(std::max(amount, .12f) * 17) * 16;
    return unsigned(std::clamp(std::round(steps), 0.f, 100.f));
}
void seal(std::vector<std::uint8_t>& out) {
    const auto sum = checksum(0xA2, Bytes(out).first(out.size() - 4));
    for (unsigned i = 0; i < 4; ++i)
        out[out.size() - 4 + i] = std::uint8_t(sum >> 8 * i);
}
char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
std::optional<std::uint16_t> number(std::string_view digits) { // Parses the last four digits.
    digits = digits.substr(digits.size() - std::min<std::size_t>(digits.size(), 4));
    unsigned out = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), out, 16);
    return error == std::errc() && end == digits.data() + digits.size() ? std::optional(std::uint16_t(out)) : std::nullopt;
}
} // namespace

const Known* find(std::uint16_t vendor, std::uint16_t product) {
    const auto known = std::ranges::find_if(pads, [&](const Known& pad) { return pad.vendor == vendor && pad.product == product; });
    return known == pads.end() ? nullptr : &*known;
}
std::optional<std::pair<std::uint16_t, std::uint16_t>> numbers(std::string_view path) {
    std::string name(path);
    std::ranges::transform(name, name.begin(), lower);
    // "vid_054c&pid_0ce6" over USB, "vid&0002054c_pid&0ce6" over Bluetooth, where the prefix is the source of the
    // vendor ID.
    const auto after = [&](std::string_view word, std::size_t longest) -> std::optional<std::uint16_t> {
        const auto at = name.find(word);
        if (at == name.npos || at + word.size() >= name.size() || (name[at + word.size()] != '_' && name[at + word.size()] != '&'))
            return {};
        const auto digits = std::string_view(name).substr(at + word.size() + 1, longest);
        const auto count = std::min(digits.find_first_not_of("0123456789abcdef"), digits.size());
        return count >= 4 ? number(digits.substr(0, count)) : std::nullopt;
    };
    const auto vendor = after("vid", 8), product = after("pid", 4);
    return vendor && product ? std::optional(std::pair(*vendor, *product)) : std::nullopt;
}
bool listed(std::string_view list, std::uint16_t vendor, std::uint16_t product) {
    while (!list.empty()) {
        const auto end = std::min(list.find(','), list.size());
        const auto entry = list.substr(0, end);
        list.remove_prefix(std::min(end + 1, list.size()));
        const auto half = entry.find('/');
        if (half == entry.npos)
            continue;
        const auto trimmed = [](std::string_view text) {
            const auto from = text.find_first_not_of(" \t"), to = text.find_last_not_of(" \t\r\n");
            text = from == text.npos ? "" : text.substr(from, to - from + 1);
            return text.starts_with("0x") || text.starts_with("0X") ? text.substr(2) : text;
        };
        if (const auto a = trimmed(entry.substr(0, half)), b = trimmed(entry.substr(half + 1)); !a.empty() && !b.empty())
            if (number(a) == vendor && number(b) == product)
                return true;
    }
    return false;
}

std::optional<Real> steamPad(std::string_view file, std::uint32_t slot) {
    const auto trimmed = [](std::string_view text) {
        const auto from = text.find_first_not_of(" \t\r"), to = text.find_last_not_of(" \t\r");
        return from == text.npos ? std::string_view() : text.substr(from, to - from + 1);
    };
    const auto value = [](std::string_view text) -> std::uint16_t {
        if (text.starts_with("0x") || text.starts_with("0X"))
            return number(text.substr(2)).value_or(std::uint16_t(0));
        std::uint16_t out = 0;
        std::from_chars(text.data(), text.data() + text.size(), out);
        return out;
    };
    Real out;
    const auto wanted = "[slot " + std::to_string(slot) + "]";
    for (bool here = false; !file.empty();) {
        const auto end = std::min(file.find('\n'), file.size());
        const auto line = trimmed(file.substr(0, end));
        file.remove_prefix(std::min(end + 1, file.size()));
        if (line.starts_with('['))
            here = line == wanted;
        const auto half = line.find('=');
        if (!here || half == line.npos)
            continue;
        const auto key = trimmed(line.substr(0, half)), text = trimmed(line.substr(half + 1));
        if (key == "VID")
            out.vendor = value(text);
        else if (key == "PID")
            out.product = value(text);
        else if (key == "name")
            out.name = text.substr(0, 128);
    }
    return out.vendor ? std::optional(out) : std::nullopt;
}

std::optional<Reading> read(Model model, bool cable, Bytes report, const Calibration& calibration) {
    Reading out;
    if (report.size() < 10)
        return {};
    if (model == Model::switchPro) {
        // 0x30 is the periodic full report, 0x21 a subcommand reply that also contains the buttons.
        if ((report[0] != 0x30 && report[0] != 0x21) || report.size() < 12)
            return {};
        constexpr std::array bits{Bit{0, 0x01, Pad::west}, Bit{0, 0x02, Pad::north}, Bit{0, 0x04, Pad::south}, Bit{0, 0x08, Pad::east},
                                  Bit{0, 0x40, Pad::rightBumper}, Bit{1, 0x01, Pad::select}, Bit{1, 0x02, Pad::start},
                                  Bit{1, 0x04, Pad::rightStickPress}, Bit{1, 0x08, Pad::leftStickPress}, Bit{1, 0x10, Pad::guide}, Bit{1, 0x20, Pad::share},
                                  Bit{2, 0x01, Pad::down}, Bit{2, 0x02, Pad::up}, Bit{2, 0x04, Pad::right}, Bit{2, 0x08, Pad::left}, Bit{2, 0x40, Pad::leftBumper}};
        hold(out, report.subspan(3), bits);
        out.rightTrigger = report[3] & 0x80 ? 1.f : 0.f;
        out.leftTrigger = report[5] & 0x80 ? 1.f : 0.f;
        std::array<unsigned, 4> raw{};
        for (unsigned side = 0; side < 2; ++side) {
            const auto packed = report.subspan(6 + 3 * side, 3);
            raw[2 * side] = packed[0] | (packed[1] & 0x0Fu) << 8;
            raw[2 * side + 1] = unsigned(packed[1] >> 4) | unsigned(packed[2]) << 4;
        }
        if (std::ranges::count(raw, 0u) == 4) // Sent before the sticks are initialized.
            return {};
        out.left = {along(calibration.axes[0], raw[0]), along(calibration.axes[1], raw[1])};
        out.right = {along(calibration.axes[2], raw[2]), along(calibration.axes[3], raw[3])};
        out.battery = std::min(float(report[2] >> 5) / 4, 1.f);
        return out;
    }
    const bool sense = model != Model::dualShock4;
    // Over Bluetooth the gamepad sends a short report until a feature report is read. Full reports have their own ID
    // and a CRC.
    const bool full = !cable && (sense ? report[0] == 0x31 : report[0] >= 0x11 && report[0] <= 0x19);
    if (!full && report[0] != 0x01)
        return {};
    if (full) {
        const bool good = report.size() >= 78 && checksum(0xA1, report.first(74)) ==
                                                     (report[74] | unsigned(report[75]) << 8 | unsigned(report[76]) << 16 | unsigned(report[77]) << 24);
        if (!good || (!sense && !(report[1] & 0x80))) // Report without input data.
            return {};
    }
    const auto state = report.subspan(!full ? 1 : sense ? 2 : 3);
    const bool rich = full || cable;
    if (rich && state.size() < 54)
        return {};
    out.left = stick(state[0], state[1]), out.right = stick(state[2], state[3]);
    if (sense && rich) {
        sony(out, state.subspan(7, 3), model == Model::dualSenseEdge);
        out.leftTrigger = float(state[4]) / 255, out.rightTrigger = float(state[5]) / 255;
        out.battery = std::min(float(state[52] & 0x0F) / 10, 1.f);
    } else { // The short report of a DualSense has the layout of a DualShock 4.
        sony(out, state.subspan(4, 3), false);
        out.leftTrigger = float(state[7]) / 255, out.rightTrigger = float(state[8]) / 255;
        if (rich)
            out.battery = std::min(float(state[29] & 0x0F) / 10, 1.f);
    }
    return out;
}

bool calibrate(Calibration& calibration, std::uint32_t address, Bytes data) {
    const bool own = address == leftStickOwn || address == rightStickOwn;
    const bool left = address == leftStickMade || address == leftStickOwn;
    if (own) { // The user calibration is valid only with this two-byte magic.
        if (data.size() < 11 || data[0] != 0xB2 || data[1] != 0xA1)
            return false;
        data = data.subspan(2);
    }
    if (data.size() < 9 || (!left && address != rightStickMade && address != rightStickOwn))
        return false;
    std::array<float, 6> v{};
    for (unsigned i = 0; i < 3; ++i) {
        const auto packed = data.subspan(3 * i, 3);
        v[2 * i] = float(packed[0] | (packed[1] & 0x0Fu) << 8);
        v[2 * i + 1] = float(unsigned(packed[1] >> 4) | unsigned(packed[2]) << 4);
    }
    // Order for the left stick: above, centre, below. For the right stick: centre, below, above.
    const unsigned above = left ? 0 : 4, middle = left ? 2 : 0, below = left ? 4 : 2;
    std::array<Calibration::Axis, 2> next;
    for (unsigned i = 0; i < 2; ++i) {
        next[i] = {v[below + i], v[middle + i], v[above + i]};
        // Rejects empty or damaged calibration data.
        if (next[i].low < 400 || next[i].high < 400 || next[i].middle < 1000 || next[i].middle > 3100 || next[i].low > 2400 || next[i].high > 2400)
            return false;
    }
    std::ranges::copy(next, calibration.axes.begin() + (left ? 0 : 2));
    return true;
}

std::vector<std::uint8_t> motors(Model model, bool cable, unsigned count, float low, float high, bool newer) {
    const auto byte = [](float amount) { return std::uint8_t(std::round(std::clamp(amount, 0.f, 1.f) * 255)); };
    std::vector<std::uint8_t> out;
    if (model == Model::switchPro) {
        // High-frequency motor at 320 Hz, low-frequency motor at 160 Hz. Both sides get the same data.
        const unsigned fast = strength(std::clamp(high, 0.f, 1.f)), slow = strength(std::clamp(low, 0.f, 1.f));
        const std::array<std::uint8_t, 4> side{0x00, std::uint8_t(0x01 | fast * 2), std::uint8_t(0x40 | (slow & 1 ? 0x80 : 0)), std::uint8_t(0x40 + slow / 2)};
        out = {0x10, std::uint8_t(count & 0x0F)};
        for (unsigned i = 0; i < 2; ++i)
            out.insert(out.end(), side.begin(), side.end());
    } else if (model == Model::dualShock4) {
        out.resize(cable ? 32 : 78);
        out[0] = cable ? 0x05 : 0x11;
        if (!cable)
            out[1] = 0xC4; // HID report with CRC, at an interval of 4 ms.
        const std::size_t at = cable ? 1 : 3;
        out[at] = 0x01; // Valid flags: motors only, so the light bar does not change.
        out[at + 3] = byte(high), out[at + 4] = byte(low);
    } else {
        out.resize(cable ? 48 : 78);
        out[0] = cable ? 0x02 : 0x31;
        if (!cable)
            out[1] = std::uint8_t((count & 0x0F) << 4), out[2] = 0x10;
        const std::size_t at = cable ? 1 : 3;
        out[at] = newer ? 0x02 : 0x03; // Selects rumble instead of audio haptics.
        if (newer)
            out[at + 38] = 0x04;
        // Earlier firmware applies twice the strength.
        out[at + 2] = byte(newer ? high : high / 2), out[at + 3] = byte(newer ? low : low / 2);
    }
    if (!cable && model != Model::switchPro)
        seal(out);
    return out;
}
std::vector<std::uint8_t> order(unsigned count, std::uint8_t what, Bytes with) {
    std::vector<std::uint8_t> out{0x01, std::uint8_t(count & 0x0F)};
    out.insert(out.end(), still.begin(), still.end());
    out.push_back(what);
    out.insert(out.end(), with.begin(), with.end());
    return out;
}

std::uint32_t checksum(std::uint8_t first, Bytes data) {
    std::uint32_t sum = 0xFFFFFFFF;
    const auto add = [&](std::uint8_t byte) {
        sum ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            sum = sum >> 1 ^ (sum & 1 ? 0xEDB88320u : 0);
    };
    add(first);
    for (const auto byte : data)
        add(byte);
    return ~sum;
}
} // namespace raysynapse::input::detail::hid
