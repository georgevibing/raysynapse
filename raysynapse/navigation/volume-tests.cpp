// Ways through air and water, and many who fly there.
#include "air.hpp"
#include "flock.hpp"
#include "test-scenes.hpp"

#include <raysynapse/render/debug.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace raysynapse::navigation;

#define CHECK(...) \
    do { \
        if (!(__VA_ARGS__)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1); \
        } \
    } while (false)

namespace {
constexpr float tick = 1.f / 30;
struct Dice { // The same on every platform.
    std::uint32_t state = 1;
    float operator()() {
        state = state * 1664525 + 1013904223;
        return float(state >> 8) / 16777216.f;
    }
    glm::vec3 in(glm::vec3 low, glm::vec3 high) {
        const float x = (*this)(), y = (*this)(), z = (*this)();
        return low + (high - low) * glm::vec3(x, y, z);
    }
};
struct Sum {
    std::uint64_t value = 14695981039346656037u;
    void operator()(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        value = (value ^ bits) * 1099511628211u;
    }
    void operator()(glm::vec3 v) { (*this)(v.x), (*this)(v.y), (*this)(v.z); }
};
template <class Call> std::string refused(const Call& call) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}
// The distance to a triangle, by another way than the one that is tested: many places on it, and then finer around the best.
double away(glm::dvec3 p, const std::array<glm::dvec3, 3>& t) {
    double best = 1e30, u0 = 0, v0 = 0, step = .125;
    for (int round = 0; round < 24; ++round, step *= .5) {
        const double cu = u0, cv = v0;
        const int most = round ? 2 : 8;
        for (int i = round ? -2 : 0; i <= most; ++i)
            for (int k = round ? -2 : 0; k <= most; ++k) {
                const double u = std::clamp(cu + i * step, 0., 1.), v = std::clamp(cv + k * step, 0., 1. - u);
                const auto d = t[0] + (t[1] - t[0]) * u + (t[2] - t[0]) * v - p;
                if (const double size = d.x * d.x + d.y * d.y + d.z * d.z; size < best)
                    best = size, u0 = u, v0 = v;
            }
    }
    return std::sqrt(best);
}
double away(glm::vec3 p, const test::Level& level) {
    double best = 1e30;
    for (std::size_t i = 0; i < level.indices.size(); i += 3) {
        const std::array<glm::dvec3, 3> t{glm::dvec3(level.points[level.indices[i]]), glm::dvec3(level.points[level.indices[i + 1]]), glm::dvec3(level.points[level.indices[i + 2]])};
        const auto low = glm::min(t[0], glm::min(t[1], t[2])), high = glm::max(t[0], glm::max(t[1], t[2]));
        const auto off = glm::max(glm::max(low - glm::dvec3(p), glm::dvec3(p) - high), glm::dvec3(0));
        if (off.x * off.x + off.y * off.y + off.z * off.z < best * best)
            best = std::min(best, away(glm::dvec3(p), t));
    }
    return best;
}
test::Level boxes(std::uint32_t seed, int count = 12) {
    Dice dice{seed * 7919};
    test::Level level;
    for (int i = 0; i < count; ++i) {
        const auto size = dice.in(glm::vec3(.3f), {5, 7, 5}), at = dice.in({0, -2, 0}, {16, 12, 16});
        const float yaw = dice() < .4f ? 0 : dice() * 3, pitch = dice() < .5f ? 0 : dice();
        test::box(level, {at, yaw}, size * -.5f, size * .5f, pitch);
    }
    return level;
}
const std::vector<Room> hall{{{0, 0, 0}, {16, 12, 16}}};
bool same(detail::Air& a, detail::Air& b) { // Every cell.
    if (a.count != b.count || a.origin != b.origin)
        return false;
    for (int z = 0; z < a.count.z * 64; z += 4)
        for (int y = 0; y < a.count.y * 64; y += 4)
            for (int x = 0; x < a.count.x * 64; x += 4)
                if (a.see({x, y, z}).free != b.see({x, y, z}).free)
                    return false;
    return true;
}

