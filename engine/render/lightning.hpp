#pragma once
// Lightning as numbers: when and where a storm flashes, how bright the flash is at any time, the path of a bolt, the light
// it gives to clouds and ground, and the thunder that follows. Needs GLM alone and no graphics device. See docs/open-sky.md.
//
// Everything is a pure function of the storm and the time in seconds, so a replay, a seek and a network game agree without
// any saved state. By default each flash is one rise and one fall, and at least a second lies between two of them: quick
// flicker can harm people who are sensitive to light.
#include "open-sky.hpp"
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

// The lightning of OpenSky::clouds.storms[number], as gpu::Pipeline draws it: at OpenSky::time in seconds. Give it to
// thunder() for the sound, or to flashes() to know when it strikes. A flashRate of 0: that storm does not flash.
[[nodiscard]] inline Storm skyStorm(const OpenSky& sky, std::size_t number) {
    Storm s;
    s.flashRate = 0;
    const auto& storms = sky.clouds.storms;
    const auto flashing = [](const SkyStorm& storm) { return storm.radius > 0 && storm.flashes > 0; };
    if (number >= storms.size() || !flashing(storms[number]))
        return s;
    const auto& storm = storms[number];
    s.flashRate = storm.flashes;
    s.centre = {storm.x, storm.z};
    s.radius = storm.radius;
    s.ground = sky.air.seaLevel;
    s.base = s.ground + sky.clouds.height;
    s.top = std::max(s.base + 1000, s.ground + sky.clouds.ceiling);
    s.seed = sky.clouds.seed * 4 + std::uint32_t(number);
    s.count = std::uint32_t(std::ranges::count_if(storms, flashing));
    s.index = std::uint32_t(std::count_if(storms.begin(), storms.begin() + std::ptrdiff_t(number), flashing));
    return s;
}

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
    float bright = 1;  // Beside the mean of the main channel.
    bool main = false; // Part of that channel. The others are branches, which end in the air.
};
// The path of a flash that strikes the ground, some hundred to 2000 pieces of about 15 metres: a channel from inside the
// cloud down, branches that leave it by 20 to 50 degrees, and twigs on those. All of them are as crooked near as far, and
// branches fade toward their ends. It stays the same while it shines. Empty for a flash inside a cloud.
[[nodiscard]] inline std::vector<BoltPiece> boltPath(const Storm& s, const Flash& f) {
    std::vector<BoltPiece> pieces;
    if (!f.bolt)
        return pieces;
    detail::FlashDice dice{f.seed};
    const auto side = [&dice] { return glm::vec3(float(dice() + dice() - 1), float(.35 * (dice() + dice() - 1)), float(dice() + dice() - 1)); };
    // A line that is broken in the middle again and again, by the same share of its length, and a little more at first.
    const auto broken = [&](glm::vec3 a, glm::vec3 b, float smallest) {
        std::vector<glm::vec3> line{a, b};
        for (float size = glm::distance(a, b); size > smallest && line.size() < 512; size *= .5f) {
            std::vector<glm::vec3> finer;
            finer.reserve(line.size() * 2);
            for (std::size_t i = 0; i + 1 < line.size(); ++i) {
                finer.push_back(line[i]);
                finer.push_back(.5f * (line[i] + line[i + 1]) + side() * ((.14f + .1f / float(line.size())) * glm::distance(line[i], line[i + 1])));
            }
            finer.push_back(line.back());
            line = std::move(finer);
        }
        return line;
    };
    const glm::vec2 place(f.place);
    const float fall = f.height - s.ground, lean = .22f * fall;
    const glm::vec3 start(place.x, f.height, place.y), end = glm::vec3(place.x, s.ground, place.y) + glm::vec3(lean, 0, lean) * side();
    const auto line = broken(start, end, 22);
    // Some lengths of the channel shine more than others.
    double shine = 1, next = 1;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        if (i % 6 == 0)
            shine = next, next = .55 * std::pow(3., dice());
        pieces.push_back({line[i], line[i + 1], float(glm::mix(shine, next, double(i % 6) / 6)), true});
    }
    // A branch from one point of a line, and its twigs. It loses all of its light on the way.
    const auto grow = [&](auto&& self, const std::vector<glm::vec3>& from, double at, float length, float bright, int order) -> void {
        const auto root = std::size_t(at * double(from.size() - 1));
        const glm::vec3 a = from[root], ahead = glm::normalize(from.back() - from.front());
        const double turn = 2 * std::numbers::pi * dice(), wide = .4 + .9 * dice(); // 22 to 52 degrees.
        glm::vec3 way = ahead + glm::vec3(float(wide * std::cos(turn)), order > 1 ? float(.5 * (dice() - .5)) : 0.f, float(wide * std::sin(turn)));
        way = glm::normalize(way);
        way.y = std::min(way.y, .15f);
        if (way.y < 0)
            length = std::min(length, .9f * (a.y - s.ground) / -way.y);
        const auto branch = broken(a, a + way * length, std::min(24.f, length / 5)); // At least 8 pieces, to fade over.
        const auto count = float(branch.size() - 1);
        for (std::size_t i = 0; i + 1 < branch.size(); ++i)
            pieces.push_back({branch[i], branch[i + 1], bright * std::pow(1 - (float(i) + .5f) / count, 1.7f)});
        if (order < 3 && length > 60)
            for (int twigs = 1 + int(dice() * 4.5); twigs > 0; --twigs)
                self(self, branch, .1 + .7 * dice(), length * float(.2 + .35 * dice()), bright * float(.35 + .3 * dice()), order + 1);
    };
    // From just inside the cloud down to near the ground. The high ones are longer.
    const float hidden = std::max(.02f, (f.height - s.base) / fall - .04f); // Share of the way that lies in the cloud.
    for (int branches = 9 + int(dice() * 7); branches > 0; --branches) {
        const double down = glm::mix(double(hidden), .93, std::pow(dice(), 1.2));
        grow(grow, line, down, fall * float((.05 + .65 * std::pow(dice(), 1.6)) * (1.1 - down)), float(.045 * std::pow(5., dice())), 1);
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
// Candela of a common flash at its brightest. Over the quarter of a second that flashGlow takes it gives 120 million lumen
// seconds, as much light as four or five first strokes.
inline constexpr float flashCandela = 4e7f;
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
            // On the channel, a third of the way down from the cloud, where it lights the underside most as the whole line does.
            const float half = glm::mix(s.base, s.ground, 1 / 3.f);
            glm::vec3 at(place.x, s.ground, place.y);
            for (const auto& p : boltPath(s, f))
                if (p.main && std::abs(p.from.y - half) < std::abs(at.y - half))
                    at = p.from;
            lights[1] = {at, s.base - s.ground, color * .5f};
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
