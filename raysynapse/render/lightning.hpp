#pragma once
// Lightning model: flash times and positions of a storm, brightness over time, channel geometry, the light on clouds
// and ground, and thunder. Requires only GLM and no graphics device. See docs/open-sky.md.
//
// Every result is a pure function of the storm and the time in seconds, so replays, seeking and network sessions agree
// without stored state. By default a flash is a single rise and decay. Flashes do not overlap and start at least one
// second apart at every rate, also while the rates change, which limits flicker for photosensitive viewers. Change the
// rates smoothly, over several seconds: a flash that burns during a change can appear late, end early or pass to another
// storm, and each of these is one more change of the brightness.
#include "open-sky.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace raysynapse::render {
// A thunderstorm. Positions are world X and Z in metres. By default it produces no flashes.
struct Storm {
    float flashRate = 0;        // Flashes per minute. Typical storms have 2 to 10. [0, mostFlashes].
    glm::dvec2 centre{0};       // Current position. Advect it with the clouds. Flashes are placed relative to it.
    float radius = 8000;        // Horizontal extent of the flashes, metres. [0, 100000].
    float base = 1200;          // World Y of the cloud base. [-100000, 100000].
    float top = 9000;           // World Y of the cloud top, above the base.
    float ground = 0;           // World Y of the ground that bolts strike.
    float anvil = 0;            // World Y of the anvil top. Crawlers follow its underside. 0: along the base.
    glm::vec2 anvilReach{0};    // Offset from the centre of the cloud top to the far end of the anvil, metres.
    glm::vec2 lean{0};          // Offset from `centre` to the centre of the cloud top under wind shear, metres.
    std::uint32_t seed = 0;
    LightningLook look{};
    // Concurrent storms share one sequence of flashes, so no two overlap. `total`: sum of the flashRate of all of them,
    // at most mostFlashes. 0 for a single storm. `before`: sum over the storms listed before this one.
    float before = 0, total = 0;
    bool operator==(const Storm&) const = default;
};

// The lightning of OpenSky::clouds.storms[number] as gpu::Pipeline draws it at OpenSky::time in seconds. Input for
// thunder() and flashes(). The flashRate is 0 when that storm does not flash.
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
    if (storm.age > .3f && storm.age < .95f && storm.anvil > 2 * storm.radius) { // Only a mature storm has an anvil.
        s.anvil = s.ground + sky.clouds.ceiling;
        const float wind = glm::length(sky.clouds.wind), age = std::clamp((storm.age - .25f) / .5f, 0.f, 1.f);
        if (wind > 0) {
            s.anvilReach = sky.clouds.wind * (storm.anvil * (.15f + .85f * age * age * (3 - 2 * age)) / wind);
            s.lean = sky.clouds.wind * (sky.clouds.shear * std::max(0.f, s.anvil - s.base) / wind);
        }
    }
    for (std::size_t i = 0; i < storms.size(); ++i)
        if (flashing(storms[i])) {
            if (i == number)
                s.before = s.total;
            s.total += storms[i].flashes;
        }
    return s;
}

enum class FlashKind : std::uint8_t {
    inside,  // Intracloud. Illuminates the cloud, its channels are not drawn.
    bolt,    // Cloud to ground.
    crawler, // Long horizontal arms along the underside of the cloud.
};
// A single lightning flash.
struct Flash {
    double start = 0;         // Start time, s.
    glm::dvec2 place{0};      // World X and Z at the current storm position.
    float height = 0;         // World Y of the brightest part inside the cloud.
    float strength = 1;       // Relative intensity: 1 typical, .3 faint, 2 rare.
    FlashKind kind = FlashKind::inside;
    std::uint32_t seed = 0;   // Seed of the channel geometry.
};