// ---- What is free, and ways ----
void cells() { // Against the exact distance to every triangle.
    int inside = 0, missed = 0;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        const auto level = boxes(seed);
        Map map({.threads = 0});
        map.add({level.points, level.indices});
        const float radius = seed & 1 ? .4f : .25f;
        Volume volume(map, {.radius = radius, .rooms = hall});
        map.finish();
        auto& air = VolumeAccess::of(volume);
        Dice dice{seed};
        for (int i = 0; i < 3000; ++i) {
            const auto p = dice.in({0, 0, 0}, {16, 12, 16});
            const double far = away(p, level);
            const auto toWall = glm::min(p, glm::vec3(16, 12, 16) - p);
            const double room = double(std::min({toWall.x, toWall.y, toWall.z})), cell = double(air.skin.cell);
            const bool free = air.free(detail::Air::cellOf(air.local(p)));
            inside += free;
            CHECK(!free || (far >= double(radius) * .998 && room >= double(radius) * .998)); // Never in a wall.
            // At most the size of a cell is lost, but for places that nobody gets out of.
            if (!free && far > double(radius) + cell * 1.8 && room > double(radius) + cell)
                ++missed;
        }
    }
    std::printf("  %d free places, %d were left out\n", inside, missed);
    CHECK(inside > 5000 && missed == 0);
}
void ways() {
    test::Level level;
    test::box(level, {}, {7.5f, -1, -1}, {8.5f, 9, 17}); // A wall with room above it.
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = hall});
    map.finish();
    const auto over = air.path({2, 2, 8}, {14, 2, 8});
    CHECK(over && over.corners.size() >= 4 && over.corners.size() <= 6);
    CHECK(over.corners.front() == glm::vec3(2, 2, 8) && over.corners.back() == glm::vec3(14, 2, 8));
    const float best = 19.546f; // Of a thread around the wall that keeps .4 m away from it.
    CHECK(over.length > best * .999f && over.length < best * 1.02f);
    float sum = 0;
    for (std::size_t i = 0; i + 1 < over.corners.size(); ++i)
        sum += length(over.corners[i + 1] - over.corners[i]);
    CHECK(std::abs(sum - over.length) < 1e-3f && air.fresh(over) && air.reaches({2, 2, 8}, {14, 2, 8}));
    CHECK(air.path({2, 2, 8}, {2, 9, 3}).corners.size() == 2);
    const auto here = air.path({2, 2, 8}, {2, 2, 8});
    CHECK(here && here.length == 0);
    const auto hit = air.line({2, 2, 8}, {14, 2, 8});
    CHECK(hit.wall && hit.normal == glm::vec3(-1, 0, 0) && hit.at.x > 6.6f && hit.at.x <= 7.11f && std::abs(hit.distance - (hit.at.x - 2)) < 1e-3f);
    CHECK(!air.line({2, 10, 8}, {14, 10, 8}).wall);
    const auto slid = air.slide({2, 2, 8}, {14, 3, 9});
    CHECK(slid.x > 6.6f && slid.x < 7.11f && std::abs(slid.y - 3) < .01f && std::abs(slid.z - 9) < .01f);
    CHECK(air.slide({2, 2, 8}, {3, 2, 8}) == glm::vec3(3, 2, 8) && air.slide({8, 2, 8}, {3, 2, 8}) == glm::vec3(8, 2, 8));
    // Into the wall: the goal is the nearest free place, or there is none so near.
    const auto into = air.path({2, 2, 8}, {7.6f, 2, 8});
    CHECK(into && into.corners.back().x > 6.6f && into.corners.back().x < 7.11f);
    const auto deep = air.path({2, 2, 8}, {7.9f, 2, 8}, .3f);
    CHECK(deep.is == Is::ends && length(deep.corners.back() - glm::vec3(7.9f, 2, 8)) < 1.4f);
    CHECK(air.path({8, 2, 8}, {2, 2, 8}, .3f).is == Is::none && air.path({8, 2, 8}, {2, 2, 8}, .3f).corners.empty());
    CHECK(air.path({900, 2, 8}, {2, 2, 8}).is == Is::none && air.path({2, 2, 8}, {900, 2, 8}).is == Is::ends);
    CHECK(!air.nearest({8, 2, 8}, .3f) && air.nearest({8, 2, 8}, 2) && *air.nearest({3, 3, 3}) == glm::vec3(3));
    const float bad = never, none = bad - bad;
    CHECK(air.path({none, 0, 0}, {2, 2, 8}).is == Is::none && air.path({2, 2, 8}, {none, 2, 8}).is == Is::ends && !air.nearest({bad, 0, 0}) && !air.reaches({2, 2, 8}, {0, none, 0}));
    CHECK(air.line({2, 2, 8}, {none, 2, 8}).wall && air.slide({2, 2, 8}, {bad, 2, none}) == glm::vec3(2, 2, 8));
    Dice dice;
    glm::vec3 low(99), high(-99);
    for (int i = 0; i < 300; ++i) {
        const auto at = air.random([&] { return dice(); }, {2, 2, 8}, 4);
        CHECK(at && length(*at - glm::vec3(2, 2, 8)) <= 4 && air.reaches({2, 2, 8}, *at, .01f));
        low = glm::min(low, *at), high = glm::max(high, *at);
    }
    CHECK(low.x < .8f && high.x > 5.3f && high.y > 5.3f && high.z > 11.3f);
}
void lengths() { // Against the shortest way of many places on a fine grid, pulled tight.
    double sum = 0, worst = 0;
    int count = 0;
    Sum all;
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        const auto level = boxes(seed, 16);
        Map map({.threads = 0});
        map.add({level.points, level.indices});
        Volume volume(map, {.radius = .4f, .rooms = hall});
        map.finish();
        auto& air = VolumeAccess::of(volume);
        Dice dice{seed};
        for (int i = 0; i < 20; ++i) {
            const auto a = volume.nearest(dice.in({0, 0, 0}, {16, 12, 16}), 4), b = volume.nearest(dice.in({0, 0, 0}, {16, 12, 16}), 4);
            if (!a || !b)
                continue;
            const auto route = volume.path(*a, *b, .01f);
            CHECK((route.is == Is::complete) == volume.reaches(*a, *b, .01f) && (route.is == Is::complete || route.is == Is::ends));
            CHECK(volume.fresh(route) && route.corners.front() == *a && (!route || route.corners.back() == *b));
            for (std::size_t k = 0; k + 1 < route.corners.size(); ++k) // It touches nothing.
                for (int part = 0; part <= 20; ++part)
                    CHECK(away(route.corners[k] + (route.corners[k + 1] - route.corners[k]) * (float(part) / 20), level) > .4 * .998);
            for (const auto corner : route.corners)
                all(corner);
            if (!route || route.corners.size() < 3)
                continue;
            // The same with every other place counted fully, so that no shorter way is missed.
            air.eager = 1;
            const auto best = volume.path(*b, *a, .01f);
            air.eager = 1.1;
            const double ratio = double(route.length) / double(best.length);
            ++count, sum += ratio, worst = std::max(worst, ratio);
        }
    }
    std::printf("  %d ways with corners, %.4f of the length of a full search, %.3f at worst; sum %016llx\n", count, sum / count, worst, static_cast<unsigned long long>(all.value));
    CHECK(count > 80 && sum / count < 1.004 && worst < 1.05);
    CHECK(all.value == 0xd8386f701008657a); // The same on every platform.
}
void gaps() { // Two radii and two cells are always enough.
    for (int i = 0; i < 24; ++i) {
        const float shift = float(i) * .037f, half = .4f + .2f + 1e-3f;
        test::Level level;
        const glm::vec3 c(8, 5 + shift, 6 + shift * 1.7f);
        test::box(level, {}, {7, -9, -9}, {9, c.y - half, 29}), test::box(level, {}, {7, c.y + half, -9}, {9, 29, 29});
        test::box(level, {}, {7, -9, -9}, {9, 29, c.z - half}), test::box(level, {}, {7, -9, c.z + half}, {9, 29, 29});
        Map map({.threads = 0});
        map.add({level.points, level.indices});
        Volume air(map, {.radius = .4f, .rooms = hall});
        map.finish();
        CHECK(air.path({2, 2, 2}, {14, 9, 13}));
    }
    for (int i = 0; i < 24; ++i) { // The same between obstacles, that are turned.
        Map map({.threads = 0});
        Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {16, 1.61f, 16}}}});
        const float turn = float(i) * .1f, half = .4f + .2f * 1.4143f + 1e-3f; // The cells lie across.
        const raysynapse::navigation::test::Pose pose{{8, .5f, 8}, turn};
        for (const float side : {-1.f, 1.f})
            map.block(box({2, 9, 20}), {pose({0, 0, side * (half + 10)}), {test::cosine(turn / 2), 0, test::sine(turn / 2), 0}});
        map.finish();
        CHECK(air.path(pose({-4, .3f, 0}), pose({4, .3f, 0})));
        map.block(box({.1f, 9, .1f}), {{8, 0, 8}}), map.finish();
        CHECK(!air.path(pose({-4, .3f, 0}), pose({4, .3f, 0})));
    }
}

