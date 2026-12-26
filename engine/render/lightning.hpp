#pragma once
// Lightning as numbers: when and where a storm flashes, how bright the flash is at any time, the path of a bolt, the light
// it gives to clouds and ground, and the thunder that follows. Needs GLM alone and no graphics device. See docs/open-sky.md.
//
// Everything is a pure function of the storm and the time in seconds, so a replay, a seek and a network game agree without
// any saved state. By default each flash is one rise and one fall, and at least a second lies between two of them: quick
// flicker can harm people who are sensitive to light.
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace engine::render {
// A thunderstorm. Positions are world X and Z in metres. The default never flashes.
struct Storm {
    float flashRate = 0;        // Flashes a minute. Above 30 it stays at 30. Common storms have 2 to 10. [0, 60].
    glm::dvec2 centre{0};       // Where the storm stands now. Move it with the clouds: everything goes with it.
    float radius = 8000;        // Metres around it where it flashes. [0, 100000].
    float base = 1200;          // World Y of the underside of its cloud. [-100000, 100000].
    float top = 9000;           // World Y of its top, above the base.
    float ground = 0;           // World Y that bolts strike.
    float bolts = .25f;         // Share of flashes that come down to the ground. The others light the cloud from inside. [0, 1].
    float brightness = 1;       // Scales the light. Give players a way to lower it. [0, 10].
    bool flicker = false;       // Several strokes in one flash, up to ten a second, as real ones have. Warn players first.
    std::uint32_t seed = 0;
    // Several storms at once take turns, so that no two of them flash within a second. Number those that flash from 0 and
    // give each their count. All of them together then flash at most 30 times a minute.
    std::uint32_t index = 0, count = 1;
    bool operator==(const Storm&) const = default;
};

// One flash.
struct Flash {
    double start = 0;         // Seconds.
    glm::dvec2 place{0};      // World X and Z, moving with the storm.
    float height = 0;         // World Y of its brightest part in the cloud.
    float reach = 0;          // Metres of cloud that shine by themselves.
    float strength = 1;       // 1 is common, .3 faint, 2 rare.
    bool bolt = false;        // It strikes the ground.
    std::uint32_t seed = 0;   // Of its path.
};

namespace detail {
inline constexpr double flashCell = 2, flashLong = 1; // Seconds: at most one flash begins in the first half of each cell.
[[nodiscard]] constexpr std::uint32_t flashMix(std::uint32_t a) noexcept { // As weather::detail::scramble.
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
// Numbers in [0, 1), one after the other.
struct FlashDice {
    std::uint32_t state;
    double operator()() noexcept {
        state = flashMix(state + 0x9e3779b9u);
        return state / 4294967296.;
    }
};
} // namespace detail

inline void validateStorm(const Storm& s) {
    const auto check = [](double v, double low, double high, const char* text) {
        if (!(v >= low && v <= high)) // NaN compares false and is refused.
            throw std::invalid_argument(text);
    };
    check(s.flashRate, 0, 60, "Storm::flashRate must be in [0, 60] a minute");
    check(std::abs(s.centre.x) + std::abs(s.centre.y), 0, 1e9, "Storm::centre must be finite metres within 1000000000");
    check(s.radius, 0, 100000, "Storm::radius must be in [0, 100000] metres");
    check(s.base, -100000, 100000, "Storm::base must be metres within 100000");
    check(s.top, double(s.base) + 1, 200000, "Storm::top must be above Storm::base and at most 200000 metres");
    check(s.ground, -100000, s.base, "Storm::ground must be below Storm::base");
    check(s.bolts, 0, 1, "Storm::bolts must be in [0, 1]");
    check(s.brightness, 0, 10, "Storm::brightness must be in [0, 10]");
    check(s.count, 1, 64, "Storm::count must be in [1, 64]");
    check(s.index, 0, double(s.count) - 1, "Storm::index must be below Storm::count");
}

// The flashes that begin in [from, to), the oldest first. At most the last 512.
[[nodiscard]] inline std::vector<Flash> flashes(const Storm& s, double from, double to) {
    validateStorm(s);
    std::vector<Flash> found;
    if (!(s.flashRate > 0) || !(to > from) || !std::isfinite(from) || !std::isfinite(to))
        return found;
    using namespace detail;
    const double chance = std::min(1., s.flashRate * flashCell * s.count / 60);
    auto last = std::int64_t(std::floor(to / flashCell)), first = std::max(std::int64_t(std::floor(from / flashCell)), last - 511);
    for (auto cell = first; cell <= last; ++cell) {
        const auto n = std::uint64_t(cell);
        // Each storm has one cell of every `count`, in an order that changes. The same for all, so without the seed.
        const auto m = std::int64_t(s.count), place = (cell % m + m) % m, round = (cell - place) / m;
        if (m > 1 && (std::uint32_t(place) + flashMix(std::uint32_t(round)) % s.count) % s.count != s.index)
            continue;
        FlashDice dice{flashMix(std::uint32_t(n) ^ flashMix(std::uint32_t(n >> 32) + s.seed * 0x85ebca6bu))};
        const double here = dice(), when = (double(cell) + dice() * (flashCell - flashLong) / flashCell) * flashCell;
        if (here >= chance || when < from || when >= to)
            continue;
        Flash f;
        f.start = when;
        const double around = 2 * std::numbers::pi * dice(), out = s.radius * std::sqrt(dice());
        f.place = s.centre + glm::dvec2(std::cos(around), std::sin(around)) * out;
        f.strength = float(.35 * std::pow(6., dice()));
        f.bolt = dice() < s.bolts;
        const double tall = s.top - s.base;
        f.height = float(s.base + tall * (f.bolt ? .18 + .12 * dice() : .2 + .5 * dice()));
        f.reach = float(std::clamp(tall * (.1 + .15 * dice()), 200., 3000.));
        f.seed = dice.state;
        found.push_back(f);
    }
    return found;
}

// How bright a flash is `after` seconds from its start, 0 to 1. It rises for a twentieth of a second, fades within half a
// second and is gone after one.
[[nodiscard]] inline float flashGlow(const Flash& f, double after, bool flicker = false) {
    if (!(after > 0) || after >= detail::flashLong)
        return 0;
    const auto stroke = [](double t, double rise, double fall) {
        if (t <= 0)
            return 0.;
        const double x = std::min(1., t / rise);
        return x * x * (3 - 2 * x) * std::exp(-std::max(0., t - rise) / fall);
    };
    const double end = std::min(1., (detail::flashLong - after) / .3); // Down to nothing, not cut.
    if (!flicker)
        return float(stroke(after, .05, .22) * end);
    detail::FlashDice dice{f.seed ^ 0x51ed270bu};
    double most = 0, at = 0;
    const int strokes = 2 + int(dice() * 4);
    for (int i = 0; i < strokes; ++i) {
        most = std::max(most, (i ? .4 + .5 * dice() : 1) * stroke(after - at, .008, .05));
        at += .1 + .06 * dice();
    }
    return float(std::max(most, .12 * stroke(after, .05, .22)) * end);
}

// ---------------------------------------------------------------------------
// The bolt

// A straight piece of a bolt, world metres.
struct BoltPiece {
    glm::vec3 from{0}, to{0};
    float bright = 1; // Beside the main channel.
};
// The path of a flash that strikes the ground: about a hundred steps of 40 metres down and up to twelve branches that end
// in the air. It stays the same as long as it shines, relative to the storm. Empty for a flash inside a cloud.
[[nodiscard]] inline std::vector<BoltPiece> boltPath(const Storm& s, const Flash& f) {
    std::vector<BoltPiece> pieces;
    if (!f.bolt)
        return pieces;
    detail::FlashDice dice{f.seed};
    const auto side = [&dice] { return glm::vec3(float(dice() + dice() - 1), float(.35 * (dice() + dice() - 1)), float(dice() + dice() - 1)); };
    // A line that is broken in the middle again and again, always by the same share of its length: as crooked near as far.
    const auto broken = [&](glm::vec3 a, glm::vec3 b) {
        std::vector<glm::vec3> line{a, b};
        while (glm::distance(line[0], line[1]) > 45 && line.size() < 200) {
            std::vector<glm::vec3> finer;
            for (std::size_t i = 0; i + 1 < line.size(); ++i) {
                finer.push_back(line[i]);
                finer.push_back(.5f * (line[i] + line[i + 1]) + side() * (.15f * glm::distance(line[i], line[i + 1])));
            }
            finer.push_back(line.back());
            line = std::move(finer);
        }
        return line;
    };
    const glm::vec2 place(f.place);
    const float fall = f.height - s.ground, lean = .22f * fall;
    const glm::vec3 start(place.x, f.height, place.y), end = glm::vec3(place.x, s.ground, place.y) + glm::vec3(lean, 0, lean) * side();
    const auto line = broken(start, end);
    const auto add = [&pieces](const std::vector<glm::vec3>& l, float bright, float tip) {
        for (std::size_t i = 0; i + 1 < l.size(); ++i)
            pieces.push_back({l[i], l[i + 1], glm::mix(bright, tip, float(i) / float(l.size() - 1))});
    };
    add(line, 1, 1);
    const int branches = 6 + int(dice() * 7);
    const float hidden = std::max(.02f, (f.height - s.base) / fall - .04f); // Share of the way that lies in the cloud.
    for (int b = 0; b < branches; ++b) {
        // From just inside the cloud down to near the ground. The high ones are longer.
        const double down = glm::mix(double(hidden), .88, std::pow(dice(), 1.3));
        const auto at = std::size_t(down * double(line.size() - 1));
        const float length = fall * float((.12 + .4 * dice()) * (1 - down));
        // Away from the channel by 30 to 60 degrees.
        const double turn = 2 * std::numbers::pi * dice(), wide = .6 + 1.1 * dice();
        const glm::vec3 out(float(wide * std::cos(turn)), -1, float(wide * std::sin(turn)));
        const glm::vec3 a = line[at], tip = a + glm::normalize(out) * std::min(length, .8f * (a.y - s.ground));
        const auto branch = broken(a, tip);
        const float bright = float(.1 + .2 * dice());
        add(branch, bright, .25f * bright);
        if (dice() < .6 && branch.size() > 6) {
            const glm::vec3 c = branch[branch.size() / 3];
            glm::vec3 more = glm::normalize(tip - a) + .9f * side();
            more.y = std::min(more.y, -.1f);
            add(broken(c, c + glm::normalize(more) * (.4f * length)), .25f * bright, .06f * bright);
        }
    }
    return pieces;
}

// ---------------------------------------------------------------------------
// Light

// A light in the air, to add to clouds, haze and ground.
struct FlashLight {
    glm::vec3 position{0};    // World metres.
    float reach = 0;          // Metres of cloud that shine by themselves. 0: this light is off.
    glm::vec3 intensity{0};   // Candela in linear sRGB. A face at d metres that is turned to it gets intensity/d^2 lux.
};
// Candela of a common flash at its brightest. It gives as much light as a first stroke, 28 million lumen seconds, over the
// quarter of a second that flashGlow takes.
inline constexpr float flashCandela = 9e6f;
// The flash of a moment: its part inside the cloud and, for one that strikes, the channel below. Never more than two, and
// both of the same intensity.
[[nodiscard]] inline std::array<FlashLight, 2> flashLights(const Storm& s, double seconds) {
    std::array<FlashLight, 2> lights{};
    for (const auto& f : flashes(s, seconds - detail::flashLong, seconds)) {
        const float glow = s.brightness * f.strength * flashGlow(f, seconds - f.start, s.flicker);
        if (!(glow > 1e-4f))
            continue;
        const glm::vec3 color = glm::vec3(.90f, .99f, 1.40f) * (flashCandela * glow); // As 9000 kelvin.
        const glm::vec2 place(f.place);
        lights = {}; // The later one, if two of them touch.
        lights[0] = {{place.x, f.height, place.y}, f.reach, color * (f.bolt ? .5f : 1.f)};
        if (f.bolt) {
            // On the channel, half way down from the cloud.
            const float half = .5f * (s.ground + s.base);
            glm::vec3 at(place.x, s.ground, place.y);
            for (const auto& p : boltPath(s, f))
                if (p.bright == 1 && std::abs(p.from.y - half) < std::abs(at.y - half))
                    at = p.from;
            lights[1] = {at, .25f * (s.base - s.ground), color * .5f};
        }
    }
    return lights;
}

// ---------------------------------------------------------------------------
// Thunder

// A clap for the sound of a game.
struct Thunder {
    double at = 0;          // Seconds when it begins to be heard.
    float distance = 0;     // Metres to the nearest part of the flash.
    float rumble = 0;       // Seconds between the sound of its nearest and of its farthest part. Close ones crack, far ones roll.
    float loudness = 0;     // 0 to 1. 1 within 300 m, half at 1.5 km, nothing beyond 25 km.
    glm::vec3 position{0};  // World metres of that nearest part.
    Flash flash{};
};
// The thunder that begins to be heard at `listener` in [from, to) seconds, the earliest first. Call it once a frame with the
// time of the last and of this frame. Sound takes 2.9 seconds for a kilometre.
[[nodiscard]] inline std::vector<Thunder> thunder(const Storm& s, glm::vec3 listener, double from, double to) {
    constexpr double speed = 343, farthest = 25000;
    std::vector<Thunder> claps;
    for (const auto& f : flashes(s, from - farthest / speed, to)) {
        const glm::vec3 up{float(f.place.x), f.height, float(f.place.y)}, down{up.x, f.bolt ? s.ground : f.height, up.z};
        const glm::vec3 close{up.x, std::clamp(listener.y, down.y, up.y), up.z};
        const double shortest = std::max(1., double(glm::distance(listener, close)) - (f.bolt ? 0. : .5 * f.reach));
        const double longest = std::max(glm::distance(listener, up), glm::distance(listener, down)) + .5 * f.reach;
        const double at = f.start + shortest / speed;
        if (at < from || at >= to || shortest > farthest)
            continue;
        const double fade = 1 - shortest / farthest, loud = std::min(1., 1.45 / (1 + shortest / 700)) * fade * std::min(1., .6 + .4 * f.strength);
        claps.push_back({at, float(shortest), float((longest - shortest) / speed), float(loud), close, f});
    }
    std::sort(claps.begin(), claps.end(), [](const Thunder& a, const Thunder& b) { return a.at < b.at; });
    return claps;
}
} // namespace engine::render
