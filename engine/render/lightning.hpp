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
    float anvil = 0;            // World Y of the top of its anvil. Crawlers run along the underside. 0: along its base.
    glm::vec2 anvilReach{0};    // Metres from the centre to the far end of the anvil.
    std::uint32_t seed = 0;
    LightningLook look{};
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
    s.look = sky.lightning;
    if (storm.age > .3f && storm.age < .95f && storm.anvil > 2 * storm.radius) { // It takes hours to spread.
        s.anvil = s.ground + sky.clouds.ceiling;
        const float wind = glm::length(sky.clouds.wind), age = std::clamp((storm.age - .25f) / .5f, 0.f, 1.f);
        if (wind > 0)
            s.anvilReach = sky.clouds.wind * (storm.anvil * (.15f + .85f * age * age * (3 - 2 * age)) / wind);
    }
    s.count = std::uint32_t(std::ranges::count_if(storms, flashing));
    s.index = std::uint32_t(std::count_if(storms.begin(), storms.begin() + std::ptrdiff_t(number), flashing));
    return s;
}

enum class FlashKind : std::uint8_t {
    inside,  // It stays in the cloud, which shines. Its channels are seen where the cloud has gaps.
    bolt,    // It strikes the ground.
    crawler, // It runs along the underside of the cloud in long arms.
};
// One flash.
struct Flash {
    double start = 0;         // Seconds.
    glm::dvec2 place{0};      // World X and Z, moving with the storm.
    float height = 0;         // World Y of its brightest part in the cloud.
    float strength = 1;       // 1 is common, .3 faint, 2 rare.
    FlashKind kind = FlashKind::inside;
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
[[nodiscard]] inline bool crawlsAbove(const Storm& s) { return s.anvil > s.base && glm::length(s.anvilReach) > 0; }
// World Y just below the cloud. An anvil is deep where the storm feeds it and thin farther out, as open-sky-cloud-bodies.slang
// draws it.
[[nodiscard]] inline float crawlHeight(const Storm& s, glm::dvec2 at) {
    if (!crawlsAbove(s))
        return s.base - 60;
    const double out = glm::dot(at - s.centre, glm::normalize(glm::dvec2(s.anvilReach))) / std::max(1.f, s.radius);
    return float(s.anvil - 850 - 1950 * std::exp(-std::pow(std::max(0., out - .5) / 1.1, 1.5)));
}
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
    check(s.anvil, -100000, 200000, "Storm::anvil must be metres within 200000");
    check(s.count, 1, 64, "Storm::count must be in [1, 64]");
    check(s.index, 0, double(s.count) - 1, "Storm::index must be below Storm::count");
    validateLightningLook(s.look);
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
        const double which = dice(), tall = s.top - s.base, up = dice();
        f.kind = which < s.look.bolts ? FlashKind::bolt : which < s.look.bolts + (1 - s.look.bolts) * s.look.crawlers ? FlashKind::crawler : FlashKind::inside;
        // Most of the charge lies low in the cloud and some of it high up.
        f.height = float(s.base + tall * (f.kind == FlashKind::bolt ? .1 + .12 * up : up < .65 ? .08 + .35 * up : .45 + .3 * up));
        if (f.kind == FlashKind::crawler && detail::crawlsAbove(s)) // Where the storm feeds its anvil.
            f.place = s.centre + glm::normalize(glm::dvec2(s.anvilReach)) * (1.2 * s.radius) + .5 * (f.place - s.centre);
        if (f.kind == FlashKind::crawler)
            f.height = detail::crawlHeight(s, f.place);
        f.seed = dice.state;
        found.push_back(f);
    }
    return found;
}

// How bright a flash is `after` seconds from its start, 0 to 1. It rises for a twentieth of a second, a crawler for a
// quarter of one, fades within half a second and is gone after one.
[[nodiscard]] inline float flashGlow(const Flash& f, double after, const LightningLook& look = {}) {
    if (!(after > 0) || after >= detail::flashLong)
        return 0;
    const auto stroke = [](double t, double rise, double fall) {
        if (t <= 0)
            return 0.;
        const double x = std::min(1., t / rise);
        return x * x * (3 - 2 * x) * std::exp(-std::max(0., t - rise) / fall);
    };
    const double end = std::min(1., (detail::flashLong - after) / .3); // Down to nothing, not cut.
    const double rise = f.kind == FlashKind::crawler ? .25 : .05, fall = .22, t = after / look.duration;
    if (!look.flicker || f.kind == FlashKind::crawler)
        return float(stroke(t, rise, fall) * end);
    detail::FlashDice dice{f.seed ^ 0x51ed270bu};
    double most = 0, at = 0;
    const int strokes = 2 + int(dice() * 4);
    for (int i = 0; i < strokes; ++i) { // They come no quicker in a short flash.
        most = std::max(most, (i ? .4 + .5 * dice() : 1) * stroke(after - at, .008, .05));
        at += .1 + .06 * dice();
    }
    return float(std::max(most, .12 * stroke(t, rise, fall)) * end);
}