// ---- Worlds that change ----
void changes() {
    test::Level level;
    test::box(level, {}, {7.5f, -9, -9}, {8.5f, 20, 7}), test::box(level, {}, {7.5f, -9, 9}, {8.5f, 20, 25}); // A gap between z = 7 and 9.
    Map map({.threads = 0});
    const auto ground = map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = hall});
    map.finish();
    const glm::vec3 a(2, 2, 2), b(14, 9, 14);
    const auto way = air.path(a, b);
    CHECK(way && air.stats().islands == 1 && air.stats().waiting == 0);
    const auto door = map.door(box({1, 40, 2}), {{8, 5, 8}});
    CHECK(air.fresh(way)); // Not before the update.
    map.finish();
    CHECK(!air.fresh(way) && !air.reaches(a, b) && air.path(a, b).is == Is::ends && air.stats().islands == 2);
    map.open(door, true), map.finish();
    CHECK(air.fresh(way) && air.path(a, b).corners == way.corners);
    map.open(door, false), map.finish();
    CHECK(!air.reaches(a, b));
    map.remove(door), map.finish();
    CHECK(air.reaches(a, b));
    const auto block = map.block(box({3, 3, 3}), {{8, 1.5f, 8}}); // One gets over it.
    map.finish();
    const auto over = air.path(a, {14, 2, 14});
    CHECK(over && std::ranges::any_of(over.corners, [](glm::vec3 p) { return p.y > 3.4f; }));
    const auto saved = map.save();
    map.remove(block), map.finish();
    CHECK(air.path(a, {14, 2, 14}).length < over.length - .1f);
    CHECK(map.restore(saved));
    map.finish();
    CHECK(air.path(a, {14, 2, 14}).corners == over.corners);
    const auto more = map.add({level.points, level.indices}, {{0, 0, 8}}); // Another wall that closes the gap.
    map.finish();
    CHECK(!air.reaches(a, b));
    map.remove(more), map.remove(ground), map.finish();
    CHECK(air.line({2, 2, 8}, {14, 2, 8}).wall); // The block is still there.
    map.remove(Obstacle{block.number, map.id()}), map.finish();
    CHECK(!air.line({2, 2, 8}, {14, 2, 8}).wall && air.stats().bytes < 100000);
    // Zones and platforms have no effect on a volume.
    map.mark(box({9, 9, 9}), {{8, 5, 8}}, 3);
    const auto ship = map.platform({{8, 5, 8}});
    map.add({level.points, level.indices}, {}, 1, ship), map.block(box({9, 9, 9}), {}, true, ship);
    map.finish();
    CHECK(!air.line(a, b).wall && map.problems().empty());
}
void edits() { // Many changes while the game runs end in what a new volume has.
    const auto level = boxes(3);
    const auto more = boxes(5, 4);
    std::array<std::uint64_t, 2> sums{};
    for (unsigned threads = 0; threads < 2; ++threads) {
        Map map({.threads = threads * 2});
        map.add({level.points, level.indices});
        Volume volume(map, {.radius = .4f, .rooms = hall, .searched = 60});
        Dice dice{9};
        std::vector<Obstacle> blocks;
        std::vector<Door> doors;
        std::vector<Ground> grounds;
        std::vector<Ticket> tickets;
        Sum sum;
        int answered = 0;
        for (int step = 0; step < 400; ++step) {
            const auto at = dice.in({0, 0, 0}, {16, 12, 16});
            const float what = dice(), size = .5f + dice() * 3;
            if (what < .1f)
                blocks.push_back(map.block(what < .05f ? box({size, size * 2, 1}) : cylinder(size, size), {at}));
            else if (what < .18f && !blocks.empty())
                map.remove(blocks.back()), blocks.pop_back();
            else if (what < .22f)
                doors.push_back(map.door(box({size, 3, size}), {at}));
            else if (what < .3f && !doors.empty())
                map.open(doors.back(), !map.isOpen(doors.back()));
            else if (what < .32f)
                grounds.push_back(map.add({more.points, more.indices}, {{size, 0, 0}}));
            else if (what < .34f && !grounds.empty())
                map.remove(grounds.back()), grounds.pop_back();
            if (step % 5 == 0)
                tickets.push_back(volume.find(at, dice.in({0, 0, 0}, {16, 12, 16})));
            map.update();
            for (auto& ticket : tickets)
                if (const auto route = volume.take(ticket)) {
                    CHECK(volume.fresh(*route) || route->is == Is::none); // The route is valid in the step in which it is given out.
                    ++answered, sum(float(step)), ticket = {};
                    for (const auto corner : route->corners)
                        sum(corner);
                }
            std::erase(tickets, Ticket{});
        }
        for (int step = 0; step < 200; ++step)
            map.update();
        CHECK(volume.stats().waiting == 0 && answered > 60);
        Volume other(map, {.radius = .4f, .rooms = hall});
        map.finish();
        CHECK(same(VolumeAccess::of(volume), VolumeAccess::of(other)) && volume.bake() == other.bake() && volume.stats().islands == other.stats().islands);
        sums[threads] = sum.value;
#ifdef __EMSCRIPTEN__
        sums[1] = sum.value;
        break;
#endif
    }
    std::printf("  sum %016llx\n", static_cast<unsigned long long>(sums[0]));
    CHECK(sums[0] == sums[1] && sums[0] == 0x0056e0dbaeaeb4da);
}
void files() {
    const auto level = boxes(4);
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    const VolumeSettings settings{.radius = .4f, .rooms = hall};
    Volume built(map, settings);
    map.block(box({2, 2, 2}), {{8, 6, 8}}), map.finish();
    const auto bytes = built.bake();
    // Into a map that has only the block.
    Map empty({.threads = 0});
    const auto block = empty.block(box({2, 2, 2}), {{8, 6, 8}});
    auto loads = settings;
    loads.built = false;
    Volume loaded(empty, loads);
    empty.finish();
    CHECK(loaded.path({2, 9, 2}, {14, 9, 14}).is == Is::none);
    const auto report = loaded.load(bytes);
    CHECK(report && report.tiles == built.stats().cubes);
    CHECK(same(VolumeAccess::of(built), VolumeAccess::of(loaded)) && loaded.bake() == bytes); // At once, also around the block.
    empty.finish();
    CHECK(same(VolumeAccess::of(built), VolumeAccess::of(loaded)) && loaded.bake() == bytes);
    empty.remove(block), empty.finish();
    CHECK(!same(VolumeAccess::of(built), VolumeAccess::of(loaded)) && loaded.bake() == bytes);
    // By and by, and a part leaves again.
    Volume streamed(empty, loads);
    CHECK(streamed.stream(built.bake({{-never, -never}, {8, never}})));
    CHECK(streamed.stats().waiting > 0);
    for (int i = 0; i < 100; ++i)
        empty.update();
    CHECK(streamed.stats().waiting == 0 && streamed.stats().cubes > 0 && streamed.stats().cubes < built.stats().cubes);
    const auto start = streamed.nearest({1, 9, 1}, 4);
    CHECK(start);
    const auto part = streamed.path(*start, {15, 9, 15});
    CHECK(part.is == Is::notLoaded && !part.corners.empty() && part.corners.back().x < 13.f);
    CHECK(streamed.stream(built.bake({{8, -never}, {never, never}})));
    for (int i = 0; i < 100; ++i)
        empty.update();
    CHECK(streamed.bake() == bytes);
    streamed.unload({{8, -never}, {never, never}});
    for (int i = 0; i < 100; ++i)
        empty.update();
    CHECK(streamed.path(*start, {15, 9, 15}).is == Is::notLoaded && streamed.stats().cubes < built.stats().cubes);
    // Damaged ones, and those that are for something else.
    CHECK(loaded.load({}).why.find("Volume::bake()") != std::string::npos && loaded.load(map.bake()).why.find("Volume::bake()") != std::string::npos);
    auto large = settings;
    large.radius = .5f;
    CHECK(Volume(map, large).load(bytes).why.find("baked for a radius of 0.4 m") != std::string::npos);
    Dice dice;
    for (int i = 0; i < 400; ++i) {
        auto broken = bytes;
        if (i & 1)
            broken.resize(std::size_t(dice() * float(bytes.size())));
        else
            broken[std::size_t(dice() * float(bytes.size()))] ^= std::byte(1 << (i / 2 % 8));
        Volume other(empty, loads);
        CHECK(!other.load(broken) || broken == bytes);
        (void)other.path({2, 9, 2}, {14, 9, 14}), (void)other.bake();
    }
}
void rooms() { // Water with a surface, and a tunnel between two lakes.
    test::Level level;
    test::box(level, {}, {0, -10, 0}, {40, -9, 20});
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume water(map, {.radius = .5f, .rooms = {{{0, -9, 0}, {15, 0, 20}}, {{25, -9, 0}, {40, -2, 20}}, {{15, -8, 9}, {25, -5, 12}}}});
    Volume air(map, {.radius = .5f, .rooms = {{{0, 0, 0}, {40, 20, 20}}}});
    map.finish();
    const auto route = water.path({3, -1, 3}, {38, -3, 18});
    CHECK(route && route.corners.size() >= 4);
    for (std::size_t i = 0; i + 1 < route.corners.size(); ++i)
        for (int k = 0; k <= 20; ++k) {
            const auto p = route.corners[i] + (route.corners[i + 1] - route.corners[i]) * (float(k) / 20);
            CHECK(p.y <= -.499f && p.y >= -8.501f && (p.x < 14.51f || p.x > 25.49f || (p.y > -7.51f && p.y < -5.49f && p.z > 9.49f && p.z < 11.51f)));
        }
    CHECK(!water.nearest({3, 5, 3}) && water.nearest({3, .5f, 3}, 2)->y < -.499f && air.nearest({3, -.5f, 3}, 2)->y > .499f);
    CHECK(air.path({3, 1, 3}, {38, 3, 18}).corners.size() == 2 && !air.reaches({3, 5, 3}, {3, -5, 3}));
}
void wrongUse() {
    Map map({.threads = 0});
    const auto why = [&](VolumeSettings s) { return refused([&] { Volume volume(map, s); }); };
    CHECK(why({.radius = 0, .rooms = hall}).find("VolumeSettings::radius is 0 m. It must be more than 0 and at most 1000 m") != std::string::npos && why({.radius = 2000, .rooms = hall}).find("is 2e+03 m") != std::string::npos);
    CHECK(why({}).find("VolumeSettings::rooms is empty") != std::string::npos);
    CHECK(why({.rooms = {{{0, 0, 0}, {0, 1, 1}}}}).find("high corner") != std::string::npos);
    CHECK(why({.rooms = hall, .cell = .001f}).find("VolumeSettings::cell is 0.001 m") != std::string::npos);
    CHECK(why({.radius = .1f, .rooms = {{glm::vec3(-9e4f), glm::vec3(9e4f)}}}).find("4 million") != std::string::npos);
    CHECK(why({.rooms = hall, .searched = 0}).find("searched") != std::string::npos);
    CHECK(why({.radius = -never, .rooms = hall}) != "" && why({.rooms = {{glm::vec3(never), glm::vec3(1)}}}) != "");
    Volume air(map, {.rooms = hall});
    map.finish();
    Volume other(map, {.rooms = hall});
    const auto ticket = air.find({2, 2, 2}, {9, 9, 9});
    map.update();
    CHECK(!other.take(ticket) && !air.take({ticket.number + 1, ticket.map}));
    CHECK(air.take(ticket) && !air.take(ticket));
    air.forget(air.find({2, 2, 2}, {9, 9, 9})), air.forget({}), air.forget({99, 99});
    CHECK(refused([&] { Flock flock(air, {.most = 0}); }).find("FlockSettings::most") != std::string::npos);
    Flock flock(air, {.most = 1});
    CHECK(refused([&] { (void)flock.add({.radius = 1}); }).find("FlyerSettings::radius is 1 m, and its volume was made for 0.5 m") != std::string::npos);
    CHECK(refused([&] { (void)flock.add({.speed = -1}); }).find("speed of 0 or more") != std::string::npos);
    const auto one = flock.add({.at = {2, 2, 2}});
    CHECK(refused([&] { (void)flock.add({}); }).find("FlockSettings::most allows more") != std::string::npos);
    flock.go({one.number + 1, one.map}, {3, 3, 3}), flock.stop({one.number, one.map + 1});
    CHECK(map.problems().size() == 2 && map.problems()[0] == "go() was given a member that is not in the flock");
    const float none = never - never;
    flock.go(one, {none, 0, 0}), flock.place(one, {0, never, 0}), flock.moved(one, {none, 0, 0}, {}), flock.update(none), flock.update(-1), flock.update(0);
    CHECK(flock.state(one).at == glm::vec3(2) && flock.state(one).doing == Doing::standing && flock.state({7, 7}).member == Member{});
    // Whatever is left when the volume, or the map, is gone does nothing.
    auto short_ = std::make_unique<Volume>(map, VolumeSettings{.rooms = hall});
    map.finish();
    Flock late(*short_);
    const auto bird = late.add({.at = {2, 2, 2}});
    late.go(bird, {9, 9, 9}), short_.reset(), late.update(tick), late.go(bird, {2, 2, 2}), late.remove(bird);
    auto gone = std::make_unique<Map>(Settings{.threads = 0});
    Volume left(*gone, {.rooms = hall});
    gone->finish(), gone.reset();
    CHECK(left.path({2, 2, 2}, {9, 9, 9}));
    auto moved = std::move(air);
    CHECK(moved.path({2, 2, 2}, {9, 9, 9}));
}