namespace detail {
// Time is divided into cells, and a flash can start at two places in each: at its start and flashLong later. The places
// do not depend on the rates, so a change of the rates adds or removes flashes but never moves them. A flash is dark
// after flashLong, when the next one can start.
inline constexpr double flashCell = 2, flashLong = 1; // Seconds.
[[nodiscard]] constexpr std::uint32_t flashMix(std::uint32_t a) noexcept { // Same as weather::detail::scramble.
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
// Sequence of pseudorandom numbers in [0, 1).
struct FlashDice {
    std::uint32_t state;
    double operator()() noexcept {
        state = flashMix(state + 0x9e3779b9u);
        return state / 4294967296.;
    }
};
[[nodiscard]] inline bool crawlsAbove(const Storm& s) { return s.anvil > s.base && glm::length(s.anvilReach) > 0; }
// World Y just below the cloud. The anvil is thickest above the updraft and thins toward its rim and its far end, as
// stormAnvil() in open-sky-cloud-bodies.slang draws it.
[[nodiscard]] inline float crawlHeight(const Storm& s, glm::dvec2 at) {
    if (!crawlsAbove(s))
        return s.base - 60;
    // In kilometres. The constants match ANVIL_ in open-sky-cloud-shape.slang.
    const glm::dvec2 reach = glm::dvec2(s.anvilReach) / 1000., way = glm::normalize(reach), d = (at - s.centre - glm::dvec2(s.lean)) / 1000.;
    const double r = std::max(.1f, s.radius) / 1000., end = glm::length(reach), core = std::clamp(.24e-3 * (s.anvil - s.base), .46 * r, .9 * r);
    const double root = .92 * r + 2 * (core - .46 * r), ahead = 1.25 * r * r / std::max(2., (end - 3.2 * r) / 3.1);
    const double x = glm::dot(d, way), y = d.x * way.y - d.y * way.x, down = std::max(0., x), out = std::min(1., down / end);
    const double wide = std::clamp(1.57 * ahead, root, std::max(root, .5 * end)) * (1 + down / (down + 2.4 * ahead)) * std::sqrt(1 - .9 * std::pow(out, 4));
    const double inside = std::max(0., std::min(.7 * (end - x), wide - std::abs(y)));
    const double deep = 2.8 - 1.8 * out * out + 1.2 * std::exp(-glm::dot(d, d) / (.3 * r * r));
    const double depth = glm::mix(std::min(.9 + .5 * inside, deep), (.25 + .45 * (1 - out)) * (1 + .7 * out), glm::smoothstep(.12, .5, out));
    return float(s.anvil - 1000 * depth - 150);
}
} // namespace detail

inline void validateStorm(const Storm& s) {
    const auto check = [](double v, double low, double high, const char* text) {
        if (!(v >= low && v <= high)) // Also rejects NaN.
            throw std::invalid_argument(text);
    };
    check(s.flashRate, 0, mostFlashes, "Storm::flashRate must be in [0, 60] a minute, one a second");
    check(std::abs(s.centre.x) + std::abs(s.centre.y), 0, 1e9, "Storm::centre must be finite metres within 1000000000");
    check(s.radius, 0, 100000, "Storm::radius must be in [0, 100000] metres");
    check(s.base, -100000, 100000, "Storm::base must be metres within 100000");
    check(s.top, double(s.base) + 1, 200000, "Storm::top must be above Storm::base and at most 200000 metres");
    check(s.ground, -100000, s.base, "Storm::ground must be below Storm::base");
    check(s.anvil, -100000, 200000, "Storm::anvil must be metres within 200000");
    check(std::abs(s.lean.x) + std::abs(s.lean.y), 0, 200000, "Storm::lean must be metres within 200000");
    // The factor allows for rounding of the sums.
    check(s.total, 0, mostFlashes * 1.00001, "Storm::total must be in [0, 60] a minute, one a second");
    check(s.before, 0, s.total > 0 ? s.total * 1.00001 - s.flashRate : 0, "Storm::before and Storm::flashRate must lie within Storm::total");
    validateLightningLook(s.look);
}

// All flashes that start in [from, to), in ascending order. The cost is proportional to the length of the range, which
// is at most one day. Both times must be within 1e12 seconds of zero.
[[nodiscard]] inline std::vector<Flash> flashes(const Storm& s, double from, double to) {
    validateStorm(s);
    if (!(std::abs(from) <= 1e12) || !(std::abs(to) <= 1e12)) // Also rejects NaN.
        throw std::invalid_argument("flashes needs times within 1000000000000 seconds of zero");
    if (to - from > 86400)
        throw std::invalid_argument("flashes needs a range of at most 86400 seconds, one day. After a jump in time begin at the new time");
    std::vector<Flash> found;
    if (!(s.flashRate > 0) || !(to > from))
        return found;
    using namespace detail;
    const bool shared = s.total > s.flashRate;
    const double total = shared ? s.total : s.flashRate;
    const auto last = std::int64_t(std::floor(to / flashCell));
    for (auto cell = std::int64_t(std::floor(from / flashCell)); cell <= last; ++cell) {
        const auto n = std::uint64_t(cell);
        const auto seeded = [n](std::uint32_t seed) { return FlashDice{flashMix(std::uint32_t(n) ^ flashMix(std::uint32_t(n >> 32) + seed))}; };
        // Storms of one sequence draw the same numbers here, independent of their seeds. A single storm draws its own,
        // so its flashes change once when a second storm begins to flash.
        auto common = seeded(shared ? 0x6c8e9cf5u : s.seed * 0x85ebca6bu);
        const unsigned first = common() < .5 ? 0 : 1; // Rates of up to 30 use only this place.
        for (unsigned place = 0; place < 2; ++place) {
            const double when = double(cell) * flashCell + place * flashLong;
            const double above = 30 * ((place == first ? 0 : 1) + common()); // The place is in use above this total rate.
            // Each storm owns a share of the places in proportion to its rate. Storms that grow or fade together keep
            // their shares, so none of their flashes passes to another storm.
            const double turn = total * common() - s.before;
            if (above >= total || turn < 0 || turn >= s.flashRate || when < from || when >= to)
                continue;
            auto dice = seeded(s.seed * 0x85ebca6bu + place + 1);
            Flash f;
            f.start = when;
            const double around = 2 * std::numbers::pi * dice(), out = s.radius * std::sqrt(dice());
            f.place = s.centre + glm::dvec2(std::cos(around), std::sin(around)) * out;
            f.strength = float(.35 * std::pow(6., dice()));
            const double which = dice(), tall = s.top - s.base, up = dice();
            f.kind = which < s.look.bolts ? FlashKind::bolt : which < s.look.bolts + (1 - s.look.bolts) * s.look.crawlers ? FlashKind::crawler : FlashKind::inside;
            if (f.kind == FlashKind::inside) // Keep intracloud flashes within the towers near the storm centre.
                f.place = s.centre + .3 * (f.place - s.centre);
            // Most of the charge is in the lower cloud, a smaller part in the upper.
            f.height = float(s.base + tall * (f.kind == FlashKind::bolt ? .1 + .12 * up : up < .65 ? .08 + .35 * up : .45 + .3 * up));
            if (f.kind == FlashKind::crawler && detail::crawlsAbove(s)) // Start at the updraft side of the anvil.
                f.place = s.centre + glm::dvec2(s.lean) + glm::normalize(glm::dvec2(s.anvilReach)) * (1.2 * s.radius) + .5 * (f.place - s.centre);
            if (f.kind == FlashKind::crawler)
                f.height = detail::crawlHeight(s, f.place);
            f.seed = dice.state;
            found.push_back(f);
        }
    }
    return found;
}

// Brightness of a flash `after` seconds from its start, in [0, 1]. Rises within 0.05 s, or 0.25 s for a crawler, decays
// within about half a second and is zero after one second.
[[nodiscard]] inline float flashGlow(const Flash& f, double after, const LightningLook& look = {}) {
    if (!(after > 0) || after >= detail::flashLong)
        return 0;
    const auto stroke = [](double t, double rise, double fall) {
        if (t <= 0)
            return 0.;
        const double x = std::min(1., t / rise);
        return x * x * (3 - 2 * x) * std::exp(-std::max(0., t - rise) / fall);
    };
    const double end = std::min(1., (detail::flashLong - after) / .3); // Fades to zero at flashLong.
    const double rise = f.kind == FlashKind::crawler ? .25 : .05, fall = .22, t = after / look.duration;
    if (!look.flicker || f.kind == FlashKind::crawler)
        return float(stroke(t, rise, fall) * end);
    detail::FlashDice dice{f.seed ^ 0x51ed270bu};
    double most = 0, at = 0;
    const int strokes = 2 + int(dice() * 4);
    for (int i = 0; i < strokes; ++i) { // The stroke interval does not scale with `duration`.
        most = std::max(most, (i ? .4 + .5 * dice() : 1) * stroke(after - at, .008, .05));
        at += .1 + .06 * dice();
    }
    return float(std::max(most, .12 * stroke(t, rise, fall)) * end);
}

// ---------------------------------------------------------------------------
// Channels

// A straight segment of a channel, in world metres.
struct BoltPiece {
    glm::vec3 from{0}, to{0};
    float bright = 1;  // Brightness relative to the mean of the main channel.
    float after = 0;   // Delay from the start of the flash, s.
    bool main = false; // True for channels that carry the current, false for branches that end in the air.
};
// Most segments of one BoltPath, and most separate channels with main = true in it: a bolt has one in the cloud, one to the
// ground and up to three forks, a crawler up to four arms. They limit the storage and the drawing cost of a flash.
inline constexpr std::size_t boltSegments = 2048, boltChannels = 5;
struct BoltPath {
    std::vector<BoltPiece> pieces;
    bool cut = false; // Segments beyond the limit are missing. Lower LightningLook::branches or reach.
    std::array<glm::vec3, 4> inside{}; // End points of the three main segments in the cloud, or along its underside.
    glm::vec3 base{0}, foot{0};        // Where a bolt leaves the cloud and where it strikes. Equal for other kinds.
};
// Channel geometry of a flash by midpoint displacement, constant for its lifetime. Branches and their twigs fade toward
// their ends.
//   bolt: from the cloud to the ground, with optional forks to further strike points.
//   crawler: two to four arms along the underside of the cloud, with branches at small angles.
//   inside: a mostly horizontal channel through the cloud.
[[nodiscard]] inline BoltPath boltPath(const Storm& s, const Flash& f) {
    constexpr std::size_t most = boltSegments;
    constexpr float speed = 25000; // Propagation speed of crawler arms, m/s.
    BoltPath path;
    auto& pieces = path.pieces;
    detail::FlashDice dice{f.seed};
    const auto& look = s.look;
    // Each channel has its own random sequence, so the number of branches does not change the others.
    const auto begin = [&dice, &f](std::uint32_t which) { dice.state = detail::flashMix(f.seed ^ which * 0x9e3779b9u); };
    // One draw per expression: the evaluation order of operands is unspecified, and the path must be the same on every
    // compiler.
    const auto between = [&dice](double a, double b) { return float(a + (b - a) * dice()); };
    const auto side = [&dice](float up) {
        const double x = dice() + dice() - 1, y = dice() + dice() - 1, z = dice() + dice() - 1;
        return glm::vec3(float(x), float(up * y), float(z));
    };
    const auto branches = [&](double few, double many) {
        const float each = between(few, many);
        return int(look.branches * each + dice());
    };
    using Line = std::vector<glm::vec3>;
    // Midpoint displacement in proportion to the segment length, with a larger offset in the first subdivisions. `up`
    // scales the vertical offset.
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
    // Appends a main channel with brightness variation along its length, and propagation delay when `quick` is
    // positive.
    const auto channel = [&](const Line& line, float bright, float after, float quick) {
        double shine = 1, next = 1;
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            if (pieces.size() >= most) {
                path.cut = true;
                break;
            }
            if (i % 6 == 0)
                shine = next, next = .55 * std::pow(3., dice());
            pieces.push_back({line[i], line[i + 1], bright * float(glm::mix(shine, next, double(i % 6) / 6)), after, true});
            if (quick > 0)
                after += glm::distance(line[i], line[i + 1]) / quick;
        }
    };
    // Recursively adds a branch and its twigs. Brightness falls to zero at the tip. `spread`: range of the tangent of
    // the branching angle.
    const auto grow = [&](auto&& self, const Line& from, double at, float length, float bright, glm::vec2 spread, float flat, float after, float quick, int order) -> void {
        const auto root = std::min(from.size() - 2, std::size_t(at * double(from.size() - 1)));
        const glm::vec3 a = from[root], ahead = glm::normalize(from[std::min(from.size() - 1, root + 8)] - a);
        const auto turn = float(2 * std::numbers::pi * dice());
        const glm::vec3 other = glm::normalize(glm::cross(ahead, std::abs(ahead.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        glm::vec3 way = ahead + between(spread.x, spread.y) * (std::cos(turn) * other + flat * std::sin(turn) * glm::cross(ahead, other));
        if (flat == 1) // Branches of a bolt always point downward.
            way.y = std::min(way.y - .25f, -.05f);
        way = glm::normalize(way);
        if (way.y < 0)
            length = std::min(length, .9f * std::max(1.f, a.y - s.ground) / -way.y);
        if (length < 20)
            return;
        if (pieces.size() + 8 > most) {
            path.cut = true;
            return;
        }
        if (quick > 0)
            for (std::size_t i = 0; i < root; ++i)
                after += glm::distance(from[i], from[i + 1]) / quick;
        const auto branch = broken(a, a + way * length, std::min(quick > 0 ? 60.f : 24.f, length / 5), .18f, flat == 1 ? .5f : .12f); // At least 8 segments to fade.
        const auto count = float(branch.size() - 1);
        float later = after;
        for (std::size_t i = 0; i + 1 < branch.size(); ++i) {
            if (pieces.size() >= most) {
                path.cut = true;
                break;
            }
            pieces.push_back({branch[i], branch[i + 1], bright * std::pow(1 - (float(i) + .5f) / count, 1.7f), later, false});
            if (quick > 0)
                later += glm::distance(branch[i], branch[i + 1]) / quick;
        }
        if (order < 3 && length > 60) {
            const double each = order == 1 ? .5 + 3.5 * dice() : 1.2 * dice();
            for (int twigs = int(look.branches * each + dice() * .9); twigs > 0; --twigs) {
                const double place = .08 + .8 * dice();
                const float shorter = between(.12, .5), fainter = between(.3, .65);
                self(self, branch, place, length * shorter, bright * fainter, spread, flat, after, quick, order + 1);
            }
        }
    };
    const glm::vec2 place(f.place);
    // Bias the direction toward the storm centre, so that the channel stays inside the cloud, or along the anvil for a
    // crawler above.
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
        // Two long diverging arms, and up to two shorter ones in between.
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
            for (int left = branches(3, 7); left > 0; --left) {
                const double at = .08 + .85 * std::pow(dice(), 1.2);
                const float share = between(.1, .45), bright = .3f * float(std::pow(4., dice() - .5));
                grow(grow, arm, at, look.reach * length * share, bright, {.25f, .8f}, .15f, 0, speed, 2);
            }
        }
        quarters(whole);
        return path;
    }
    // Horizontal channel through the cloud. A bolt continues from its end.
    const bool bolt = f.kind == FlashKind::bolt;
    const float half = std::max(300.f, std::min(bolt ? 1800.f : 2600.f, (bolt ? .8f : .4f) * s.radius)) * between(.5, 1);
    if (!bolt) {
        const auto line = broken(middle - half * along, middle + half * along + glm::vec3(0, half * between(-.4, .4), 0), 45, .3f, .5f);
        quarters(line);
        channel(line, 1, 0, 0);
        for (int left = branches(3, 7); left > 0; --left) {
            const double at = dice();
            const float share = between(.2, .7), bright = .25f * float(std::pow(4., dice() - .5));
            grow(grow, line, at, look.reach * half * share, bright, {.4f, 1.2f}, .8f, 0, 0, 2);
        }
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
        for (int left = branches(few, many); left > 0; --left) {
            const double at = least + (.9 - least) * std::pow(dice(), 1.5), share = std::pow(dice(), 1.8);
            grow(grow, from, at, look.reach * fall * float((.06 + .75 * share) * (1.08 - at)), bright * float((.02 + .16 * share) * std::pow(3., dice() - .5)), {.35f, 1.1f}, 1, 0, 0, 1);
        }
    };
    branched(down, 1, 0, 5, 11);
    // Further strike points of the same flash.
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

// Light emitted by a flash at a given time, for clouds, rain, haze and ground: three segments inside the cloud and, for
// a bolt, one below it.
struct FlashLights {
    std::array<glm::vec3, 4> inside{}; // World metres. See BoltPath.
    glm::vec3 base{0}, foot{0};
    float within = 0, below = 0;       // Fractions of the light emitted inside and below the cloud. Both 0: no flash.
    float intensity = 0;               // Total luminous intensity, cd. The far-field illuminance on a facing surface is
                                       // intensity / metres^2 lux, in the colour flashColor * LightningLook::color.
};
// Peak intensity of a typical flash in candela. Integrated over flashGlow (about 0.25 s) it emits 120 million lumen
// seconds, about four to five first return strokes.
inline constexpr float flashCandela = 4e7f;
inline constexpr glm::vec3 flashColor{.872f, .995f, 1.429f}; // Blackbody colour at 10000 K, linear sRGB.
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
namespace detail {
// Approximate illuminance in lux from all flashes of a sky at a position, used to detect a change of the lighting.
[[nodiscard]] inline double flashLux(const OpenSky& sky, glm::dvec3 at) {
    double lux = 0;
    for (std::size_t i = 0; i < sky.clouds.storms.size() && sky.tier != SkyTier::off; ++i)
        if (const auto s = skyStorm(sky, i); s.flashRate > 0)
            for (const auto& f : flashes(s, sky.time - flashLong, sky.time)) {
                const auto to = glm::dvec3(f.place.x, f.height, f.place.y) - at;
                lux += flashCandela * double(s.look.strength * f.strength * flashGlow(f, sky.time - f.start, s.look)) / std::max(1e5, glm::dot(to, to));
            }
    return lux;
}
} // namespace detail

// ---------------------------------------------------------------------------
// Thunder

// A thunder event for audio playback.
struct Thunder {
    double at = 0;          // Arrival time of the first sound, s.
    float distance = 0;     // Distance to the nearest part of the flash, metres.
    float rumble = 0;       // Arrival time difference between its nearest and farthest part, s. Short for close flashes.
    float loudness = 0;     // [0, 1]. 1 within 300 m, about half at 1.5 km, 0 beyond 25 km.
    glm::vec3 position{0};  // World position of the nearest part, metres.
    Flash flash{};
};
// Thunder that arrives at `listener` in [from, to) seconds, in ascending order. Call it once per frame with the
// previous and the current time. After a jump in time pass the new time as both, or the result holds all thunder in
// between, and a range of about a day or more is refused. The speed of sound is 343 m/s.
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
} // namespace raysynapse::render