// ---------------------------------------------------------------------------
// The channels

// A straight piece of a channel, world metres.
struct BoltPiece {
    glm::vec3 from{0}, to{0};
    float bright = 1;  // Beside the mean of the main channel.
    float after = 0;   // Seconds from the start of the flash until it shines.
    bool main = false; // Part of a channel that carries the flash. The others are branches, which end in the air.
};
// The channels of a flash, at most 2048 pieces.
struct BoltPath {
    std::vector<BoltPiece> pieces;
    std::array<glm::vec3, 4> inside{}; // Its three main stretches in the cloud, or along the underside.
    glm::vec3 base{0}, foot{0};        // Where a bolt leaves the cloud and where it strikes. Equal for the others.
};
// The path of a flash. It wanders on a large scale and bends sharply on a small one, sends a few long branches and many
// twigs, which fade toward their ends, and stays the same while it shines.
//   A bolt comes out of the cloud and down to the ground, and in some flashes to several places of it.
//   A crawler runs along the underside in two to four arms, with branches that hardly turn away from them.
//   A flash inside goes through the cloud on the level.
[[nodiscard]] inline BoltPath boltPath(const Storm& s, const Flash& f) {
    constexpr std::size_t most = 2048;
    constexpr float speed = 25000; // Metres a second of arms that grow, slow enough to be seen.
    BoltPath path;
    auto& pieces = path.pieces;
    detail::FlashDice dice{f.seed};
    const auto& look = s.look;
    // Each channel has numbers of its own, so it stays where it is when a game asks for more branches.
    const auto begin = [&dice, &f](std::uint32_t which) { dice.state = detail::flashMix(f.seed ^ which * 0x9e3779b9u); };
    const auto between = [&dice](double a, double b) { return float(a + (b - a) * dice()); };
    const auto side = [&dice](float up) { return glm::vec3(float(dice() + dice() - 1), float(up * (dice() + dice() - 1)), float(dice() + dice() - 1)); };
    using Line = std::vector<glm::vec3>;
    // A line that is broken in the middle again and again, by the same share of its length, and by more at first. `up`:
    // how far it may wander in height.
    const auto broken = [&](glm::vec3 a, glm::vec3 b, float smallest, float wander, float up) {
        Line line{a, b};
        for (float size = glm::distance(a, b); size > smallest && line.size() < 512; size *= .5f) {
            Line finer;
            finer.reserve(line.size() * 2);
            for (std::size_t i = 0; i + 1 < line.size(); ++i) {
                finer.push_back(line[i]);
                finer.push_back(.5f * (line[i] + line[i + 1]) +
                                side(up) * (look.crooked * (.14f + wander / float(line.size())) * glm::distance(line[i], line[i + 1])));
            }
            finer.push_back(line.back());
            line = std::move(finer);
        }
        return line;
    };
    // Some lengths of a channel shine more than others. Gives back when it has reached its end.
    const auto channel = [&](const Line& line, float bright, float after, float quick) {
        double shine = 1, next = 1;
        for (std::size_t i = 0; i + 1 < line.size() && pieces.size() < most; ++i) {
            if (i % 6 == 0)
                shine = next, next = .55 * std::pow(3., dice());
            pieces.push_back({line[i], line[i + 1], bright * float(glm::mix(shine, next, double(i % 6) / 6)), after, true});
            if (quick > 0)
                after += glm::distance(line[i], line[i + 1]) / quick;
        }
    };
    // A branch from a place of a line, and its twigs. It loses all of its light on the way. `spread`: how far it turns away.
    const auto grow = [&](auto&& self, const Line& from, double at, float length, float bright, glm::vec2 spread, float flat, float after, float quick, int order) -> void {
        const auto root = std::min(from.size() - 2, std::size_t(at * double(from.size() - 1)));
        const glm::vec3 a = from[root], ahead = glm::normalize(from[std::min(from.size() - 1, root + 8)] - a);
        const auto turn = float(2 * std::numbers::pi * dice());
        const glm::vec3 other = glm::normalize(glm::cross(ahead, std::abs(ahead.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        glm::vec3 way = ahead + between(spread.x, spread.y) * (std::cos(turn) * other + flat * std::sin(turn) * glm::cross(ahead, other));
        if (flat == 1) // They fall, and none climbs back to the cloud.
            way.y = std::min(way.y - .25f, -.05f);
        way = glm::normalize(way);
        if (way.y < 0)
            length = std::min(length, .9f * std::max(1.f, a.y - s.ground) / -way.y);
        if (length < 20 || pieces.size() + 8 > most)
            return;
        if (quick > 0)
            for (std::size_t i = 0; i < root; ++i)
                after += glm::distance(from[i], from[i + 1]) / quick;
        const auto branch = broken(a, a + way * length, std::min(quick > 0 ? 60.f : 24.f, length / 5), .18f, flat == 1 ? .5f : .12f); // At least 8 pieces, to fade over.
        const auto count = float(branch.size() - 1);
        float later = after;
        for (std::size_t i = 0; i + 1 < branch.size() && pieces.size() < most; ++i) {
            pieces.push_back({branch[i], branch[i + 1], bright * std::pow(1 - (float(i) + .5f) / count, 1.7f), later, false});
            if (quick > 0)
                later += glm::distance(branch[i], branch[i + 1]) / quick;
        }
        if (order < 3 && length > 60)
            for (int twigs = int(look.branches * (order == 1 ? .5 + 3.5 * dice() : 1.2 * dice()) + dice() * .9); twigs > 0; --twigs)
                self(self, branch, .08 + .8 * dice(), length * between(.12, .5), bright * between(.3, .65), spread, flat, after, quick, order + 1);
    };
    const glm::vec2 place(f.place);
    // Toward the middle of the storm more than away from it, or the channel leaves the cloud.
    // A crawler goes out along the anvil instead.
    const bool above = f.kind == FlashKind::crawler && detail::crawlsAbove(s);
    const glm::vec2 centre = above ? s.anvilReach : glm::vec2(glm::dvec2(s.centre) - f.place);
    const float away = glm::length(centre);
    const auto level = float((away > 1 ? std::atan2(centre.y, centre.x) : 0) + (above ? .8 : away > .3f * s.radius ? 1.6 : 2 * std::numbers::pi) * (dice() - .5));
    const glm::vec3 along(std::cos(level), 0, std::sin(level));
    const glm::vec3 middle(place.x, f.height, place.y);
    path.base = path.foot = middle;
    const auto quarters = [&path](const Line& line) {
        for (std::size_t i = 0; i < 4; ++i)
            path.inside[i] = line[(line.size() - 1) * i / 3];
    };

    if (f.kind == FlashKind::crawler) {
        // Two long arms that go apart, and one or two shorter ones between them.
        const float longest = std::max(1500.f, std::min(9000.f, 1.6f * s.radius)) * between(.6, 1);
        const int arms = 2 + int(dice() * 2.4);
        Line whole;
        for (int i = 0; i < arms; ++i) {
            begin(std::uint32_t(i) + 1);
            const float angle = level + (i == 0 ? 0 : above ? between(-1.2, 1.2) : i == 1 ? between(2.2, 4) : between(.7, 5.6)), length = longest * (i == 0 ? 1.f : i == 1 ? between(.45, .9) : between(.2, .5));
            auto arm = broken(middle, middle + length * glm::vec3(std::cos(angle), 0, std::sin(angle)), 45, .3f, .06f);
            for (auto& p : arm)
                p.y += detail::crawlHeight(s, {p.x, p.z}) - f.height;
            channel(arm, i < 2 ? 1.f : .5f, 0, speed);
            if (i == 0)
                whole.assign(arm.rbegin(), arm.rend());
            else if (i == 1)
                whole.insert(whole.end(), arm.begin(), arm.end());
            for (int branches = int(look.branches * between(3, 7) + dice()); branches > 0; --branches)
                grow(grow, arm, .08 + .85 * std::pow(dice(), 1.2), look.reach * length * between(.1, .45), .3f * float(std::pow(4., dice() - .5)), {.25f, .8f}, .15f, 0, speed, 2);
        }
        quarters(whole);
        return path;
    }
    // On the level through the cloud. A bolt leaves it from its end.
    const bool bolt = f.kind == FlashKind::bolt;
    const float half = std::max(300.f, std::min(bolt ? 1800.f : 2600.f, .8f * s.radius)) * between(.5, 1);
    if (!bolt) {
        const auto line = broken(middle - half * along, middle + half * along + glm::vec3(0, half * between(-.4, .4), 0), 45, .3f, .5f);
        quarters(line);
        channel(line, 1, 0, 0);
        for (int branches = int(look.branches * between(3, 7) + dice()); branches > 0; --branches)
            grow(grow, line, dice(), look.reach * half * between(.2, .7), .25f * float(std::pow(4., dice() - .5)), {.4f, 1.2f}, .8f, 0, 0, 2);
        return path;
    }
    path.base = {place.x, s.base, place.y};
    const float fall = s.base - s.ground;
    const auto line = broken(middle + 1.6f * half * along, path.base, 45, .3f, .3f);
    quarters(line);
    channel(line, .8f, 0, 0);
    path.foot = glm::vec3(place.x, s.ground, place.y) + fall * glm::vec3(.7f, 0, .7f) * side(0);
    const auto down = broken(path.base, path.foot, 18, .34f, .35f);
    channel(down, 1, 0, 0);
    const auto branched = [&](const Line& from, float bright, double least, double few, double many) {
        for (int branches = int(look.branches * between(few, many) + dice()); branches > 0; --branches) {
            const double at = least + (.9 - least) * std::pow(dice(), 1.5), share = std::pow(dice(), 1.8);
            grow(grow, from, at, look.reach * fall * float((.06 + .75 * share) * (1.08 - at)), bright * float((.02 + .16 * share) * std::pow(3., dice() - .5)), {.35f, 1.1f}, 1, 0, 0, 1);
        }
    };
    branched(down, 1, 0, 5, 11);
    // Other places that the same flash strikes.
    begin(1);
    if (dice() < look.forks)
        for (int more = 1 + int(dice() * 2.3); more > 0; --more) {
            begin(std::uint32_t(more) + 1);
            const auto root = std::size_t(double(down.size() - 1) * (dice() < .35 ? 0. : .5 * dice()));
            const auto angle = float(2 * std::numbers::pi * dice());
            const float left = down[root].y - s.ground, bright = between(.35, .9);
            const glm::vec3 end = glm::vec3(down[root].x, s.ground, down[root].z) + left * between(.35, 1.1) * glm::vec3(std::cos(angle), 0, std::sin(angle));
            const auto fork = broken(down[root], end, 18, .34f, .35f);
            channel(fork, bright, 0, 0);
            branched(fork, bright, .1, 1, 5);
        }
    return path;
}

// ---------------------------------------------------------------------------
// Light

// The light that a flash casts at a moment, for clouds, rain, haze and ground: from three stretches of its channel in the
// cloud and, of a bolt, from the one below.
struct FlashLights {
    std::array<glm::vec3, 4> inside{}; // World metres. See BoltPath.
    glm::vec3 base{0}, foot{0};
    float within = 0, below = 0;       // Shares of the light that come from in the cloud and from below it. Both 0: no flash.
    float intensity = 0;               // Candela of all of it. From far away a face turned to it gets intensity / metres^2
                                       // lux, in the colour flashColor * LightningLook::color.
};
// Candela of a common flash at its brightest. Over the quarter of a second that flashGlow takes it gives 120 million lumen
// seconds, as much light as four or five first strokes.
inline constexpr float flashCandela = 4e7f;
inline constexpr glm::vec3 flashColor{.872f, .995f, 1.429f}; // As 10000 kelvin. A few kilometres of air leave a trace of blue.
[[nodiscard]] inline FlashLights flashLights(const Storm& s, double seconds) {
    FlashLights lights;
    for (const auto& f : flashes(s, seconds - detail::flashLong, seconds)) {
        const float glow = s.look.strength * f.strength * flashGlow(f, seconds - f.start, s.look);
        if (!(glow > 1e-4f))
            continue;
        const auto path = boltPath(s, f);
        const bool bolt = f.kind == FlashKind::bolt;
        lights = {path.inside, path.base, path.foot, bolt ? .55f : 1.f, bolt ? .45f : 0.f, flashCandela * glow};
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
        const glm::vec3 up{float(f.place.x), f.height, float(f.place.y)}, down{up.x, f.kind == FlashKind::bolt ? s.ground : f.height, up.z};
        const glm::vec3 close{up.x, std::clamp(listener.y, down.y, up.y), up.z};
        const double shortest = std::max(1., double(glm::distance(listener, close)) - (f.kind == FlashKind::bolt ? 0. : 600.));
        const double longest = std::max(glm::distance(listener, up), glm::distance(listener, down)) + 600.;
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