// ---- Many ----
struct Flown {
    float seconds = 0, deep = 0, held = 0;
    std::uint64_t sum = 0;
};
// Until all are there. Nobody is ever in a wall.
Flown fly(Map& map, Volume& volume, Flock& flock, float most, const std::function<void(int)>& each = {}) {
    Flown out;
    Sum sum;
    auto& air = VolumeAccess::of(volume);
    for (int step = 0; step < int(most / tick); ++step) {
        if (each)
            each(step);
        map.update(), flock.update(tick);
        const auto all = flock.flyers();
        bool there = true;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& f = all[i];
            there = there && f.doing != Doing::going;
            CHECK(air.free(detail::Air::cellOf(air.local(f.at))) && std::abs(length(f.facing) - 1) < 1e-3f);
            out.held = std::max(out.held, f.held);
            for (std::size_t k = i + 1; k < all.size(); ++k)
                out.deep = std::max(out.deep, 1 - length(all[k].at - f.at) / (2 * air.settings.radius));
            sum(f.at);
        }
        out.seconds = float(step + 1) * tick;
        if (there)
            break;
    }
    out.sum = sum.value;
    return out;
}
void meeting() { // From all sides through one point to the other side.
    Map map({.threads = 0});
    Volume air(map, {.radius = .4f, .rooms = {{glm::vec3(-20), glm::vec3(20)}}});
    map.finish();
    Flock flock(air);
    std::vector<glm::vec3> goals;
    for (int i = 0; i < 100; ++i) {
        const float y = 1 - 2 * (float(i) + .5f) / 100, side = std::sqrt(1 - y * y), turn = 2.39996323f * float(i);
        const glm::vec3 at = glm::vec3(test::cosine(turn) * side, y, test::sine(turn) * side) * 15.f;
        goals.push_back(-at), flock.go(flock.add({.at = at, .speed = 5}), -at);
    }
    const auto got = fly(map, air, flock, 30);
    std::printf("  100 through one point: %.1f s, %.2f of a body into each other; sum %016llx\n", double(got.seconds), double(got.deep), static_cast<unsigned long long>(got.sum));
    for (std::size_t i = 0; i < goals.size(); ++i)
        CHECK(flock.flyers()[i].doing == Doing::arrived && length(flock.flyers()[i].at - goals[i]) < .15f);
    CHECK(got.seconds < 14 && got.deep < .12f && got.sum == 0x0ff4edc8ded727f2);
}
void tunnel() { // 24 from each side through a hole that is three bodies wide.
    test::Level level;
    test::box(level, {}, {-2, -30, -30}, {2, 30, -1.5f}), test::box(level, {}, {-2, -30, 1.5f}, {2, 30, 30}), test::box(level, {}, {-2, -30, -1.5f}, {2, -1.5f, 1.5f}), test::box(level, {}, {-2, 1.5f, -1.5f}, {2, 30, 1.5f});
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = {{{-20, -10, -10}, {20, 10, 10}}}});
    map.finish();
    Flock flock(air);
    for (int i = 0; i < 48; ++i) {
        const glm::vec3 at((i & 1 ? 1.f : -1.f) * (10 + float(i / 2 / 9) * 1.5f), float(i / 2 % 3) * 1.5f - 1.5f, float(i / 2 / 3 % 3) * 1.5f - 1.5f);
        flock.go(flock.add({.at = at, .speed = 5}), {-at.x, at.y, at.z});
    }
    const auto got = fly(map, air, flock, 60);
    std::printf("  48 through a hole: %.1f s, %.2f of a body into each other\n", double(got.seconds), double(got.deep));
    CHECK(got.seconds < 25 && got.deep < .15f);
    for (const auto& f : flock.flyers())
        CHECK(f.doing == Doing::arrived);
}
void together() {
    Map map({.threads = 0});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {60, 30, 30}}}});
    map.finish();
    Flock flock(air);
    std::vector<Member> all;
    for (int i = 0; i < 60; ++i)
        all.push_back(flock.add({.at = {4 + float(i % 4) * 1.2f, 4 + float(i / 4 % 4) * 1.2f, 4 + float(i / 16) * 1.2f}, .speed = i == 7 ? 4.f : 6.f}));
    flock.go(all, {50, 15, 15});
    const auto got = fly(map, air, flock, 40);
    CHECK(got.seconds < 16 && got.seconds > 11 && got.deep < .05f);
    glm::vec3 middle(0);
    for (const auto& f : flock.flyers()) {
        CHECK(f.doing == Doing::arrived);
        middle += f.at / 60.f;
        for (const auto& o : flock.flyers())
            CHECK(o.member == f.member || length(o.at - f.at) > .79f); // Each has a place of its own.
    }
    CHECK(length(middle - glm::vec3(50, 15, 15)) < .8f);
    // All to the same place, one by one: those that come later stay around it.
    for (const auto one : all)
        flock.go(one, {10, 15, 15});
    const auto packed = fly(map, air, flock, 60);
    float wide = 0;
    for (const auto& f : flock.flyers()) {
        CHECK(f.doing == Doing::arrived);
        wide = std::max(wide, length(f.at - glm::vec3(10, 15, 15)));
    }
    std::printf("  60 to one place: %.1f s, a ball of %.1f m\n", double(packed.seconds), double(wide));
    CHECK(packed.seconds < 25 && wide < 4.5f);
}
void orders() {
    Map map({.threads = 0});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {60, 30, 30}}}});
    map.finish();
    Flock flock(air);
    const auto steps = [&](int count) {
        for (int i = 0; i < count; ++i)
            map.update(), flock.update(tick);
    };
    const auto one = flock.add({.at = {5, 5, 5}, .speed = 6, .tag = 42});
    CHECK(flock.state(one).tag == 42 && flock.state(one).doing == Doing::standing);
    flock.go(one, {50, 5, 5});
    CHECK(flock.state(one).doing == Doing::going && std::abs(flock.state(one).left - 45) < .1f);
    steps(90);
    auto now = flock.state(one);
    CHECK(length(now.velocity) > 5.9f && length(now.velocity) < 6.1f && now.facing.x > .999f && now.held == 0);
    flock.go(one, {now.at.x, 25, 5}); // Up, in a curve.
    float most = 0;
    for (int i = 0; i < 60; ++i) {
        const auto before = flock.state(one).velocity;
        steps(1), most = std::max(most, length(flock.state(one).velocity - before) / tick);
    }
    CHECK(most < 10.5f && flock.state(one).facing.y > .99f);
    flock.stop(one), steps(60);
    now = flock.state(one);
    CHECK(now.doing == Doing::standing && length(now.velocity) < .01f);
    // After another, who is not caught.
    const auto two = flock.add({.at = {5, 5, 25}, .speed = 8});
    flock.follow(two, one, 3), flock.go(one, {50, 25, 25}), steps(300);
    CHECK(flock.state(one).doing == Doing::arrived && flock.state(two).doing == Doing::arrived && std::abs(length(flock.state(two).at - flock.state(one).at) - 3) < .7f);
    flock.remove(one), steps(3);
    CHECK(flock.flyers().size() == 1 && flock.state(two).doing == Doing::standing && flock.state(one).member == Member{});
    flock.place(two, {30, 10, 10});
    CHECK(flock.state(two).at == glm::vec3(30, 10, 10));
    // A goal that moves, on a platform.
    const auto ship = map.platform({{40, 10, 10}});
    flock.go(two, {0, 3, 0}, {.on = ship});
    for (int i = 0; i < 300; ++i)
        map.drive(ship, {{40, 10, 10 + float(i) * .03f}}), steps(1);
    CHECK(length(flock.state(two).at - glm::vec3(40, 13, 19)) < .5f);
    flock.go(two, {0, 3, 0}, {.on = ship}), map.remove(ship), steps(2);
    CHECK(flock.state(two).doing == Doing::standing);
    // The game moves it: a body that is slow to turn.
    const auto body = flock.add({.at = {10, 10, 10}, .speed = 5, .driven = true});
    flock.go(body, {30, 20, 20});
    glm::vec3 at(10), velocity(0);
    for (int i = 0; i < 400; ++i) {
        steps(1), velocity += (flock.state(body).wanted - velocity) * .1f, at += velocity * tick;
        flock.moved(body, at, velocity);
    }
    CHECK(flock.state(body).doing == Doing::arrived && length(at - glm::vec3(30, 20, 20)) < .5f);
    // Heavier ones have the right of way, and who is in the way comes back.
    const auto post = flock.add({.at = {30, 5, 5}, .weight = .1f}), heavy = flock.add({.at = {20, 5, 5}, .speed = 5, .weight = 1000});
    flock.go(heavy, {40, 5, 5});
    float aside = 0, off = 0;
    for (int i = 0; i < 240; ++i)
        steps(1), aside = std::max(aside, length(flock.state(post).at - glm::vec3(30, 5, 5))), off = std::max(off, std::abs(flock.state(heavy).at.y - 5) + std::abs(flock.state(heavy).at.z - 5));
    CHECK(aside > .3f && off < .05f && length(flock.state(post).at - glm::vec3(30, 5, 5)) < .12f && flock.state(post).doing == Doing::standing);
    CHECK(map.problems().empty());
}
void surprises() { // Doors close in front of them, and things are put on them.
    test::Level level;
    test::box(level, {}, {9.5f, -9, -9}, {10.5f, 30, 4}), test::box(level, {}, {9.5f, -9, 6}, {10.5f, 30, 14}), test::box(level, {}, {9.5f, -9, 16}, {10.5f, 30, 40});
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {20, 10, 20}}}});
    const auto near = map.door(box({1, 20, 2}), {{10, 5, 5}}), far = map.door(box({1, 20, 2}), {{10, 5, 15}});
    map.open(near, true), map.open(far, true), map.finish();
    Flock flock(air);
    std::vector<Member> all;
    for (int i = 0; i < 12; ++i)
        all.push_back(flock.add({.at = {1.5f + float(i % 3), 2 + float(i / 3), 3}, .speed = 4}));
    for (const auto one : all)
        flock.go(one, {18, 5, 3}, {.stop = 2});
    const auto got = fly(map, air, flock, 60, [&](int step) {
        if (step == 45)
            map.open(near, false); // Now they go to the far one.
        if (step == 120)
            map.open(far, false);
        if (step == 170)
            map.open(near, true);
    });
    CHECK(got.seconds > 8 && got.seconds < 20);
    for (const auto& f : flock.flyers())
        CHECK(f.doing == Doing::arrived && f.at.x > 11);
    // No way at all: to the nearest place, and on when there is one.
    map.open(near, false), map.finish();
    const auto one = all[0];
    flock.go(one, {2, 5, 3}), fly(map, air, flock, 30);
    CHECK(flock.state(one).doing == Doing::stopped && flock.state(one).why == Why::unreachable && flock.state(one).at.x > 10.8f);
    map.open(near, true);
    for (int i = 0; i < 400; ++i)
        map.update(), flock.update(tick);
    CHECK(flock.state(one).doing == Doing::arrived && flock.state(one).at.x < 2.5f);
    const auto block = map.block(box({3, 3, 3}), {flock.state(one).at});
    for (int i = 0; i < 90; ++i)
        map.update(), flock.update(tick);
    auto& cells_ = VolumeAccess::of(air);
    CHECK(cells_.free(detail::Air::cellOf(cells_.local(flock.state(one).at))) && length(flock.state(one).velocity) < .1f);
    flock.go(one, {2, 5, 9}), map.remove(block);
    for (int i = 0; i < 120; ++i)
        map.update(), flock.update(tick);
    CHECK(flock.state(one).doing == Doing::arrived);
    // Somebody heavy rests where it wants to come out.
    for (std::size_t i = 1; i < all.size(); ++i)
        flock.remove(all[i]);
    const auto place = flock.state(one).at;
    map.block(box({3, 3, 3}), {place}), map.finish();
    const auto out = air.nearest(place, 10);
    CHECK(out);
    flock.add({.at = *out, .weight = 1000});
    for (int i = 0; i < 90; ++i)
        map.update(), flock.update(tick);
    CHECK(cells_.free(detail::Air::cellOf(cells_.local(flock.state(one).at))));
}
void saves() {
    const auto level = boxes(6);
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .3f, .rooms = hall});
    map.finish();
    Flock flock(air);
    Dice dice;
    for (int i = 0; i < 40; ++i) {
        const auto one = flock.add({.at = dice.in({1, 1, 1}, {15, 11, 15}), .speed = 3 + dice(), .tag = std::uint64_t(i)});
        if (i % 5)
            flock.go(one, dice.in({1, 1, 1}, {15, 11, 15}));
    }
    flock.follow(flock.flyers()[0].member, flock.flyers()[1].member);
    for (int i = 0; i < 50; ++i)
        map.update(), flock.update(tick);
    flock.remove(flock.flyers()[3].member);
    const auto bytes = flock.save();
    std::array<std::uint64_t, 2> sums{};
    for (auto& sum : sums) {
        Volume again(map, {.radius = .3f, .rooms = hall});
        map.finish();
        Flock other(again);
        CHECK(other.restore(bytes) && other.flyers().size() == 39 && other.save() == bytes);
        for (std::size_t i = 0; i < 39; ++i)
            CHECK(other.flyers()[i].at == flock.flyers()[i].at && other.flyers()[i].doing == flock.flyers()[i].doing && other.flyers()[i].tag == flock.flyers()[i].tag);
        sum = fly(map, again, other, 30).sum;
        for (const auto& f : other.flyers())
            CHECK(f.doing != Doing::going);
    }
    CHECK(sums[0] == sums[1]);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        auto broken = bytes;
        broken[i] ^= std::byte(1 << i % 8);
        CHECK(!flock.restore(broken) && flock.save() == bytes);
    }
    CHECK(!flock.restore({}) && !flock.restore(map.save()) && !flock.restore(std::span(bytes).first(bytes.size() / 2)));
    CHECK(!Flock(air, {.most = 10}).restore(bytes));
}
void drawing() {
    const auto level = boxes(2);
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = hall});
    map.finish();
    raysynapse::render::DebugLines lines;
    air.draw(lines, {8, 6, 8}, 6);
    const auto count = lines.lines().size();
    CHECK(count > 500);
    for (const auto& line : lines.lines()) // Around the eye, and not further.
        CHECK(length(line.from - glm::vec3(8, 6, 8)) < 7);
    Flock flock(air);
    const auto one = flock.add({.at = {1, 11, 1}});
    flock.go(one, {15, 11, 15}), map.update(), flock.update(tick);
    flock.draw(lines, {8, 6, 8});
    CHECK(lines.lines().size() > count + 20);
    raysynapse::render::DebugLines other;
    air.draw(other, {900, 0, 0}, 6), flock.draw(other, {900, 0, 0});
    CHECK(other.lines().empty());
}

void play(Map& map, Flock& flock, int steps, const std::function<void()>& before = {}) {
    while (steps--) {
        if (before)
            before();
        map.update(), flock.update(tick);
    }
}
void waiting() { // Whoever has no way goes when there is one, and nobody stands for long.
    const glm::vec3 from(-20, 5, 0), goal(20, 5, 0);
    const std::vector<Room> space{{{-40, 0, -40}, {40, 40, 40}}};
    for (const int what : {0, 1, 2}) { // A wall is removed, a door opens, and one opens while other things are being built.
        Map map({.threads = 0});
        test::Level wall, plug;
        test::box(wall, {}, {-1, 0, -40}, {1, 40, -4}), test::box(wall, {}, {-1, 0, 4}, {1, 40, 40}), test::box(wall, {}, {-1, 8, -4}, {1, 40, 4}), test::box(plug, {}, {-1, 0, -4}, {1, 8, 4});
        map.add({wall.points, wall.indices});
        Ground ground;
        Door door;
        if (what)
            door = map.door(box({2, 8, 8}), {{0, 4, 0}});
        else
            ground = map.add({plug.points, plug.indices});
        Volume air(map, {.radius = .5f, .rooms = space});
        map.finish();
        Flock flock(air);
        const auto bird = flock.add({.at = from});
        flock.go(bird, goal);
        Obstacle lift;
        float height = 30;
        play(map, flock, 200, [&] {
            if (what == 2)
                map.remove(lift), height = height > 34 ? 30 : height + .1f, lift = map.block(box({70, 1, 70}), {{0, height, 0}});
        });
        CHECK(flock.state(bird).why == Why::unreachable);
        what ? map.open(door, true) : map.remove(ground);
        play(map, flock, 600);
        CHECK(flock.state(bird).doing == Doing::arrived && length(flock.state(bird).at - goal) < .2f);
    }
    { // The world is built while the game plays.
        Map map({.threads = 0});
        test::Level level;
        test::box(level, {}, {-1, 0, -30}, {1, 30, 30}), map.add({level.points, level.indices});
        Volume air(map, {.radius = .5f, .rooms = space});
        Flock flock(air);
        const auto bird = flock.add({.at = from});
        flock.go(bird, goal), play(map, flock, 900);
        CHECK(flock.state(bird).doing == Doing::arrived);
    }
    // Two hundred at once in a town follow a target that moves: each gets a new goal in every step.
    const auto level = test::town(3, 1);
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {66, 40, 66}}}});
    map.finish();
    for (const bool hunt : {false, true}) {
        Flock flock(air);
        Dice dice;
        std::vector<Member> who;
        std::vector<glm::vec3> homes;
        for (int i = 0; i < 200; ++i) {
            const auto at = air.random([&] { return dice(); }, {2, 3, 2}, 90).value();
            who.push_back(flock.add({.at = at})), homes.push_back(flock.state(who.back()).at);
        }
        const auto runner = [&](int step) { return glm::vec3(62, 25 + 5 * test::sine(float(step) * .05f), 33 + 25 * test::cosine(float(step) * .05f)); };
        if (!hunt)
            flock.go(who, runner(0));
        int step = 0;
        play(map, flock, hunt ? 90 : 40, [&] {
            if (++step; hunt)
                for (const auto one : who)
                    flock.go(one, runner(step));
        });
        const auto late = std::ranges::count_if(flock.flyers(), [&](const Flyer& f) { const auto i = std::size_t(&f - flock.flyers().data()); return length(f.at - homes[i]) < .3f && length(f.at - runner(step)) > 8; });
        CHECK(late <= 2);
    }
}
void unloading() { // Parts of the air come and go, in any order.
    const VolumeSettings settings{.radius = .5f, .rooms = {{{0, 0, 0}, {128, 16, 16}}}, .built = false};
    const auto baked = [&](bool wall) { // With a wall in the second cube, or without.
        Map map({.threads = 0});
        test::Level level;
        if (wall)
            test::box(level, {}, {23, 0, 0}, {25, 16, 16}), map.add({level.points, level.indices});
        auto built = settings;
        built.built = true;
        Volume air(map, built);
        map.finish();
        return air.bake();
    };
    const auto open = baked(false), walled = baked(true);
    const glm::vec3 a(20, 8, 8), b(28, 8, 8);
    for (int kind = 0; kind < 6; ++kind) {
        Map map({.threads = 0});
        Volume air(map, settings);
        const auto run = [&](int steps) { while (steps--) map.update(); };
        const auto beam = [&] { return map.block(box({120, 1, 1}), {{64, 15, 8}}); }; // In eight cubes, which takes some steps.
        const auto crate = [&](glm::vec3 at) { map.block(box({1, 1, 1}), {at}); };
        if (kind == 0) { // What is loaded after an unload() stays.
            CHECK(air.load(open));
            air.unload({});
            CHECK(air.load(walled));
            const auto cubes = air.stats().cubes;
            run(300);
            CHECK(cubes && air.stats().cubes == cubes);
        } else if (kind == 1) { // An older stream() does not replace it.
            CHECK(air.stream(open));
            CHECK(air.load(walled));
            run(300);
            CHECK(air.line(a, b).wall);
        } else if (kind == 2) { // What is on its way leaves too.
            crate({24, 8, 8});
            CHECK(air.stream(open));
            run(1), air.unload({}), run(300);
            CHECK(!air.stats().cubes);
        } else if (kind == 3) { // What is unloaded stays away when something is put there.
            CHECK(air.load(open));
            beam(), run(1), air.unload({}), run(3), crate({24, 8, 8}), run(300);
            CHECK(!air.stats().cubes);
        } else if (kind == 4) { // And what is new does not become the old one again.
            CHECK(air.load(open));
            const auto one = beam();
            run(1), map.remove(one), run(2);
            CHECK(air.stream(walled));
            run(4), crate({30, 2, 8}), run(300);
            CHECK(air.line(a, b).wall);
        } else { // A file for other rooms.
            auto lower = settings;
            lower.rooms[0].high.y = 12;
            Volume other(map, lower);
            const auto report = other.load(open);
            CHECK(!report && report.tiles == 0 && report.refused[0].why.find("rooms") != std::string::npos);
            lower.rooms = {{{40, 0, 0}, {128, 16, 16}}, {{0, 0, 0}, {40, 16, 16}}}; // The same air in two parts is another one only where they meet.
            Volume parts_(map, lower);
            CHECK(parts_.load(open).refused.size() == 1);
        }
    }
    // Who sits there waits, and flies through no wall.
    Map map({.threads = 0});
    Volume air(map, settings);
    CHECK(air.load(walled));
    Flock flock(air);
    const auto sits = flock.add({.at = {5, 8, 8}}), flies = flock.add({.at = {3, 4, 8}});
    flock.go(flies, {20, 4, 8}), play(map, flock, 20), air.unload({{0, 0}, {32, 16}}), play(map, flock, 200);
    CHECK(length(flock.state(sits).at - glm::vec3(5, 8, 8)) < .01f && flock.state(flies).at.x < 20);
    CHECK(air.stream(walled));
    play(map, flock, 300);
    CHECK(length(flock.state(sits).at - glm::vec3(5, 8, 8)) < .01f && flock.state(flies).doing == Doing::arrived);
    Map other({.threads = 0}); // A ticket is good for the one that gave it.
    Volume above(other, settings);
    const auto ticket = above.find({1, 1, 1}, {9, 9, 9});
    other.find({1, 1, 1}, {9, 9, 9}), other.update();
    CHECK(!other.take(ticket) && above.take(ticket));
}
void resting() { // Everybody comes to rest, wherever in the world.
    Map map({.threads = 0});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {30, 20, 30}}}});
    map.finish();
    for (const bool together_ : {false, true}) {
        Flock flock(air);
        Dice dice;
        std::vector<Member> who;
        for (int i = 0; i < 40; ++i)
            who.push_back(flock.add({.at = dice.in({1, 1, 1}, {29, 19, 29})}));
        if (together_)
            flock.go(who, {.5f, .5f, .5f}); // Into a corner.
        else
            for (const auto one : who) // One by one to the same place.
                flock.go(one, {15, 10, 15});
        play(map, flock, 1500);
        std::vector<glm::vec3> at;
        for (const auto& f : flock.flyers()) {
            CHECK(f.doing == Doing::arrived);
            at.push_back(f.at);
        }
        play(map, flock, 300);
        for (std::size_t i = 0; i < at.size(); ++i)
            CHECK(length(flock.flyers()[i].at - at[i]) < .1f);
    }
    { // Slow ones, in small steps and far out, where a step is less than the last digit of a place.
        Map far({.threads = 0});
        Volume sky(far, {.radius = .5f, .rooms = {{{3000, 0, 3000}, {3040, 20, 3040}}}});
        far.finish();
        Flock flock(sky);
        const auto one = flock.add({.at = {3002, 10, 3002}, .speed = 5, .acceleration = 1});
        flock.go(one, {3030, 10, 3030});
        for (int i = 0; i < 240 * 20; ++i)
            far.update(), flock.update(1.f / 240);
        CHECK(flock.state(one).doing == Doing::arrived);
    }
    Flock flock(air); // Nearer to the same one.
    const auto first = flock.add({.at = {25, 10, 25}}), second = flock.add({.at = {2, 10, 2}});
    flock.follow(second, first, 12), play(map, flock, 200);
    CHECK(length(flock.state(second).at - flock.state(first).at) > 11);
    flock.follow(second, first, 2), play(map, flock, 200);
    CHECK(length(flock.state(second).at - flock.state(first).at) < 3);
}
void walls() { // What is behind one is not there, and nobody gets through.
    test::Level level;
    test::box(level, {}, {19.9f, 0, 0}, {20.1f, 20, 40}); // From side to side, and thin.
    Map map({.threads = 0});
    map.add({level.points, level.indices});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {40, 20, 40}}}});
    map.finish();
    const glm::vec3 from(5, 5, 20), behind(20.8f, 5, 20);
    CHECK(air.path(from, behind).is == Is::ends && !air.reaches(from, behind) && air.reaches(from, {19, 5, 20}));
    CHECK(air.path(from, {20, 5, 20}).is == Is::complete); // In the wall itself, so beside it is as good.
    Flock flock(air);
    const auto bird = flock.add({.at = {19.2f, 10, 20}});
    for (const float speed : {0.f, 8.f}) { // Something falls on it while it sits there, and while it flies along the wall.
        flock.place(bird, {19.2f, 10, 20});
        if (speed > 0)
            flock.go(bird, {19.2f, 10, 38}), play(map, flock, 25);
        const auto crate = map.block(box({4, 4, 4}), {{17.8f, 10, flock.state(bird).at.z}});
        play(map, flock, 100, [&] { CHECK(flock.state(bird).at.x < 19.9f); });
        CHECK(air.line(flock.state(bird).at, flock.state(bird).at).at.x < 19.9f && air.nearest(flock.state(bird).at, .001f));
        map.remove(crate), play(map, flock, 30);
    }
    Map open({.threads = 0}); // Across the stretch that somebody flies, who sees no corner before it.
    Volume sky(open, {.radius = .5f, .rooms = {{{0, 0, 0}, {80, 20, 40}}}});
    open.finish();
    Flock one(sky);
    const auto flyer = one.add({.at = {3, 10, 20}});
    one.go(flyer, {75, 10, 20}), play(open, one, 60);
    open.block(box({1, 20, 24}), {{45, 10, 20}});
    float still = 0;
    while (one.state(flyer).doing == Doing::going && still < 5)
        play(open, one, 1), still += length(one.state(flyer).velocity) < .5f ? tick : 0;
    CHECK(one.state(flyer).doing == Doing::arrived && still < .5f);
}
void extremes() { // Invalid sizes and numbers.
    Map map({.threads = 0});
    CHECK(refused([&] { Volume(map, {.radius = 1, .rooms = {{{0, 0, 0}, {9, 9, 9}}}, .cell = std::numeric_limits<float>::infinity()}); }).find("cell") != std::string::npos);
    CHECK(refused([&] { Volume(map, {.radius = 1e-8f, .rooms = {{{0, 0, 0}, {9, 9, 9}}}, .cell = 1e-9f}); }).find("cubes") != std::string::npos);
    test::Level level;
    test::box(level, {}, {4.99f, 0, 0}, {5.01f, 10, 10}), map.add({level.points, level.indices});
    Volume dust(map, {.radius = 2e-4f, .rooms = {{{0, 0, 0}, {10, 10, 10}}}, .cell = .25f});
    map.finish();
    CHECK(!dust.reaches({1, 5, 5}, {9, 5, 5})); // Almost a point, which passes through no wall either.
    CHECK(dust.nearest({1, 5, 5}, 1e30f) && dust.path({1, 5, 5}, {9, 5, 5}).length > 3);
    // Water of a world of blocks, with thousands of rooms: only those that are near cost something.
    std::vector<Room> blocks;
    for (int x = 0; x < 40; ++x)
        for (int z = 0; z < 40; ++z)
            blocks.push_back({glm::vec3(x, (x + z) % 2, z), glm::vec3(x + 1, 6, z + 1)});
    Map lake({.threads = 0});
    Volume water(lake, {.radius = .4f, .rooms = blocks});
    lake.finish();
    CHECK(water.path({1.5f, 3, 1.5f}, {38, 3, 38}).corners.size() == 2 && !water.nearest({5.5f, .5f, 6.5f}, .01f));
}

void longSteps() { // One long update gives the same as several short ones.
    Map map({.threads = 0});
    Volume air(map, {.radius = .4f, .rooms = {{{0, 0, 0}, {60, 12, 16}}}});
    map.finish();
    Flock one(air), many(air);
    for (auto* flock : {&one, &many})
        for (int i = 0; i < 12; ++i)
            flock->go(flock->add({.at = {2, 2 + float(i / 4) * 2, 2 + float(i % 4) * 2}, .speed = 5}), {55, 2 + float(i / 4) * 2, 8 - float(i % 4) * 2});
    const auto same = [&] { return std::ranges::equal(one.flyers(), many.flyers(), [](const Flyer& a, const Flyer& b) { return a.at == b.at && a.velocity == b.velocity && a.doing == b.doing; }); };
    for (int i = 0; i < 6; ++i) {
        map.update(), one.update(.5f);
        for (int k = 0; k < 5; ++k)
            many.update(.1f);
        CHECK(same());
    }
    CHECK(one.flyers()[0].at.x > 10);
    map.update(), one.update(100); // Only the first second counts.
    for (int k = 0; k < 10; ++k)
        many.update(.1f);
    CHECK(same());
}
void pieces() { // Free space beyond the 250 pieces of a cube is reported.
    detail::Dense dense{};
    for (std::size_t i = 0; i < 256; ++i) // Single cells on one side of the cube, none beside another.
        dense.blocks[i * 16] = 1;
    dense.blocks[8 + 16 * 8 + 256 * 8] = ~std::uint64_t(0);
    const auto cells_ = detail::pack(dense);
    CHECK(cells_->pieces == 1 && cells_->lost == 256);
    dense.blocks[16 * 255] = dense.blocks[16 * 254] = dense.blocks[16 * 253] = dense.blocks[16 * 252] = dense.blocks[16 * 251] = dense.blocks[16 * 250] = dense.blocks[16 * 249] = 0;
    CHECK(detail::pack(dense)->pieces == 250 && !detail::pack(dense)->lost);
    Map map({.threads = 0});
    Volume volume(map, {.radius = .5f, .rooms = hall});
    map.finish();
    CHECK(map.problems().empty());
    const std::array all{std::pair(0u, std::array{cells_, cells_})};
    VolumeAccess::of(volume).put(all);
    CHECK(map.problems().size() == 1 && map.problems()[0].find("256 separate pieces") != std::string::npos);
}

struct Part {
    std::string_view name;
    void (*run)();
};
constexpr Part parts[]{{"cells", cells}, {"ways", ways}, {"lengths", lengths}, {"gaps", gaps}, {"changes", changes}, {"edits", edits}, {"files", files}, {"rooms", rooms}, {"wrong-use", wrongUse}, {"meeting", meeting}, {"tunnel", tunnel}, {"together", together}, {"orders", orders}, {"surprises", surprises}, {"saves", saves}, {"drawing", drawing}, {"waiting", waiting}, {"unloading", unloading}, {"resting", resting}, {"walls", walls}, {"extremes", extremes}, {"long-steps", longSteps}, {"pieces", pieces}};
} // namespace

int main(int count, char** names) { // All parts, or those that are named.
    int done = 0;
    for (const auto& part : parts)
        if (count < 2 || std::any_of(names + 1, names + count, [&](const char* name) { return part.name == name; }))
            part.run(), std::printf("%.*s\n", int(part.name.size()), part.name.data()), ++done;
    CHECK(done > 0);
    std::puts("volume tests passed");
}
