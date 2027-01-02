// The ground, ways on it, and what changes it. Ways are compared with a second search that shares nothing with the first.
#include "map.hpp"
#include "test-scenes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

using namespace raysynapse::navigation;
using detail::nobody;

#define CHECK(...) \
    do { \
        if (!(__VA_ARGS__)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1); \
        } \
    } while (false)

namespace {
template <class F> std::string refusal(F&& f) {
    try {
        f();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}
struct Dice { // The same on every platform.
    std::uint32_t state = 1;
    float operator()() {
        state = state * 1664525 + 1013904223;
        return float(state >> 8) / 16777216.f;
    }
};
// A floor from one corner to the other, half a metre thick.
void floor(test::Level& out, float x0, float z0, float x1, float z1, float y = 0) { test::box(out, {}, {x0, y - .5f, z0}, {x1, y, z1}); }
Triangles view(const test::Level& level, std::uint8_t kind = 0) { return {.points = level.points, .indices = level.indices, .kind = kind}; }
float flatLength(const Path& path) {
    float out = 0;
    for (std::size_t i = 1; i < path.corners.size(); ++i)
        out += detail::length(detail::flat(path.corners[i].at - path.corners[i - 1].at));
    return out;
}

// The shortest way over many points on all shared edges. A little too long, and never too short.
struct Dense {
    const detail::World& w;
    std::vector<glm::vec2> at;
    std::vector<std::array<std::uint32_t, 2>> of;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> in;
    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, float>> over; // Jumps: to that point, in so many seconds.
    explicit Dense(const Map& map, float gap = .15f) : w(Access::of(map)) {
        for (std::uint32_t slot = 0; slot < w.slots.size(); ++slot)
            for (std::uint32_t i = 0; i < w.slots[slot].polys.size(); ++i) {
                const auto polygon = slot << 12 | i;
                const auto all = w.sides(polygon);
                for (std::size_t k = 0; k < all.size(); ++k) {
                    if (all[k].to == nobody || all[k].to < polygon)
                        continue;
                    const auto a = all[k].at, b = all[(k + 1) % all.size()].at;
                    const int parts = std::max(1, int(std::ceil(detail::length(b - a) / gap)));
                    for (int j = 0; j <= parts; ++j) {
                        in[polygon].push_back(std::uint32_t(at.size())), in[all[k].to].push_back(std::uint32_t(at.size()));
                        at.push_back(a + (b - a) * (float(j) / float(parts))), of.push_back({polygon, all[k].to});
                    }
                }
            }
        for (const auto& leap : w.leaps) {
            if (leap.from == nobody)
                continue;
            const int parts = std::max(1, int(std::ceil(detail::length(leap.start[1] - leap.start[0]) / gap)));
            for (int j = 0; j <= parts; ++j) {
                const float t = float(j) / float(parts);
                const auto a = leap.start[0] + (leap.start[1] - leap.start[0]) * t, b = leap.end[0] + (leap.end[1] - leap.end[0]) * t;
                const auto first = std::uint32_t(at.size());
                in[leap.from].push_back(first), in[leap.to].push_back(first + 1), over[first] = {first + 1, detail::secondsOf(a, b, leap.top)};
                at.push_back(detail::flat(a)), of.push_back({leap.from, leap.from}), at.push_back(detail::flat(b)), of.push_back({leap.to, leap.to});
            }
        }
    }
    float cost(const Spot& from, const Spot& to, const Who& who = {}) const {
        const auto a = detail::flat(from.at), b = detail::flat(to.at);
        const auto price = [&](std::uint32_t p) { return w.allows(w.poly(p), who) ? w.priceOf(w.poly(p).kind, who) : never; };
        float best = from.polygon == to.polygon ? detail::length(b - a) * price(from.polygon) : 1e30f;
        std::vector<float> dist(at.size(), 1e30f);
        std::priority_queue<std::pair<float, std::uint32_t>> open;
        const auto reach = [&](std::uint32_t i, float cost) {
            if (cost < dist[i] - 1e-6f)
                dist[i] = cost, open.emplace(-cost, i);
        };
        if (const auto here = in.find(from.polygon); here != in.end())
            for (const auto i : here->second)
                reach(i, detail::length(at[i] - a) * price(from.polygon));
        while (!open.empty()) {
            const auto [minus, i] = open.top();
            open.pop();
            if (-minus > dist[i] || -minus >= best)
                continue;
            if (const auto jump = over.find(i); jump != over.end() && who.jumping < never && w.allows(w.poly(of[jump->second.first][0]), who))
                reach(jump->second.first, dist[i] + jump->second.second * who.jumping * who.speed);
            for (const auto p : of[i]) {
                if (!(price(p) < never))
                    continue;
                if (p == to.polygon)
                    best = std::min(best, dist[i] + detail::length(b - at[i]) * price(p));
                for (const auto j : in.at(p))
                    reach(j, dist[i] + detail::length(at[j] - at[i]) * price(p));
            }
        }
        return best;
    }
};
std::uint64_t groundHash(const Map& map) {
    std::uint64_t out = 0;
    const auto& w = Access::of(map);
    std::vector<std::pair<std::pair<int, int>, std::uint64_t>> all;
    for (const auto& slot : w.slots)
        if (slot.tile)
            all.push_back({{slot.z, slot.x}, detail::hash(detail::bytesOf(*slot.tile))});
    std::ranges::sort(all);
    for (const auto& [at, sum] : all)
        out = detail::hash(std::as_bytes(std::span(&sum, 1)), out);
    return out;
}

// What hangs together, found again from nothing. The map only looks at what is near to a change.
std::string wrongParts(const Map& map) {
    const auto& w = Access::of(map);
    std::vector<std::uint32_t> all, stack;
    for (std::uint32_t slot = 0; slot < w.slots.size(); ++slot)
        for (std::uint32_t i = 0; i < w.slots[slot].polys.size(); ++i)
            all.push_back(slot << 12 | i);
    const auto parts = [&](const auto& joined, const auto& label, const char* what) { // The same parts, and different labels for different ones.
        std::unordered_map<std::uint32_t, std::uint32_t> part, labels;
        for (const auto first : all) {
            if (part.contains(first))
                continue;
            const auto own = label(first);
            if (!own || !labels.emplace(own, first).second)
                return std::string(what) + (own ? ": two parts have one label" : ": a part has no label");
            for (stack.assign(1, first), part[first] = first; !stack.empty();) {
                const auto one = stack.back();
                stack.pop_back();
                if (label(one) != own)
                    return std::string(what) + ": one part has two labels";
                joined(one, [&](std::uint32_t next) {
                    if (part.emplace(next, first).second)
                        stack.push_back(next);
                });
            }
        }
        return std::string();
    };
    const auto beside = [&](std::uint32_t one, const auto& visit) {
        for (const auto& side : w.sides(one))
            if (side.to != nobody)
                visit(side.to);
    };
    auto why = parts([&](std::uint32_t one, const auto& visit) {
        beside(one, visit);
        for (const auto& [number, link] : w.links)
            for (const auto& on : link.anchors)
                if (on.from == one || on.to == one)
                    visit(on.from), visit(on.to);
        for (const auto& leap : w.leaps)
            if (leap.from != nobody && (leap.from == one || leap.to == one))
                visit(leap.from), visit(leap.to);
    }, [&](std::uint32_t one) { return w.pieces[w.poly(one).piece].island; }, "islands");
    if (why.empty())
        why = parts([&](std::uint32_t one, const auto& visit) {
            beside(one, [&](std::uint32_t next) {
                if (w.poly(next).kind == w.poly(one).kind && w.poly(next).door == w.poly(one).door)
                    visit(next);
            });
        }, [&](std::uint32_t one) { return w.pieces[w.poly(one).piece].together; }, "together");
    // Dead ends.
    std::unordered_map<std::uint32_t, bool> dead, linked, jumps;
    for (std::uint32_t i = 0; i < w.leaps.size(); ++i) {
        const auto& leap = w.leaps[i];
        if (leap.from == nobody)
            continue;
        if (!w.there(leap.from) || !w.there(leap.to))
            return "a jump goes nowhere";
        jumps[leap.from] = jumps[leap.to] = true;
        for (const auto& [polygon, all_] : {std::pair(leap.from, &w.slots[leap.from >> 12].outs), std::pair(leap.to, &w.slots[leap.to >> 12].ins)})
            if (!std::ranges::binary_search(*all_, std::pair(polygon & 0xfff, i)))
                return "a jump is not where it begins or ends";
    }
    for (const auto& [number, link] : w.links)
        for (const auto& on : link.anchors)
            if (on.from != nobody)
                linked[on.from] = linked[on.to] = true;
    for (bool more = true; more;) {
        more = false;
        for (const auto one : all) {
            int ways = 0;
            beside(one, [&](std::uint32_t next) { ways += !dead[next]; });
            if (!dead[one] && ways < 2 && !linked[one] && !jumps[one])
                dead[one] = more = true;
        }
    }
    for (const auto one : all) {
        if (bool(w.poly(one).blind) != dead[one])
            return "a dead end is " + std::string(dead[one] ? "not known" : "none any more");
        if (w.poly(one).links != linked[one])
            return "a link is " + std::string(linked[one] ? "not known" : "gone");
        if (w.poly(one).leaps != jumps[one])
            return "a jump is " + std::string(jumps[one] ? "not known" : "gone");
        beside(one, [&](std::uint32_t next) {
            if (dead[one] && dead[next] && w.poly(one).blind != w.poly(next).blind)
                why = "one dead end has two numbers";
        });
    }
    // Every range of the long arrays that is in use has an owner.
    std::size_t sides = 0, pieces = 0, uses = 0;
    for (const auto& slot : w.slots)
        if (slot.tile)
            sides += w.sideRanges.size(std::uint32_t(slot.sides.size())), pieces += w.pieceRanges.size(slot.tile->pieces), uses += slot.sides.size();
    for (const auto& [size, holes] : w.sideRanges.free)
        sides += size * holes.size();
    for (const auto& [size, holes] : w.pieceRanges.free)
        pieces += size * holes.size();
    for (const auto& corner : w.corners)
        uses -= corner.uses;
    if (sides != w.sideRanges.end || pieces != w.pieceRanges.end || uses || w.vertices.size() + w.freeCorners.size() + 1 != w.corners.size())
        return "something was not given back";
    return why;
}

void slopesAndSteps() { // What the body can do, and nothing else.
    for (int degrees = 10; degrees <= 55; degrees += 5) {
        test::Level level;
        const float up = std::tan(float(degrees) * .0174532925f) * 4;
        floor(level, -4, -4, 4, 0), test::ramp(level, {{-2, 0, 0}}, 4, 4, up), floor(level, -4, 4, 4, 8, up);
        Map map;
        map.add(view(level)), map.finish();
        CHECK(map.reaches({0, 0, -2}, {0, up, 6}) == (degrees <= 45)); // 50 is the limit itself, and may be either.
        if (degrees > 50)
            CHECK(map.path({0, 0, -2}, {0, up, 6}).is == Is::ends);
    }
    for (const float step : {.1f, .3f, .38f, .5f, .8f}) {
        test::Level level;
        floor(level, -4, -4, 4, 0), floor(level, -4, 0, 4, 4, step);
        Map map;
        map.add(view(level)), map.finish();
        CHECK(map.reaches({0, 0, -2}, {0, step, 2}) == (step <= .4f));
    }
    { // A low place, a gap that is too narrow, and one that is not.
        test::Level level;
        floor(level, -6, -6, 6, 6), test::box(level, {}, {-6, 0, -.1f}, {-.25f, 3, .1f}), test::box(level, {}, {.25f, 0, -.1f}, {6, 3, .1f});
        Map narrow;
        narrow.add(view(level)), narrow.finish();
        CHECK(!narrow.reaches({0, 0, -3}, {0, 0, 3}));
        test::Level wide;
        floor(wide, -6, -6, 6, 6), test::box(wide, {}, {-6, 0, -.1f}, {-.45f, 3, .1f}), test::box(wide, {}, {.45f, 0, -.1f}, {6, 3, .1f}), test::box(wide, {}, {-1, 1.5f, -.1f}, {1, 3, .1f});
        Map low;
        low.add(view(wide)), low.finish();
        CHECK(!low.reaches({0, 0, -3}, {0, 0, 3}));
        Map child({.body = {.radius = .3f, .height = 1.3f}});
        child.add(view(wide)), child.finish();
        CHECK(child.reaches({0, 0, -3}, {0, 0, 3}));
    }
}

void wrongUse() {
    CHECK(refusal([] { Map({.body = {.radius = -1}}); }).contains("radius"));
    CHECK(refusal([] { Map({.body = {.slope = 2}}); }).contains("85 degrees"));
    CHECK(refusal([] { Map({.cell = .3f}); }).contains("half of the radius"));
    CHECK(refusal([] { Map({.body = {.step = .2f, .slope = 1.2f}, .cell = .1f}); }).contains("Use a smaller Settings::cell"));
    CHECK(Map({.body = {.step = .2f, .slope = 1.2f}}).settings().cell < .04f && Map({.body = {.radius = 1}}).settings().cell < .15f && Map().settings().cell == .3f / 3); // Chosen, they fit.
    CHECK(refusal([] { Map({.tile = 200}); }).contains("16 to 96"));
    Map map;
    const std::vector<glm::vec3> points{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    const std::vector<std::uint32_t> far{0, 1, 7}, two{0, 1};
    CHECK(refusal([&] { map.add({.points = points, .indices = far}); }).contains("uses point 7"));
    CHECK(refusal([&] { map.add({.points = points, .indices = two}); }).contains("three corners"));
    const std::vector<glm::vec3> broken{{0, 0, 0}, {NAN, 0, 0}, {0, 0, 1}};
    const std::vector<std::uint32_t> all{0, 1, 2};
    CHECK(refusal([&] { map.add({.points = broken, .indices = all}); }).contains("not a number"));
    CHECK(refusal([&] { map.block({}, {}); }).contains("empty"));
    CHECK(refusal([] { (void)box({1, 0, 1}); }).contains("size"));
    CHECK(refusal([&] { map.mark(box({1, 1, 1}), {}, 40); }).contains("0 to 31"));
    // Nothing throws while the game plays.
    map.remove(Obstacle{}), map.remove(Zone{}), map.remove(Door{}), map.remove(Link{}), map.remove(Ground{});
    CHECK(map.problems().empty());
    map.remove(Obstacle{5, map.id()}), map.open(Door{3, 99}, true), map.remove(Link{1, map.id()});
    CHECK(map.problems().size() == 3 && map.problems()[0].contains("not in the map"));
    CHECK(map.path({0, 0, 0}, {5, 0, 5}).is == Is::none && !map.nearest({0, 0, 0}) && !map.random([] { return .5f; }));
    CHECK(map.path({NAN, 0, 0}, {5, 0, 5}).is == Is::none);
}

void ways() {
    const auto town = test::town(2, 7);
    Map map;
    const auto ground = map.add(view(town));
    map.finish();
    CHECK(map.problems().empty() && map.stats().waiting == 0 && map.stats().polygons > 300);
    std::printf("  ground %016llx\n", static_cast<unsigned long long>(groundHash(map)));
    CHECK(groundHash(map) == 0xd7d4274646f51858u); // On every platform. A change of the builder changes it, and makes baked files old.
    { // The order of the triangles does not matter, and neither do the threads.
        test::Level mixed = town;
        Dice dice{3};
        for (std::size_t i = mixed.indices.size() / 3; i-- > 1;) {
            const auto j = std::size_t(dice() * float(i + 1));
            for (std::size_t k = 0; k < 3; ++k)
                std::swap(mixed.indices[i * 3 + k], mixed.indices[j * 3 + k]);
        }
        Map other({.threads = 0});
        other.add(view(mixed)), other.finish();
        CHECK(groundHash(other) == groundHash(map));
    }
    const Dense dense(map);
    Dice dice{11};
    const auto roll = [&] { return dice(); };
    int complete = 0, partial = 0;
    double sum = 0;
    for (int i = 0; i < 250; ++i) {
        const auto a = *map.random(roll), b = *map.random(roll);
        const auto path = map.path(a.at, b.at, {}, {.side = .1f, .up = .2f, .down = .2f});
        CHECK(path.is != Is::none);
        CHECK(path.corners.size() >= 2 && detail::length(path.corners[0].at - a.at) < .1f);
        CHECK(map.fresh(path));
        if (path) {
            const float truth = dense.cost(a, b), ours = flatLength(path);
            CHECK(ours <= truth + 2e-3f && ours >= truth * .985f - .05f);
            CHECK(detail::length(path.corners.back().at - b.at) < .1f && path.length >= ours - 1e-3f);
            sum += double(ours), ++complete;
            for (std::size_t k = 1; k < path.corners.size(); ++k) { // Each piece lies on the ground.
                const auto from = map.nearest(path.corners[k - 1].at, {.side = .05f, .up = .1f, .down = .1f});
                CHECK(from);
            }
        } else {
            CHECK(path.is == Is::ends && !map.reaches(a.at, b.at));
            ++partial;
        }
    }
    CHECK(complete > 100 && partial > 0);
    std::printf("  %d ways of %.3f m\n", complete, sum);
    // Somewhere near that can be reached. Every quarter of the circle gets its share.
    const auto middle = *map.nearest(map.random(roll)->at);
    std::array<int, 4> quarters{};
    for (int i = 0; i < 400; ++i) {
        const auto spot = *map.random(roll, middle.at, 9);
        const auto way = spot.at - middle.at;
        CHECK(detail::length(detail::flat(way)) <= 9.001f && map.reaches(middle.at, spot.at));
        CHECK(std::abs(map.nearest(spot.at, {.side = .05f, .up = .1f, .down = .1f})->at.y - spot.at.y) < .1f);
        ++quarters[std::size_t(way.x > 0) * 2 + std::size_t(way.z > 0)];
    }
    CHECK(std::ranges::count(quarters, 0) < 3);
    for (int i = 0; i < 60; ++i) // Only ground that can be reached.
        CHECK(map.reaches(middle.at, map.random(roll, middle.at, 1e9f)->at));
    CHECK(!map.random(roll, {500, 0, 500}, 5) && !map.random(roll, middle.at, 0));
    // The floor below, not the one overhead, and nothing far away.
    test::Level floors;
    floor(floors, 0, 0, 8, 8), floor(floors, 0, 0, 8, 8, 3), floor(floors, 0, 0, 8, 8, 6);
    Map stack;
    stack.add(view(floors)), stack.finish();
    CHECK(std::abs(stack.nearest({4, 4.2f, 4})->at.y - 3) < .1f && std::abs(stack.nearest({4, 2.4f, 4})->at.y) < .1f);
    CHECK(std::abs(stack.nearest({4, 2.8f, 4})->at.y - 3) < .1f); // A point less than a step below the floor.
    CHECK(!stack.nearest({4, 30, 4}) && !stack.nearest({4, -10, 4}) && std::abs(stack.nearest({4, 30, 4}, {.side = 1, .up = 1, .down = 40})->at.y - 6) < .1f);
    const auto none = stack.path({1, 0, 1}, {7, 6, 7});
    CHECK(none.is == Is::ends && none.length > 7 && none.searched < 50);
    // Lines, walls and slides.
    const auto start = *stack.nearest({4, 0, 4});
    CHECK(!stack.line(start, {6, 0, 6}).wall);
    const auto hit = stack.line(start, {14, 0, 4});
    CHECK(hit.wall && std::abs(hit.at.x - 7.7f) < .11f && hit.normal.x < -.9f);
    const auto edge = stack.wall(start, 10);
    CHECK(edge.wall && std::abs(edge.distance - 3.7f) < .11f);
    CHECK(!stack.wall(start, 1).wall);
    CHECK(std::abs(stack.slide(start, {5, 0, 5}).at.z - 5) < 1e-3f && std::abs(stack.slide(*stack.nearest({7.5f, 0, 4}), {8.5f, 0, 5}).at.z - 5) < .2f);
    map.remove(ground), map.finish();
    CHECK(map.stats().tiles == 0 && map.stats().polygons == 0);
}

void bothWays() { // The way back is as long as the way there. Many walls end in one line.
    Dice dice{5};
    int count = 0;
    float most = 0;
    for (int round = 0; round < 40; ++round) {
        test::Level level;
        floor(level, -3, 0, 27, 24);
        for (int row = 1; row < 4; ++row) { // Rooms with doors to a corridor. Its wall is where a tile ends, on both sides of it.
            const float face = float(row) * 6.4f + (round % 2 ? .3f : -.3f), in = round % 2 ? 1.f : -1.f;
            const auto wall = [&](float x0, float x1, float z0, float z1) { test::box(level, {}, {x0, 0, std::min(face + in * z0, face + in * z1)}, {x1, 3, std::max(face + in * z0, face + in * z1)}); };
            wall(0, 24, 3.8f, 4);
            for (float x = 0; x < 24;) {
                const float size = 2 + std::floor(dice() * 5), end = std::min(x + size, 24.f), middle = std::floor((x + end) * .5f);
                wall(x, end, 0, .4f), wall(middle, middle + .2f, 0, 4);
                x += size + (dice() < .7f ? 1.2f : 2.f);
            }
        }
        Map map({.threads = 0});
        map.add(view(level)), map.finish();
        if (round < 6) // From every corner of every polygon, and from a rounding error beside it.
            for (const auto& slot : Access::of(map).slots)
                for (const auto& side : slot.sides) {
                    const auto end = map.random(std::ref(dice))->at;
                    for (const float x : {-1e9f, side.at.x, 1e9f})
                        for (const float z : {-1e9f, side.at.y, 1e9f}) {
                            const glm::vec3 start(std::nextafter(side.at.x, x), side.y, std::nextafter(side.at.y, z));
                            CHECK(bool(map.path(start, end)) == map.reaches(start, end));
                        }
                }
        for (int i = 0; i < 60; ++i) {
            auto a = *map.random(std::ref(dice)), b = *map.random(std::ref(dice));
            if (i % 2) // Often beside the ground, so that it begins at an edge or a corner.
                a.at.x += dice() * 2 - 1, a.at.z += dice() * 2 - 1;
            if (!map.nearest(a.at))
                continue;
            const auto there = map.path(a.at, b.at), back = map.path(b.at, a.at);
            CHECK(bool(there) == map.reaches(a.at, b.at) && bool(back) == bool(there));
            if (!there)
                continue;
            ++count, most = std::max(most, std::abs(flatLength(there) - flatLength(back)));
            float left = flatLength(there);
            for (std::size_t k = 1; k + 1 < there.corners.size(); ++k) { // From every corner it goes on in the same way.
                const auto &before = there.corners[k - 1].at, &here = there.corners[k].at;
                left -= glm::length(glm::vec2(here.x - before.x, here.z - before.z));
                const auto rest = map.path(here, b.at);
                CHECK(rest);
                most = std::max(most, std::abs(flatLength(rest) - left));
            }
        }
    }
    std::printf("  %d ways and back, at most %.4f m apart\n", count, most);
    CHECK(count > 1000 && most < .005f);
}
void hairlines() { // Ground that only touches in a point, and starts a few millimetres beside the line of a wall.
    Dice dice{9};
    int count = 0;
    float most = 0;
    const auto compare = [&](const Map& map, glm::vec3 a, glm::vec3 b, const Who& who) {
        if (!map.nearest(a, {}, who) || !map.nearest(b, {}, who))
            return;
        const auto there = map.path(a, b, who), back = map.path(b, a, who);
        CHECK(bool(there) == map.reaches(a, b, who) && bool(back) == bool(there));
        if (there)
            ++count, most = std::max(most, std::abs(flatLength(there) - flatLength(back)));
    };
    test::Level level;
    floor(level, -3, -3, 22, 22);
    Who guest;
    guest.price[1] = never;
    for (int round = 0; round < 60; ++round) { // A checkerboard of restricted ground. The other squares only touch at their corners, and no path leads through those.
        Map map({.threads = 0});
        map.add(view(level));
        for (int i = 0; i < 36; ++i)
            if (dice() < .42f)
                (void)map.mark(box({3.2f, 2, 3.2f}), {.at = {(float(i % 6) + .5f) * 3.2f, 1, (float(i / 6) + .5f) * 3.2f}}, 1);
        for (int i = 0; i < 14; ++i) {
            const float x = dice() * 18, z = dice() * 18, wide = .2f + dice() * .8f, deep = .2f + dice() * .8f;
            (void)map.block(box({wide, 2, deep}), {.at = {x, 1, z}});
        }
        map.finish();
        for (int i = 0; i < 120; ++i) {
            const float x = dice() * 19, z = dice() * 19, toX = dice() * 19, toZ = dice() * 19;
            compare(map, {x, 0, z}, {toX, 0, toZ}, guest);
        }
    }
    floor(level, -3, 22, 22, 28);
    for (int round = 0; round < 60; ++round) { // The path has to turn at the far end of the wall. Up to there the wall hides a strip that is narrower than the tolerance.
        Map map({.threads = 0});
        map.add(view(level));
        const float begin = 9.5f + float(int(dice() * 28)) * .1f, end = 14.5f + float(int(dice() * 50)) * .1f;
        (void)map.block(box({9.5f, 2, end - begin}), {.at = {1.75f, 1, (begin + end) * .5f}}); // Ground ends at 6.8 beside it.
        for (int i = 0; i < 5; ++i) {
            const float x = 7.2f + dice() * 5, z = 10 + dice() * 8, wide = .2f + dice(), deep = .2f + dice();
            (void)map.block(box({wide, 2, deep}), {.at = {x + wide * .5f, 1, z + deep * .5f}});
        }
        map.finish();
        for (int i = 0; i < 120; ++i) {
            const float x = 6.8f - dice() * .012f, z = .5f + dice() * (begin - 1.5f), toX = .5f + dice() * 5.5f, toZ = end + .6f + dice() * 6;
            compare(map, {x, 0, z}, {toX, 0, toZ}, {});
        }
    }
    std::printf("  %d ways and back, at most %.4f m apart\n", count, most);
    CHECK(count > 8000 && most < .005f);
}
void seams() { // Parts that were made at different times: ground ends in the middle of a side that was open before.
    for (int turned = 0; turned < 4; ++turned) {
        const auto at = [&](float x, float z) {
            x -= 12.8f, z -= 12.8f;
            const auto p = turned == 0 ? glm::vec2(x, z) : turned == 1 ? glm::vec2(-x, z) : turned == 2 ? glm::vec2(z, x) : glm::vec2(z, -x);
            return glm::vec3(p.x + 12.8f, 0, p.y + 12.8f);
        };
        const auto between = [&](float x0, float z0, float x1, float z1) {
            const auto a = at(x0, z0), b = at(x1, z1);
            return Area{{std::min(a.x, b.x), std::min(a.z, b.z)}, {std::max(a.x, b.x), std::max(a.z, b.z)}};
        };
        test::Level before;
        floor(before, 0, 0, 25.6f, 25.6f);
        auto after = before;
        const auto wall = between(-1, 6, 7.9f, 12.6f);
        test::box(after, {}, {wall.low.x, 0, wall.low.y}, {wall.high.x, 3, wall.high.y});
        Map old({.threads = 0}), now({.threads = 0}), both({.threads = 0});
        old.add(view(before)), old.finish(), now.add(view(after)), now.finish();
        CHECK(both.load(old.bake(between(0, 12.8f, 25.6f, 25.6f))) && both.load(now.bake(between(0, 0, 25.6f, 12.8f))));
        both.finish();
        for (const float start : {.5f, 2.f, 5.f}) {
            const auto there = both.path(at(start, 12.8f), at(8.5f, 7)), back = both.path(at(8.5f, 7), at(start, 12.8f));
            CHECK(there && back && std::abs(flatLength(there) - flatLength(back)) < .005f);
        }
    }
}
void prices() {
    test::Level level, mud;
    floor(level, 0, 0, 30, 20);
    Map map;
    map.add(view(level));
    map.mark(box({10, 2, 14}), {.at = {15, 0, 7}}, 2);
    map.finish();
    CHECK(map.nearest({15, 0, 7})->kind == 2 && map.nearest({3, 0, 3})->kind == 0);
    const Dense dense(map, .1f);
    Dice dice{5};
    const auto roll = [&] { return dice(); };
    for (const float price : {1.f, 1.3f, 3.f, never}) {
        Who who;
        who.price[2] = price;
        double ours = 0, best = 0;
        for (int i = 0; i < 60; ++i) {
            const auto a = *map.random(roll, who), b = *map.random(roll, who);
            const auto path = map.path(a.at, b.at, who, {.side = .1f, .up = .2f, .down = .2f});
            CHECK(path);
            double cost = 0; // Along its corners, by the ground that is there.
            for (std::size_t k = 1; k < path.corners.size(); ++k) {
                const auto from = path.corners[k - 1].at, to = path.corners[k].at;
                for (int j = 0; j < 200; ++j) {
                    const auto p = from + (to - from) * ((float(j) + .5f) / 200);
                    const bool in = p.x > 10.01f && p.x < 19.99f && p.z < 13.99f;
                    cost += double(detail::length(detail::flat(to - from))) / 200 * (in && price < never ? double(price) : 1);
                    if (!(price < never))
                        CHECK(!(p.x > 10.35f && p.x < 19.65f && p.z < 13.65f));
                }
            }
            const float truth = dense.cost(a, b, who);
            CHECK(cost <= double(truth) * 1.03 + .05);
            ours += cost, best += double(truth);
        }
        CHECK(ours <= best * 1.005);
    }
    // Patches of many kinds, and roads that are cheaper than ordinary ground.
    Map patches;
    patches.add(view(level));
    for (int i = 0; i < 9; ++i)
        patches.mark(box({3 + dice() * 5, 2, 2 + dice() * 4}), {.at = {2 + dice() * 26, 0, 2 + dice() * 16}, .turn = glm::angleAxis(dice() * 3, glm::vec3(0, 1, 0))}, std::uint8_t(1 + i % 3));
    patches.finish();
    Who who;
    who.price[1] = 2, who.price[2] = 5, who.price[3] = .5f;
    const Dense truth(patches, .1f);
    double ours = 0, best = 0, worst = 0;
    for (int i = 0; i < 120; ++i) {
        const auto a = *patches.random(roll, who), b = *patches.random(roll, who);
        const auto path = patches.path(a.at, b.at, who, {.side = .1f, .up = .2f, .down = .2f});
        CHECK(path);
        double cost = 0;
        const double least = double(truth.cost(a, b, who));
        for (std::size_t k = 1; k < path.corners.size(); ++k) {
            const auto from = path.corners[k - 1].at, step = path.corners[k].at - from;
            const auto aside = glm::vec3(step.z, 0, -step.x) * (.01f / std::max(detail::length(step), .01f)); // Along a border the cheaper side counts.
            for (int j = 0; j < 200; ++j) {
                const auto here = from + step * ((float(j) + .5f) / 200);
                cost += double(detail::length(detail::flat(step))) / 200 * double(std::min(who.price[patches.nearest(here + aside)->kind], who.price[patches.nearest(here - aside)->kind]));
            }
        }
        ours += cost, best += least, worst = std::max(worst, (cost - .05) / (least + .01));
    }
    std::printf("  patches: %.4f of the best, the worst %.3f\n", ours / best, worst);
    CHECK(ours <= best * 1.02 && worst < 1.15);
}

void doorsAndLinks() {
    test::Level level;
    floor(level, 0, 0, 20, 10), test::box(level, {}, {9.8f, 0, 0}, {10.2f, 3, 4}), test::box(level, {}, {9.8f, 0, 6}, {10.2f, 3, 10});
    floor(level, 0, 20, 20, 30, 4);
    Map map;
    map.add(view(level));
    const auto door = map.door(box({.4f, 2, 2}), {.at = {10, 1, 5}}, 1);
    map.finish();
    CHECK(!map.isOpen(door) && !map.reaches({5, 0, 5}, {15, 0, 5}) && map.path({5, 0, 5}, {15, 0, 5}).is == Is::ends);
    CHECK(map.reaches({5, 0, 5}, {15, 0, 5}, {.keys = 1}) && map.path({5, 0, 5}, {15, 0, 5}, {.keys = 3}));
    map.open(door, true); // At once, without building.
    const auto path = map.path({5, 0, 5}, {15, 0, 5});
    CHECK(path && std::abs(path.length - 10) < .01f && map.stats().waiting == 0);
    map.open(door, false);
    CHECK(!map.fresh(path) && map.fresh(path, {.keys = 1}));
    map.open(door, true);

    for (const float thick : {.02f, .05f, .1f, .3f}) // Thin ones and at every angle, without a gap.
        for (int turn = 0; turn < 8; ++turn) {
            test::Level field;
            floor(field, -4, -4, 4, 4), test::box(field, {}, {-4, 0, -.05f}, {-1, 3, .05f}), test::box(field, {}, {1, 0, -.05f}, {4, 3, .05f});
            const test::Pose turned{{.03f, 0, .06f}, float(turn) * .2f};
            for (auto& p : field.points)
                p = turned(p);
            Map room;
            room.add(view(field));
            const auto leaf = room.door(box({2.2f, 2, thick}), {.at = turned({0, 1, 0}), .turn = glm::angleAxis(turned.yaw, glm::vec3(0, 1, 0))}, 2);
            room.finish();
            const auto a = turned({0, 0, -2}), b = turned({0, 0, 2});
            CHECK(!room.reaches(a, b) && room.reaches(a, b, {.keys = 2}));
            room.open(leaf, true);
            const auto through = room.path(a, b);
            CHECK(through && through.length < 4.01f);
        }

    // A door that is taken away does not shut its ground until that is built again.
    Map gone({.threads = 0});
    gone.add(view(level));
    const auto shut = gone.door(box({.4f, 2, 2}), {.at = {10, 1, 5}});
    gone.finish();
    CHECK(!gone.reaches({5, 0, 5}, {15, 0, 5}));
    gone.remove(shut);
    for (int i = 0; i < 10; ++i, gone.update())
        CHECK(gone.reaches({5, 0, 5}, {15, 0, 5}) && gone.path({5, 0, 5}, {15, 0, 5}));
    // Down into a dead end by a link of one direction, and on from there.
    for (const bool back : {false, true}) {
        test::Level yard;
        floor(yard, 0, 0, 10, 10, 6), floor(yard, 20, 0, 40, 20), test::box(yard, {}, {20, 0, 4}, {32, 3, 5});
        Map down;
        down.add(view(yard)), down.link({.from = {9, 6, 2}, .to = {21, 0, 2}, .both = back}), down.finish();
        CHECK(down.reaches({5, 6, 5}, {38, 0, 18}) && down.path({5, 6, 5}, {38, 0, 18}) && down.reaches({38, 0, 18}, {5, 6, 5}) == back);
    }
    // A large number of links from one place.
    Map many({.threads = 0});
    test::Level field;
    floor(field, 0, 0, 60, 60), many.add(view(field)), many.finish();
    for (int i = 0; i < 1100; ++i)
        many.link({.from = {2, 0, 2}, .to = {4 + float(i % 50), 0, 4 + float(i / 50)}});
    many.update();
    CHECK(many.path({2, 0, 2}, {55, 0, 55}));
    CHECK(many.nearest({5, 0, 5}, {.side = never})); // Without an end.

    CHECK(!map.reaches({5, 0, 5}, {5, 4, 25}));
    const auto ladder = map.link({.from = {3, 0, 9.5f}, .to = {3, 4, 20.5f}, .seconds = 4, .kind = 3});
    map.update();
    const auto climb = map.path({5, 0, 5}, {5, 4, 25});
    CHECK(climb && climb.corners.size() == 4 && climb.corners[1].link == ladder && std::abs(climb.seconds - climb.length / 3.5f - 4) < .01f);
    CHECK(map.path({5, 4, 25}, {5, 0, 5}).corners[1].link == ladder);
    CHECK(!map.reaches({5, 0, 5}, {5, 4, 25}, {.links = ~8u}) && map.path({5, 0, 5}, {5, 4, 25}, {.links = ~8u}).is == Is::ends);
    map.open(ladder, false);
    CHECK(!map.reaches({5, 0, 5}, {5, 4, 25}) && !map.fresh(climb));
    map.open(ladder, true);
    // A jump that is shorter than the way around, and one that is not worth it.
    const auto quick = map.link({.from = {8, 0, 1}, .to = {12, 0, 1}, .seconds = .5f, .both = false});
    map.update();
    CHECK(map.path({8, 0, 1}, {12, 0, 1}).corners.size() == 3 && !map.path({12, 0, 1}, {8, 0, 1}).corners[1].link);
    map.remove(quick);
    map.link({.from = {8, 0, 1}, .to = {12, 0, 1}, .seconds = 60});
    map.update();
    CHECK(!map.path({8, 0, 1}, {12, 0, 1}).corners[0].link);
    // An end without ground is named.
    map.link({.from = {3, 0, 3}, .to = {3, 0, 15}});
    map.update();
    CHECK(map.problems().size() == 1 && map.problems()[0].contains("ends at 3, 0, 15"));
    map.remove(ladder);
    map.update();
    CHECK(!map.reaches({5, 0, 5}, {5, 4, 25}));
}

void hanging(const Settings& settings) { // Walls, doors, links and ground come and go, and what hangs together is right after each of them.
    Dice dice{5};
    Map map(settings);
    constexpr int rooms = 6;
    constexpr float size = 7;
    std::vector<Ground> floors;
    const auto slab = [&](int i) {
        test::Level level;
        const float x = float(i % rooms) * size, z = float(i / rooms) * size;
        floor(level, x, z, x + size, z + size);
        return map.add(view(level));
    };
    test::Level level; // Rooms with a gap of 1.2 m to each side.
    for (int z = 0; z <= rooms; ++z)
        for (int x = 0; x < rooms; ++x)
            for (const float at : {0.f, 4.1f})
                test::box(level, {}, {float(x) * size + at, 0, float(z) * size - .1f}, {float(x) * size + at + 2.9f, 2.5f, float(z) * size + .1f}), test::box(level, {}, {float(z) * size - .1f, 0, float(x) * size + at}, {float(z) * size + .1f, 2.5f, float(x) * size + at + 2.9f});
    for (int i = 0; i < 4; ++i) // Long corridors out of them, which are dead ends as soon as something lies in one.
        floor(level, -32, float(i) * size + 2.9f, 0, float(i) * size + 4.1f);
    floor(level, -33.2f, 2.9f, -32, 3 * size + 4.1f);
    map.add(view(level));
    for (int i = 0; i < rooms * rooms; ++i)
        floors.push_back(slab(i));
    map.finish();
    CHECK(wrongParts(map).empty() && map.stats().islands < 5 * (settings.others.size() + 1));
    std::vector<Obstacle> blocks;
    std::vector<Door> doors;
    std::vector<Zone> zones;
    std::vector<Link> links;
    const auto cell = [&] { return float(int(dice() * rooms)) * size; };
    const auto one = [&](auto& all) { // Taken out of the list.
        const auto at = std::size_t(dice() * float(all.size()));
        const auto out = all[at];
        all[at] = all.back(), all.pop_back();
        return out;
    };
    unsigned most = 0;
    for (int step = 0; step < 400; ++step) {
        for (int k = 0; k < 1 + step % 3; ++k) {
            const bool turned = dice() < .5f;
            const float x = cell(), z = cell();
            const glm::vec3 gap = turned ? glm::vec3(x, 1, z + 3.5f) : glm::vec3(x + 3.5f, 1, z), middle{x + 3.5f, 0, z + 3.5f};
            const float what = dice();
            const bool more = dice() < (step < 250 ? .6f : .35f);
            if (what < .55f) {
                if (more)
                    blocks.push_back(map.block(box({1.4f, 2, 1.4f}), {.at = dice() < .3f ? glm::vec3(-33 * dice(), 1, 3.5f + size * float(int(dice() * 4))) : gap}));
                else if (!blocks.empty())
                    map.remove(one(blocks));
            } else if (what < .65f) {
                if (more)
                    doors.push_back(map.door(box({1.4f, 2, 1.4f}), {.at = gap}));
                else if (!doors.empty())
                    map.remove(one(doors));
            } else if (what < .75f) {
                if (more)
                    zones.push_back(map.mark(box({4, 2, 3}), {.at = middle}, std::uint8_t(1 + int(dice() * 3))));
                else if (!zones.empty())
                    map.remove(one(zones));
            } else if (what < .9f) {
                if (more)
                    links.push_back(map.link({.from = middle, .to = {cell() + 3, 0, cell() + 3}, .both = dice() < .5f}));
                else if (!links.empty())
                    map.remove(one(links));
            } else {
                auto& floor = floors[std::size_t(dice() * float(floors.size()))];
                if (floor)
                    map.remove(floor), floor = {};
                else
                    floor = slab(int(&floor - floors.data()));
            }
        }
        if (step % 4)
            map.finish();
        else // Several changes on their way at once.
            map.update();
        const auto why = wrongParts(map);
        if (!why.empty())
            std::printf("  after %d changes: %s\n", step, why.c_str());
        CHECK(why.empty());
        most = std::max(most, map.stats().islands);
    }
    CHECK(most > 8);
    std::printf("  up to %u islands\n", most);
    { // Saved, and into a world that has other obstacles.
        const auto bytes = map.save();
        map.finish();
        const auto islands = map.stats().islands;
        for (int i = 0; i < 20; ++i)
            blocks.push_back(map.block(box({1.4f, 2, 1.4f}), {.at = {cell() + 3.5f, 1, cell()}}));
        map.finish();
        CHECK(map.restore(bytes));
        map.finish();
        CHECK(wrongParts(map).empty() && map.stats().islands == islands);
    }
    for (const auto floor : floors)
        map.remove(floor);
    map.finish();
    CHECK(wrongParts(map).empty());
}

void hangsTogether() { hanging({.threads = 0}); }
void hangTogether() { hanging({.others = {{.radius = .45f, .height = 2.2f, .step = .5f, .slope = .8f}}, .threads = 0}); }

void hangsJumping() { hanging({.body = {.jumpAcross = 1.6f, .jumpDown = 2.4f, .jumpUp = 2.2f}, .threads = 0}); }

// Every jump of the map, in an order that does not depend on how it came to be.
std::vector<std::array<float, 13>> jumpsOf(const Map& map) {
    std::vector<std::array<float, 13>> out;
    for (const auto& leap : Access::of(map).leaps)
        if (leap.from != nobody) {
            const auto &a = leap.start, &b = leap.end;
            out.push_back({a[0].x, a[0].y, a[0].z, a[1].x, a[1].y, a[1].z, b[0].x, b[0].y, b[0].z, b[1].x, b[1].y, b[1].z, leap.top});
        }
    std::ranges::sort(out);
    return out;
}
int leapsIn(const Path& path) { return int(std::ranges::count(path.corners, true, &Corner::jumps)); }
// The point of a triangle that is nearest to p.
glm::vec3 nearestIn(glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    const auto normal = glm::cross(b - a, c - a);
    if (const float size = glm::dot(normal, normal); size > 0) {
        const auto on = p - normal * (glm::dot(p - a, normal) / size);
        if (glm::dot(glm::cross(b - a, on - a), normal) >= 0 && glm::dot(glm::cross(c - b, on - b), normal) >= 0 && glm::dot(glm::cross(a - c, on - c), normal) >= 0)
            return on;
    }
    glm::vec3 best = a;
    for (const auto& [from, to] : {std::pair(a, b), std::pair(b, c), std::pair(c, a)}) {
        const auto edge = to - from;
        const auto on = from + edge * std::clamp(glm::dot(p - from, edge) / std::max(glm::dot(edge, edge), 1e-12f), 0.f, 1.f);
        if (detail::length(p - on) < detail::length(p - best))
            best = on;
    }
    return best;
}
void jumps() { // Down, across and up, where the body can, and nowhere else.
    test::Level yard;
    floor(yard, -10, -10, 45, 30);
    test::box(yard, {}, {0, 0, 0}, {8, 3, 8}), test::box(yard, {}, {9.5f, 0, 0}, {16, 3, 8}), test::box(yard, {}, {20, 0, 0}, {28, 6, 8}); // Two ledges with a gap, and a high one.
    test::box(yard, {}, {4, 0, 14}, {7, 1, 17}), test::box(yard, {}, {33, 0, 0}, {41, 3, 8}), test::ramp(yard, {{35, 0, 13}, 3.14159265f}, 2, 5, 3); // A crate, and a ledge with a ramp at its side.
    const auto made = [&](const Body& body) {
        Map map({.body = body, .threads = 0});
        map.add(view(yard)), map.finish();
        CHECK(map.problems().empty() && wrongParts(map).empty());
        return map;
    };
    const glm::vec3 left(4, 3, 4), right(13, 3, 4), high(24, 6, 4), crate(5.5f, 1, 15.5f), ground(4, 0, 11), away(24, 0, 20);
    auto map = made({.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1.2f});
    CHECK(map.stats().jumps > 4);
    const auto down = map.path(left, ground);
    CHECK(down && leapsIn(down) == 1 && down.corners.size() == 4 && !down.corners[1].link && down.corners[1].leaves());
    CHECK(std::abs(down.corners[1].at.y - 3) < .05f && std::abs(down.corners[2].at.y) < .05f && down.corners[2].at.z > 8.2f && down.corners[2].at.z < 9.6f);
    CHECK(std::abs(down.seconds - down.length / 3.5f - detail::secondsOf(down.corners[1].at, down.corners[2].at, down.corners[1].top)) < 1e-3f && map.fresh(down));
    CHECK(!map.path(ground, left) && !map.path(high, away)); // Too high, both ways.
    for (const auto& [from, to] : {std::pair(left, right), std::pair(right, left), std::pair(ground, crate), std::pair(crate, ground)})
        CHECK(leapsIn(map.path(from, to)) == 1 && map.path(from, to));
    for (const auto& [from, to] : {std::pair(left, ground), std::pair(left, right), std::pair(ground, crate)}) { // For those who do not jump there is none.
        const auto path = map.path(from, to, {.jumping = never});
        CHECK(path.is == Is::ends && !leapsIn(path) && !map.reaches(from, to, {.jumping = never}) && map.path(from, to, {.jumping = 50}));
    }
    CHECK(!map.fresh(down, {.jumping = never}));
    CHECK(leapsIn(map.path({40, 3, 4}, {40, 0, 11})) == 1 && !leapsIn(map.path({40, 3, 4}, {40, 0, 11}, {.jumping = 30}))); // Around by the ramp when it is dear.
    // Each of the three alone, and a little too short.
    const auto across = made({.jumpAcross = 2}), falls = made({.jumpDown = 3.2f}), climbs = made({.jumpUp = 1.1f}), low = made({.jumpAcross = 1.3f, .jumpDown = 2.8f, .jumpUp = .85f}), none = made({});
    CHECK(across.path(left, right) && !across.path(left, ground) && !across.path(ground, crate));
    CHECK(falls.path(left, ground) && falls.path(crate, ground) && !falls.path(ground, crate) && !falls.path(left, right));
    CHECK(climbs.path(ground, crate) && !climbs.path(left, ground) && !climbs.path(ground, left));
    CHECK(!low.path(left, right) && !low.path(left, ground) && !low.path(ground, crate) && low.path(crate, ground));
    CHECK(none.stats().jumps == 0 && !none.path(crate, ground));

    // Something in the way of the curve, or where it lands, and it is gone again.
    const auto before = jumpsOf(map);
    const auto fence = map.block(box({.3f, 5, 12}), {.at = {8.75f, 5, 4}});
    map.finish();
    CHECK(!map.path(left, right) && map.path(left, ground));
    const auto pile = map.block(box({30, 2, 6}), {.at = {4, 1, 10.5f}});
    map.finish();
    const auto other = map.path(left, away);
    CHECK(other && leapsIn(other) && other.corners[2].at.z < 8 && !map.fresh(down) && wrongParts(map).empty());
    map.remove(fence), map.remove(pile), map.finish();
    CHECK(jumpsOf(map) == before && map.path(left, right));
    // From a file it is the same.
    Map loaded({.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1.2f}, .threads = 0}), wrong({.body = {.jumpAcross = 2, .jumpDown = 5, .jumpUp = 1.2f}, .threads = 0});
    const auto bytes = map.bake();
    CHECK(loaded.load(bytes) && jumpsOf(loaded) == before && loaded.path(left, right) && !wrong.load(bytes));
    CHECK(refusal([&] { made({.jumpDown = -1}); }).contains("Body::jumpDown is -1 m") && refusal([&] { made({.jumpAcross = never}); }).contains("Body::jumpAcross is inf m"));
    // A faster run-up gives a flatter curve. Whoever walks fast enough takes the step beside a low ledge instead.
    const auto fast = made({.jumpAcross = 2, .runUp = 10});
    CHECK(fast.path(left, right) && fast.path(left, right).corners[1].top < across.path(left, right).corners[1].top);
    test::Level porch;
    floor(porch, -3, -3, 8, 8), test::box(porch, {}, {1, 0, 1}, {3.5f, .7f, 4}), test::box(porch, {}, {3.5f, 0, 1}, {4.5f, .35f, 4});
    const auto off = [&](float walking) {
        Map one({.body = {.jumpDown = 2, .walking = walking}, .threads = 0});
        one.add(view(porch)), one.finish();
        return jumpsOf(one).size();
    };
    CHECK(off(3.5f) > 0 && off(50) == 0);
    const auto slow = made({.jumpAcross = 2, .runUp = 1e-5f}); // The highest curve there is.
    CHECK(slow.path(left, right) && slow.path(left, right).corners[1].top > across.path(left, right).corners[1].top);
    CHECK(refusal([&] { made({.runUp = 0}); }).contains("Body::runUp is 0 m/s") && refusal([&] { made({.walking = never}); }).contains("Body::walking is inf m/s"));
    // Files record both speeds. Those of version 3 have none, and stand for 5 and 3.5 m/s.
    Map hasty({.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1.2f, .runUp = 10}, .threads = 0}), again({.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1.2f}, .threads = 0});
    auto older = bytes;
    older[4] = std::byte(3), older.erase(older.begin() + 88, older.begin() + 96);
    CHECK(again.load(older) && jumpsOf(again) == before);
    CHECK(hasty.load(bytes).why.contains("Body::runUp of 5, and this map has 10") && hasty.load(older).why.contains("Body::runUp of 5"));
    older[4] = std::byte(2);
    CHECK(again.load(older).why.contains("version 2"));
    const auto overview = map.bakeOverview();
    auto first = overview;
    first.resize(first.size() - sizeof(std::uint64_t)); // The checksum.
    first[3] = std::byte('3'), first.erase(first.begin() + 80, first.begin() + 88);
    const auto sum = detail::hash(first);
    first.resize(first.size() + sizeof sum), std::memcpy(first.data() + first.size() - sizeof sum, &sum, sizeof sum);
    CHECK(again.loadOverview(overview) && again.loadOverview(first) && hasty.loadOverview(overview).why.contains("other Settings") && !hasty.loadOverview(first));
}
void jumpsEverywhere() { // In a town: no curve leads through anything, the ways are as short as they can be, and changes leave nothing behind.
    const auto town = test::town(3, 5);
    const Settings settings{.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1}, .threads = 0};
    Map map(settings), walks({.threads = 0});
    map.add(view(town)), map.finish(), walks.add(view(town)), walks.finish();
    const auto& w = Access::of(map);
    CHECK(wrongParts(map).empty() && map.stats().jumps > 300 && map.stats().islands * 2 < walks.stats().islands);
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid; // Triangles in squares of two metres.
    const auto cell = [](int x, int z) { return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z); };
    const auto at = [](float x) { return int(std::floor(x / 2)); };
    for (std::uint32_t t = 0; t < town.indices.size(); t += 3) {
        glm::vec3 low(1e9f), top(-1e9f);
        for (std::uint32_t k = 0; k < 3; ++k)
            low = glm::min(low, town.points[town.indices[t + k]]), top = glm::max(top, town.points[town.indices[t + k]]);
        for (int z = at(low.z - .3f); z <= at(top.z + .3f); ++z)
            for (int x = at(low.x - .3f); x <= at(top.x + .3f); ++x)
                grid[cell(x, z)].push_back(t);
    }
    float deepest = 0;
    for (const auto& leap : w.leaps)
        for (const float side : {.1f, .6f}) {
            if (leap.from == nobody)
                continue;
            const auto a = leap.start[0] + (leap.start[1] - leap.start[0]) * side, b = leap.end[0] + (leap.end[1] - leap.end[0]) * side;
            const float seconds = detail::secondsOf(a, b, leap.top);
            CHECK(std::abs(leap.seconds - seconds) < .25f && leap.top >= 0);
            for (int i = 0; i <= 40; ++i) {
                const float t = float(i) / 40;
                const auto feet = detail::thrown(a, b, leap.top, t);
                if (std::min(detail::length(detail::flat(feet - a)), detail::length(detail::flat(b - feet))) < .3f)
                    continue; // As near to an end as the body is wide it touches what it stands on.
                const auto near = grid.find(cell(at(feet.x), at(feet.z)));
                for (std::size_t k = 0; near != grid.end() && k < near->second.size(); ++k)
                    for (float y = .3f; y < 1.55f; y += .2f) {
                        const auto* corner = &town.indices[near->second[k]];
                        const auto middle = feet + glm::vec3(0, y, 0);
                        deepest = std::max(deepest, .3f - detail::length(middle - nearestIn(middle, town.points[corner[0]], town.points[corner[1]], town.points[corner[2]])));
                    }
            }
        }
    std::printf("  %u jumps, %u islands and %u without them, a body gets at most %.2f m into something\n", map.stats().jumps, map.stats().islands, walks.stats().islands, double(deepest));
    CHECK(deepest < .2f);
    // Against the search over many points, and with one search for all.
    const Dense dense(map);
    Dice dice{4};
    const Who who;
    int count = 0, over = 0;
    double sum = 0;
    float worst = 0;
    for (int i = 0; i < 200; ++i) {
        const auto a = *map.random(std::ref(dice)), b = *map.random(std::ref(dice));
        const auto path = map.path(a.at, b.at);
        CHECK(bool(path) == map.reaches(a.at, b.at) && map.fresh(path) && path.corners.size() > 1);
        if (!path)
            continue;
        float cost = 0;
        for (std::size_t k = 1; k < path.corners.size(); ++k) {
            const auto &from = path.corners[k - 1], &to = path.corners[k];
            cost += from.jumps ? detail::secondsOf(from.at, to.at, from.top) * who.jumping * who.speed : detail::length(detail::flat(to.at - from.at));
            if (!from.jumps) { // It can be walked.
                const auto start = map.nearest(from.at, {.side = .1f, .up = .5f, .down = .5f});
                const auto hit = start ? map.line(*start, to.at) : Hit{.wall = true};
                CHECK(!hit.wall || detail::length(detail::flat(hit.at - to.at)) < .02f);
            }
        }
        const float off = cost / std::max(dense.cost(a, b), 1.f) - 1;
        ++count, over += leapsIn(path) > 0, sum += double(off), worst = std::max(worst, off);
    }
    std::printf("  %d ways, %d with jumps, %.2f%% longer than the best, at most %.1f%%\n", count, over, sum / count * 100, double(worst) * 100);
    CHECK(count > 150 && over > 10 && sum / count < .001 && worst < .01f);
    // Blocks, doors and links come and go. In the end the jumps are those of a new map.
    std::vector<Obstacle> blocks;
    Map fresh(settings);
    fresh.add(view(town));
    for (int step = 0; step < 60; ++step) {
        for (int k = 0; k < 3; ++k)
            if (blocks.size() > 12 || (step > 40 && !blocks.empty()))
                map.remove(blocks.back()), blocks.pop_back();
            else if (const auto place = map.random(std::ref(dice))->at; true)
                blocks.insert(blocks.begin(), map.block(box({dice() * 3 + .5f, 2, dice() * 3 + .5f}), {.at = place + glm::vec3(0, 1, 0), .turn = glm::angleAxis(dice() * 6, glm::vec3(0, 1, 0))}));
        if (step % 3)
            map.finish();
        else
            map.update();
        CHECK(wrongParts(map).empty());
    }
    for (const auto one : blocks)
        map.remove(one);
    map.finish(), fresh.finish();
    CHECK(jumpsOf(map) == jumpsOf(fresh) && groundHash(map) == groundHash(fresh));
}

void jumpsFar() { // From one tile to the end of the next one, in files, and for a second body that jumps further.
    for (const bool small : {true, false}) {
        const float across = small ? 2.3f : 5.5f, edge = small ? -3.2f : -6.4f; // The far side of the tile over which the jump goes.
        const Settings set{.body = {.jumpAcross = across}, .cell = .1f, .tile = small ? 32 : 64, .threads = 0};
        test::Level s;
        floor(s, -.3f, -8, 12, 8), floor(s, -24, -8, -across - .2f, 8);
        Map whole(set);
        whole.add(view(s)), whole.finish();
        const auto bytes = whole.bake();
        for (const bool change : {true, false}) {
            Map map(set);
            CHECK(map.load(bytes) && map.path({5, 0, 0}, {-12, 0, -.1f}) && wrongParts(map).empty());
            if (change)
                map.block(box({4, 1, 30}), {.at = {edge - 2.8f, .5f, 0}});
            else
                map.unload({.low = {-100, -100}, .high = {edge, 100}});
            for (int i = 0; i < 40; ++i) {
                map.update();
                CHECK(wrongParts(map).empty());
            }
            CHECK(!map.path({5, 0, 0}, {-12, 0, -.1f}));
        }
    }
    // A jump in a file that begins or ends further away than any that is made.
    const Settings set{.body = {.jumpAcross = 1}, .cell = .1f, .threads = 0};
    test::Level s;
    floor(s, -30, -30, -7.5f, 30), floor(s, -4, -30, 30, 30);
    Map map(set);
    map.add(view(s)), map.finish();
    const auto& w = Access::of(map);
    int tried = 0;
    for (const auto& slot : w.slots)
        if (slot.tile && slot.x == 0 && slot.z == 0) {
            const float side = float(w.recipe.side) * w.recipe.cell, most = float(w.recipe.side + w.recipe.farthest) * w.recipe.cell, y = -float(slot.tile->base) * w.recipe.rise;
            const auto good = [&](float from, float to) {
                auto tile = *slot.tile;
                tile.jumps = {{.from = {glm::vec3(from, y, 1), glm::vec3(from, y, 3)}, .to = {glm::vec3(to, y, 1), glm::vec3(to, y, 3)}, .top = 1}};
                std::string why;
                return ++tried, detail::tileOf(detail::bytesOf(tile), w.recipe, why) != nullptr;
            };
            CHECK(good(side - .5f, most) && good(.5f, side - most) && !good(side - .5f, most + .2f) && !good(.5f, side - most - .2f) && !good(.5f, -most) && !good(most + .2f, 1) && !good(-most, 1));
        }
    CHECK(tried == 7);
    const Settings two{.others = {{.radius = .4f, .height = 2, .jumpAcross = 4}}, .threads = 0};
    test::Level islands;
    for (float x = -30; x < 30; x += 8)
        floor(islands, x, -20, x + 4.6f, 20);
    Map made(two), loaded(two);
    made.add(view(islands)), made.finish();
    const auto report = loaded.load(made.bake());
    CHECK(report && report.tiles == made.stats().tiles && jumpsOf(loaded) == jumpsOf(made) && loaded.path({-28, 0, 0}, {28, 0, 0}, {.body = 1}) && !loaded.path({-28, 0, 0}, {28, 0, 0}));
}
void sizes() { // Several bodies in one map. Each has the ground, the ways and the changes that a map of its own would have.
    const std::array<Body, 3> bodies{{{}, {.radius = .2f, .height = 1, .step = .3f, .slope = .8f}, {.radius = 1, .height = 2.9f, .step = .6f, .slope = .7f}}};
    const auto town = test::town(3, 5);
    const auto fill = [&](Map& map) {
        map.add(view(town));
        map.block(box({5, 2, 2}), {.at = {20, 1, 20}}), map.block(cylinder(1, 2), {.at = {40, 2.2f, 30}}); // One is above the ground.
        map.mark(box({9, 3, 9}), {.at = {30, 0, 44}}, 3);
        const auto door = map.door(box({22, 3, 1}), {.at = {33, 0, 22}}, 4);
        map.link({.from = {2, 0, 2}, .to = {64, 0, 64}, .seconds = 3, .reach = 4});
        map.finish();
        return door;
    };
    Map all({.body = bodies[0], .others = {bodies[1], bodies[2]}});
    const float cell = all.settings().cell;
    CHECK(cell == .2f / 3);
    const auto door = fill(all);
    CHECK(wrongParts(all).empty() && all.problems().empty());
    const auto file = all.bake();
    const auto& w = Access::of(all);
    unsigned tiles = 0;
    std::size_t size = 0;
    for (std::uint8_t body = 0; body < 3; ++body) {
        Map own({.body = bodies[body], .cell = cell});
        const auto gate = fill(own);
        for (const auto& slot : Access::of(own).slots) {
            const auto at = w.slotAt(slot.x, slot.z + body * detail::spaceApart);
            CHECK(at != nobody && detail::bytesOf(*w.slots[at].tile) == detail::bytesOf(*slot.tile));
        }
        tiles += own.stats().tiles, size += own.bake().size();
        Dice dice{3}, again{3};
        const auto overview = own.bakeOverview(20);
        CHECK(all.bakeOverview(20, {.body = body}) == overview);
        unsigned found = 0;
        for (int i = 0; i < 400; ++i) {
            if (i == 200)
                all.open(door, true), own.open(gate, true);
            const Who who{.body = body, .keys = i % 7 ? 0u : 4u};
            const Who same{.keys = who.keys};
            const auto a = all.random(std::ref(dice), who)->at, b = all.random(std::ref(dice), a, 40, who)->at;
            CHECK(a == own.random(std::ref(again), same)->at && b == own.random(std::ref(again), a, 40, same)->at);
            const auto path = all.path(a, b, who), truth = own.path(a, b, same);
            CHECK(path.is == truth.is && path.corners.size() == truth.corners.size() && path.length == truth.length && path.seconds == truth.seconds);
            for (std::size_t k = 0; k < path.corners.size(); ++k)
                CHECK(path.corners[k].at == truth.corners[k].at && path.corners[k].link.number == truth.corners[k].link.number);
            CHECK(all.reaches(a, b, who) == bool(path) && all.fresh(path, who));
            const auto here = *all.nearest(a, {}, who);
            CHECK(all.wall(here, 3, who).distance == own.wall(*own.nearest(a, {}, same), 3, same).distance);
            found += bool(path);
        }
        all.open(door, false);
        CHECK(found > 100);
    }
    CHECK(all.stats().tiles == tiles && file.size() == size);
    { // From a file, in parts, with an overview for each.
        Map map({.body = bodies[0], .others = {bodies[1], bodies[2]}, .cell = cell});
        CHECK(map.load(file) && map.stats().tiles == tiles);
        const auto door_ = map.door(box({22, 3, 1}), {.at = {33, 0, 22}}, 4); // Its number is that of the other one.
        CHECK(door_.number == door.number && map.restore(all.save()));
        map.finish();
        CHECK(groundHash(map) == groundHash(all) && wrongParts(map).empty());
        Map part({.body = bodies[0], .others = {bodies[1], bodies[2]}, .cell = cell, .threads = 0});
        for (std::uint8_t body = 0; body < 3; ++body)
            CHECK(part.loadOverview(all.bakeOverview(20, {.body = body})));
        CHECK(part.stream(all.bake({{-1, -1}, {33, 67}})));
        for (int i = 0; i < 400; ++i)
            part.update();
        Dice dice{9};
        unsigned waits = 0;
        for (std::uint8_t body = 0; body < 3; ++body)
            for (int i = 0; i < 60; ++i) {
                const Who who{.body = body};
                const auto a = part.random(std::ref(dice), who)->at, b = all.random(std::ref(dice), who)->at;
                const auto path = part.path(a, b, who);
                CHECK(path.is != Is::none && (path.is != Is::notLoaded || !part.loaded(path.missing)));
                waits += path.is == Is::notLoaded;
            }
        CHECK(waits > 30 && part.loaded({10, 0, 10}, 5) && !part.loaded({60, 0, 10}, 5));
        part.unload({{-1, -1}, {33, 67}});
        for (int i = 0; i < 400; ++i)
            part.update();
        CHECK(part.stats().tiles == 0);
        // Only what a map has bodies for is read, and it has to be there for all of them.
        Map one({.body = bodies[2], .cell = cell}), more({.body = bodies[2], .others = {{.radius = .5f}}, .cell = cell});
        CHECK(one.load(file) && one.random(std::ref(dice)) && one.stats().tiles < tiles / 2);
        const auto said = more.load(file);
        CHECK(!said && said.why.contains("radius of 0.5 m") && more.stats().tiles == 0);
    }
    { // Two that are the same in cells share their part of the file.
        const Settings twins{.body = {.radius = .3f}, .others = {{.radius = .6f}, {.radius = .29f}}, .cell = .1f};
        Map map(twins), one({.cell = .1f}), other(twins);
        map.add(view(town)), one.add(view(town)), map.finish(), one.finish();
        const auto bytes = map.bake();
        CHECK(bytes.size() < one.bake().size() * 2.5 && other.load(bytes) && other.loadOverview(map.bakeOverview()) && other.stats().tiles == map.stats().tiles && groundHash(other) == groundHash(map) && one.load(bytes));
        CHECK(other.nearest({2, 0, 2}, {}, {.body = 2}) && other.nearest({2, 0, 2})->at == other.nearest({2, 0, 2}, {}, {.body = 2})->at);
    }
    { // Who fits through what. A wall with a hole for a dog, a door for people and a gate.
        test::Level level;
        floor(level, 0, 0, 40, 20);
        test::box(level, {}, {0, 0, 9.8f}, {5, 4, 10.2f}), test::box(level, {}, {5, 1.2f, 9.8f}, {6, 4, 10.2f}), test::box(level, {}, {6, 0, 9.8f}, {15, 4, 10.2f}), test::box(level, {}, {15, 2.1f, 9.8f}, {16.2f, 4, 10.2f}), test::box(level, {}, {16.2f, 0, 9.8f}, {35, 4, 10.2f});
        Map map({.body = bodies[0], .others = {bodies[1], bodies[2]}, .cell = cell});
        map.add(view(level)), map.finish();
        const glm::vec3 a(5.5f, 0, 5), b(5.5f, 0, 15);
        std::array<float, 3> length{};
        for (std::uint8_t body = 0; body < 3; ++body)
            length[body] = map.path(a, b, {.body = body}).length;
        CHECK(length[1] < 10.1f && length[0] > 20 && length[0] < 25 && length[2] > 55);
        // A link is for all who have ground at both ends. A ledge is too narrow for the giant.
        test::Level ledge;
        floor(ledge, 10, 20, 12, 21, 3);
        map.add(view(ledge));
        map.link({.from = {11, 0, 18}, .to = {11, 3, 20.5f}});
        map.finish();
        CHECK(map.reaches(b, {11, 3, 20.5f}) && map.reaches(b, {11, 3, 20.5f}, {.body = 1}) && !map.reaches(b, {11, 3, 20.5f}, {.body = 2}) && map.problems().empty());
        map.link({.from = {30, 0, 18}, .to = {30, 3, 20.5f}}), map.finish();
        CHECK(map.problems().size() == 1 && map.problems()[0].contains("Link 2 ends"));
    }
    CHECK(refusal([&] { (void)all.path({}, {}, {.body = 3}); }).contains("Who::body is 3") && refusal([&] { (void)all.find({}, {}, {.body = 9}); }).contains("last body of this map is 2"));
    CHECK(Access::of(Map({.others = std::vector<Body>(255), .threads = 0})).recipes.size() == 256 && refusal([&] { Map({.others = std::vector<Body>(256)}); }).contains("up to 255"));
    { // Every body has its own ground, also in a file.
        std::vector<Body> others(40);
        for (std::size_t i = 0; i < others.size(); ++i)
            others[i].radius = .3f + float(i) * .01f;
        const Settings settings_{.others = others, .threads = 0};
        test::Level level;
        floor(level, 0, 0, 6, 6);
        Map map(settings_), other(settings_);
        map.add(view(level)), map.finish();
        CHECK(other.load(map.bake()) && groundHash(other) == groundHash(map));
        // The cost of a tile looks at the other bodies once for each place, and has the same value as alone.
        const auto& built = Access::of(map);
        std::map<detail::Key, std::size_t> known;
        for (const auto& [key, source] : built.sources) {
            std::map<detail::Key, std::size_t> alone;
            CHECK(built.costOf(key, source, known) == built.costOf(key, source, alone));
        }
        std::set<detail::Key> places;
        for (const auto& [key, source] : built.sources)
            places.insert({detail::inside(key.first), key.second});
        CHECK(known.size() == places.size() && places.size() * others.size() < built.sources.size());
        for (std::uint8_t body = 0; body <= others.size(); ++body)
            CHECK(map.nearest({3, 0, 3}, {}, {.body = body}) && other.nearest({3, 0, 3}, {}, {.body = body}));
    }
    CHECK(refusal([&] { Map({.body = {.radius = .1f}, .others = {{.radius = 9}}}); }).contains("a map each"));
    CHECK(refusal([&] { Map({.others = {{.radius = -1}}}); }).contains("radius"));
}

void openings() { // One side of a polygon, and beyond it openings with walls between them, from a part made at another time. A line goes through the one that it meets.
    test::Level before;
    floor(before, 0, 0, 25.6f, 25.6f);
    auto after = before;
    for (const float x : {1.5f, 4.f, 8.f, 11.f, 14.f, 17.f, 20.5f, 23.f})
        test::box(after, {}, {x, 0, 11.4f}, {x + .5f, 3, 12.6f});
    Map old({.threads = 0}), now({.threads = 0}), map({.threads = 0});
    old.add(view(before)), old.finish(), now.add(view(after)), now.finish();
    CHECK(map.load(old.bake({{0, 12.8f}, {25.6f, 25.6f}})) && map.load(now.bake({{0, 0}, {25.6f, 12.8f}})));
    map.finish();
    Dice dice{17};
    int free = 0, shut = 0;
    for (int i = 0; i < 30000; ++i) {
        const glm::vec3 from(1 + dice() * 23, 0, 13 + dice() * 5), to(from.x + (i % 3 ? (dice() - .5f) * 8 : 0), 0, 10.5f);
        const auto start = map.nearest(from, {.side = .01f});
        if (!start || to.x < 1 || to.x > 24)
            continue;
        bool open = true, close = false;
        for (float z = 12.8f; z > 10.6f; z -= .01f) {
            const auto at = start->at + (to - start->at) * ((z - start->at.z) / (to.z - start->at.z));
            open = open && map.nearest(at, {.side = .002f});
            if (const auto near = map.nearest(at, {.side = .5f}))
                close = close || map.wall(*near, .1f).distance < .03f;
        }
        const auto hit = map.line(*start, to);
        CHECK(close || hit.wall == !open);
        const auto seen = hit.at - start->at, wanted = to - start->at;
        CHECK(std::abs(seen.x * wanted.z - seen.z * wanted.x) < .003f * length(wanted));
        ++(hit.wall ? shut : free);
    }
    std::printf("  %d lines are free and %d are not\n", free, shut);
    CHECK(free > 5000 && shut > 5000);
}

void convex() { // Three crossing zones, whose simplified outline gave a concave polygon in which a line of sight did not end.
    const glm::vec3 a(-2, 0, -2), b(9, 0, -2), c(9, 0, 9), d(-2, 0, 9);
    const std::vector<glm::vec2> zones[]{{{-.066f, -1.348f}, {5.162f, .553f}, {4.377f, 2.713f}, {-.851f, .811f}}, {{9.819f, 3.165f}, {2.907f, 3.685f}, {2.449f, -2.411f}, {9.36f, -2.931f}}, {{2.753f, -1.505f}, {3.275f, 3.584f}, {-2.652f, 4.192f}, {-3.174f, -.897f}}};
    std::vector<detail::Mark> marks;
    for (const auto& zone : zones) {
        detail::Mark mark;
        mark.outline = zone, mark.low = -1, mark.high = 1, mark.area = std::uint8_t(marks.size() + 1);
        marks.push_back(mark);
    }
    detail::Triangle one, two;
    one.points = {a, d, c}, two.points = {a, c, b};
    detail::Builder builder({}, 0, 0, {one, two}, marks);
    while (!builder.step()) {}
    CHECK(builder.result() && builder.result()->polygons.size() > 3);
    const auto& tile = *builder.result();
    for (const auto& polygon : tile.polygons)
        for (std::size_t i = 0; i < polygon.count; ++i) {
            const auto at = [&](std::size_t k) { const auto& p = tile.points[polygon.points[k % polygon.count]]; return glm::ivec2(p.x, p.z); };
            const auto in = at(i + 1) - at(i), out = at(i + 2) - at(i + 1);
            CHECK(in.x * out.y >= in.y * out.x);
        }
}

void crouching() { // Under low ceilings, and only there.
    const Body adult{.crouched = 1.1f};
    test::Level level; // A wall with a duct of 1.3 m and, further away, a door.
    floor(level, 0, 0, 30, 20);
    test::box(level, {}, {0, 0, 9}, {5, 4, 11}), test::box(level, {}, {5, 1.3f, 9}, {6.2f, 4, 11}), test::box(level, {}, {6.2f, 0, 9}, {20, 4, 11}), test::box(level, {}, {20, 2.2f, 9}, {21.2f, 4, 11}), test::box(level, {}, {21.2f, 0, 9}, {30, 4, 11});
    Map map({.body = adult});
    map.add(view(level)), map.finish();
    const glm::vec3 a(5.6f, 0, 5), b(5.6f, 0, 15);
    CHECK(wrongParts(map).empty() && map.nearest({5.6f, 0, 10})->low && !map.nearest(a)->low && !map.nearest({20.6f, 0, 10})->low && !map.nearest({5.6f, 0, 8.4f})->low && map.nearest({5.6f, 0, 8.8f})->low);
    const auto under = map.path(a, b), around = map.path(a, b, {.crouching = never}), dear = map.path(a, b, {.crouching = 20});
    CHECK(under.length < 10.01f && around && around.length > 30 && dear.length > 30 && map.path(a, b, {.crouching = 6}).length < 10.01f);
    CHECK(!map.nearest({5.6f, 0, 10}, {.side = .5f}, {.crouching = never}) && map.wall(*map.nearest(a), 9, {.crouching = never}).wall);
    const auto door = map.door(box({2, 3, 1}), {.at = {20.6f, 1, 10}});
    map.finish();
    CHECK(map.path(a, b).length < 10.01f && map.path(a, b, {.crouching = never}).is == Is::ends && !map.reaches(a, b, {.crouching = never}) && map.reaches(a, b));
    map.remove(door);
    // Ground below an obstacle can be passed by crouching, down to a limit.
    const auto beam = map.block(box({30, .4f, 1}), {.at = {15, 1.5f, 5}});
    map.finish();
    CHECK(map.nearest({15, 0, 5})->low && !map.nearest({15, 0, 2})->low && map.reaches({15, 0, 2}, {15, 0, 8}) && !map.reaches({15, 0, 2}, {15, 0, 8}, {.crouching = never}));
    const auto lower = map.block(box({30, .4f, 1}), {.at = {15, 1.2f, 5}});
    map.finish();
    CHECK(!map.reaches({15, 0, 2}, {15, 0, 8}) && wrongParts(map).empty());
    map.remove(beam), map.remove(lower), map.mark(box({4, 3, 4}), {.at = {5.6f, 1, 10}}, 7), map.finish();
    CHECK(map.nearest({5.6f, 0, 10})->low && map.nearest({5.6f, 0, 10})->kind == 7 && !map.nearest({5.6f, 0, 8.3f})->low && map.nearest({5.6f, 0, 8.3f})->kind == 7);
    { // From a file.
        Map other({.body = adult}), upright;
        CHECK(other.load(map.bake()) && other.nearest({5.6f, 0, 10})->low && upright.load(map.bake()).why.contains("other Settings"));
    }
    // In a town: whoever does not crouch has the same ground as in a map where nobody does.
    const auto town = test::town(4, 11);
    Map low({.body = adult}), plain;
    low.add(view(town)), plain.add(view(town)), low.finish(), plain.finish();
    CHECK(wrongParts(low).empty() && low.stats().bytes < plain.stats().bytes * 1.5);
    Dice dice{4};
    const Who upright{.crouching = never};
    float more = 0, less = 0, worst = 0;
    int bent = 0, shorter = 0;
    for (int i = 0; i < 6000; ++i) {
        const auto p = low.random(std::ref(dice), upright)->at, q = plain.random(std::ref(dice))->at;
        const auto there = plain.nearest(p, {.side = .4f, .up = .3f, .down = .3f}), here = low.nearest(q, {.side = .4f, .up = .3f, .down = .3f}, upright);
        more += !there || length(there->at - p) > .15f, less += !here || length(here->at - q) > .15f;
        bent += low.nearest(low.random(std::ref(dice))->at)->low;
        if (i % 10)
            continue;
        const auto way = low.path(p, q, upright), before = plain.path(p, q), best = low.path(p, q, {.crouching = 1});
        if (way && before && length(way.corners[0].at - before.corners[0].at) < .01f)
            worst = std::max(worst, std::abs(way.length - before.length) / std::max(before.length, 5.f)), shorter += best.length < way.length - .5f;
    }
    std::printf("  upright: %.2f%% more and %.2f%% less ground than without crouching, ways differ by %.1f%% at most. %.1f%% of all ground is low, and %d of 600 ways are shorter\n", double(more) / 60, double(less) / 60, double(worst) * 100, bent / 60., shorter);
    CHECK(more < 6 && less < 6 && worst < .01f && bent > 10);
    CHECK(refusal([] { Map({.body = {.crouched = 2}}); }).contains("Body::crouched is 2") && refusal([] { Map({.body = {.height = 14, .crouched = 2}}); }).contains("Settings::rise"));
}

void longWays() { // A search that is too much for one step goes on in the next ones, and gives the same way.
    test::Level level;
    floor(level, 0, 0, 80, 80);
    for (int i = 1; i < 8; ++i)
        test::box(level, {}, {float(i % 2) * 3, 0, float(i) * 10}, {77 + float(i % 2) * 3, 3, float(i) * 10 + .5f});
    for (int i = 0; i < 300; ++i) { // So that there is something to search.
        const float x = 2 + float(i % 30) * 2.6f, z = 3 + float(i / 30) * 8 + float(i % 3);
        test::box(level, {}, {x, 0, z}, {x + .6f, 3, z + .6f});
    }
    Map map({.searched = 100, .threads = 0});
    map.add(view(level)), map.finish();
    const glm::vec3 a(2, 0, 1.5f), b(40, 0, 78);
    const auto whole = map.path(a, b);
    CHECK(whole && whole.searched > 1000);
    const auto first = map.find(a, b), second = map.find(b, a), dropped = map.find(a, b);
    std::vector<Ticket> near;
    std::optional<Path> one, two;
    int steps = 0, slowest = 0;
    for (; !one || !two; ++steps) {
        CHECK(steps < 400);
        near.push_back(map.find(a, a + glm::vec3(float(steps % 5) + 1, 0, 0)));
        map.update();
        CHECK(map.stats().searched <= 100 + 25 + 40);
        if (steps == 3)
            map.forget(dropped);
        if (!one)
            one = map.take(first);
        if (!two)
            two = map.take(second);
        for (std::size_t i = 0; i < near.size(); ++i) // The others do not wait for them.
            if (near[i] && map.take(near[i]))
                slowest = std::max(slowest, steps - int(i)), near[i] = {};
    }
    std::printf("  %u polygons in %d steps, the others after %d\n", whole.searched, steps, slowest + 1);
    CHECK(slowest <= 4 && steps > 50);
    CHECK(one->length == whole.length && one->searched == whole.searched && one->polygons == whole.polygons && std::abs(two->length - whole.length) < .01f);
    CHECK(!map.take(dropped));
    const auto again = map.find(a, b); // Also while the ground changes in every step.
    std::optional<Path> three;
    for (steps = 0; !three; ++steps, three = map.take(again)) {
        CHECK(steps < 200);
        map.block(box({.5f, 1, .5f}), {.at = {60 + float(steps % 10), .5f, 5}}), map.update();
    }
    CHECK(*three && std::abs(three->length - whole.length) < 1);
}
// Hundreds of ways to one place are looked for at once. Each is as good as if it were alone.
struct Together {
    unsigned steps = 0, others = 0; // `others`: with another result than alone.
    float worst = 0, mean = 0;
    std::uint64_t sum = 14695981039346656037u;
    std::vector<Path> all;
};
Together together(Map& map, std::span<const glm::vec3> from, std::span<const glm::vec3> to, const Who& who, const std::function<void(unsigned, std::vector<Ticket>&)>& each = {}) {
    Together out;
    std::vector<Ticket> tickets;
    for (std::size_t i = 0; i < from.size(); ++i)
        tickets.push_back(map.find(from[i], to[i % to.size()], who));
    out.all.resize(from.size());
    for (std::size_t left = from.size(); left && out.steps < 2000; ++out.steps) {
        if (each)
            each(out.steps, tickets);
        map.update();
        left = 0;
        for (std::size_t i = 0; i < from.size(); ++i)
            if (tickets[i]) {
                if (auto path = map.take(tickets[i]))
                    out.all[i] = std::move(*path), tickets[i] = {};
                else
                    ++left;
            }
    }
    for (std::size_t i = 0; i < from.size(); ++i) {
        const auto& path = out.all[i];
        if (path.corners.empty())
            continue;
        const auto alone = map.path(from[i], to[i % to.size()], who);
        const float off = path.seconds / std::max(alone.seconds, .1f) - 1;
        out.others += path.is != alone.is || detail::length(path.corners.back().at - alone.corners.back().at) > .02f || detail::length(path.corners[0].at - alone.corners[0].at) > .02f || !map.fresh(path, who);
        out.worst = std::max(out.worst, off), out.mean += off / float(from.size());
        out.sum = (out.sum ^ std::uint64_t(path.length * 4096)) * 1099511628211u;
        for (std::size_t k = 0; k + 1 < path.corners.size() && map.fresh(path, who); ++k) // Everybody can walk it.
            if (!path.corners[k].leaves()) {
                const auto to_ = path.corners[k + 1].at, way = to_ - path.corners[k].at;
                const auto aside = glm::vec3(-way.z, 0, way.x) * (.002f / std::max(detail::length(way), .01f));
                bool free = false; // Two millimetres to a side at most, past a corner.
                for (const float side : {0.f, 1.f, -1.f}) {
                    const auto a = map.nearest(path.corners[k].at + aside * side, {.side = .1f, .up = .5f, .down = .5f}, who);
                    const auto hit = a ? map.line(*a, to_ + aside * side, who) : Hit{.wall = true};
                    free = free || !hit.wall || detail::length(detail::flat(hit.at - to_)) < .02f;
                }
                CHECK(free);
            }
    }
    return out;
}
void crowded() {
    const auto town = test::town(5, 7);
    Dice dice;
    Map map({.threads = 0});
    map.add(view(town)), map.finish();
    const auto goal = map.nearest({55, 0, 55}, {.side = 12})->at;
    std::vector<glm::vec3> from, one{goal}, places;
    for (int i = 0; i < 500; ++i)
        from.push_back(map.random(std::ref(dice))->at);
    {
        const auto all = together(map, from, one, {});
        std::printf("  500 to one place: %u steps, worst %.2f%%, %016llx\n", all.steps, double(all.worst) * 100, static_cast<unsigned long long>(all.sum));
        CHECK(all.steps < 20 && !all.others && all.worst < .002f);
        CHECK(all.sum == 0xeae7fceab4b204ab);
    }
    for (int i = 0; i < 40; ++i)
        places.push_back(map.random(std::ref(dice), goal, 4)->at);
    {
        const auto all = together(map, from, places, {});
        std::printf("  500 to places near to it: %u steps, worst %.1f%%, mean %.2f%%\n", all.steps, double(all.worst) * 100, double(all.mean) * 100);
        CHECK(!all.others && all.worst < .08f && all.mean < .002f);
    }
    { // Over jumps, which lead in one direction, so the shared search takes them backwards.
        Map high({.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1}, .threads = 0});
        high.add(view(town)), high.finish();
        for (const float jumping : {2.f, .8f}) {
            const auto all = together(high, from, one, {.jumping = jumping});
            int over = 0;
            for (const auto& path : all.all)
                over += leapsIn(path) > 0;
            std::printf("  with jumps: %u steps, %d jump, worst %.1f%%, mean %.2f%%\n", all.steps, over, double(all.worst) * 100, double(all.mean) * 100);
            CHECK(!all.others && over > 20 && all.worst < .08f && all.mean < .005f);
        }
    }
    // Dear and forbidden ground, a door with a key, and links, one of them quicker than walking and one in one direction only.
    for (int i = 0; i < 8; ++i)
        map.mark(box({12, 6, 12}), {.at = {float(i * 31 % 100), 0, float(i * 47 % 100)}}, i % 4 ? 1 : 2);
    const auto door = map.door(box({6, 4, 6}), {.at = {float(30), 0, 40}}, 1);
    map.open(door, false);
    const auto place = [&](float x, float z) { // Of the starts that can get to the goal, the nearest one.
        return *std::ranges::min_element(from, {}, [&](glm::vec3 at) { return map.reaches(at, goal) ? detail::length(detail::flat(at) - glm::vec2(x, z)) : 1e9f; });
    };
    const auto quick = map.link({.from = place(5, 5), .to = place(50, 52), .seconds = 2, .both = false});
    map.link({.from = place(100, 60), .to = place(60, 60), .seconds = 9, .kind = 1}), map.link({.from = place(56, 50), .to = place(100, 100), .seconds = 1, .both = false});
    map.finish();
    for (const auto keys : {0u, 1u})
        for (const auto kind : {1.f, 2.5f}) {
            Who who{.keys = keys};
            who.price[1] = kind, who.price[2] = never;
            const auto all = together(map, from, one, who);
            std::printf("  with prices of %.1f: %u steps, worst %.1f%%, mean %.2f%%\n", double(kind), all.steps, double(all.worst) * 100, double(all.mean) * 100);
            CHECK(!all.others && all.worst < (kind == 1 ? .002f : .08f) && all.mean < .005f);
            unsigned over = 0;
            for (const auto& path : all.all)
                over += unsigned(std::ranges::count(path.corners, quick, &Corner::link));
            CHECK(over > 5);
        }
    // A ticket that was given back gets no answer, and all others get paths on the ground as it is at the end.
    unsigned gone = 0;
    const auto all = together(map, from, one, {}, [&](unsigned step, std::vector<Ticket>& tickets) {
        if (step == 2)
            for (std::size_t i = 0; i < tickets.size(); i += 5)
                if (tickets[i])
                    map.forget(tickets[i]), tickets[i] = {}, ++gone;
        if (step == 4)
            map.block(box({14, 4, 1}), {.at = goal + glm::vec3(0, 0, 3)});
    });
    unsigned late = 0;
    for (const auto& path : all.all)
        late += !path.corners.empty() && !map.fresh(path);
    std::printf("  the ground changes meanwhile: %u steps, %u given back, %u before the change\n", all.steps, gone, late);
    CHECK(gone > 50 && all.steps < 100 && unsigned(std::ranges::count(all.all, 0u, &Path::version)) == gone && late < 300);

    // A goal that most cannot get to. Those on its island can.
    test::Level land, island;
    floor(land, 0, 0, 60, 60), floor(island, 65, 20, 85, 40), test::box(land, {}, {30, 0, 10}, {31, 3, 60});
    Map sea({.threads = 0});
    sea.add(view(land)), sea.add(view(island)), sea.finish();
    from.clear();
    for (int i = 0; i < 400; ++i)
        from.push_back(i % 9 ? glm::vec3((i % 2 ? 1.f : 32.f) + dice() * 27, 0, 1 + dice() * 58) : glm::vec3(66 + dice() * 18, 0, 21 + dice() * 18));
    one = {{75, 0, 30}};
    auto far = together(sea, from, one, {});
    CHECK(!far.others && far.worst < .002f && far.steps < 20);
    CHECK(std::ranges::count(far.all, Is::ends, &Path::is) == 355);
    // The same with a ship that goes there and turns. Everybody ends on deck, where the goal is now.
    const auto ship = sea.platform({.at = {62.5f, 0, 30}});
    test::Level deck;
    floor(deck, -2, -8, 2, 8);
    sea.add(view(deck), {}, 1, ship);
    sea.link({.from = {59.5f, 0, 30}, .to = {-1.5f, 0, 0}, .toOn = ship}), sea.link({.from = {1.5f, 0, 0}, .to = {65.5f, 0, 30}, .fromOn = ship});
    sea.drive(ship, {.at = {64, .3f, 31}, .turn = glm::angleAxis(.2f, glm::vec3(0, 1, 0))}), sea.finish();
    far = together(sea, from, one, {});
    CHECK(!far.others && far.worst < .002f && std::ranges::count(far.all, Is::complete, &Path::is) == 400);
    one = {{64.5f, .3f, 36}};
    far = together(sea, from, one, {});
    CHECK(!far.others && far.worst < .002f && std::ranges::all_of(far.all, [&](const Path& path) { return path.corners.back().on == ship; }));
}
void changes() {
    test::Level level;
    floor(level, -16, -16, 16, 16);
    Map map, slow({.threads = 0});
    map.add(view(level)), map.finish();
    slow.add(view(level)), slow.finish();
    const auto before = groundHash(map);
    std::vector<Obstacle> all, others;
    // Over four tiles, and in the same step with threads and without.
    all.push_back(map.block(box({3, 2, 3}), {.at = {0, 1, 0}})), others.push_back(slow.block(box({3, 2, 3}), {.at = {0, 1, 0}}));
    unsigned steps = 0;
    while (map.nearest({0, 0, 0}, {.side = .5f})) {
        map.update(), slow.update(), ++steps;
        CHECK(steps < 60);
        CHECK(bool(map.nearest({0, 0, 0}, {.side = .5f})) == bool(slow.nearest({0, 0, 0}, {.side = .5f})));
    }
    std::printf("  four tiles after %u steps\n", steps);
    CHECK(steps <= 10);
    CHECK(groundHash(map) == groundHash(slow));
    CHECK(std::abs(map.nearest({0, 0, 1}, {.side = 2})->at.z - 1.8f) < .15f); // With room for the body.
    Dice dice{9};
    for (int i = 0; i < 100; ++i)
        all.push_back(map.block(i % 2 ? cylinder(2, .5f) : box({1, 2, .5f}), {.at = {dice() * 28 - 14, 1, dice() * 28 - 14}, .turn = glm::angleAxis(dice() * 6, glm::vec3(0, 1, 0))}));
    map.finish();
    for (const auto& w = Access::of(map); const auto& [number, mark] : w.marks) {
        const auto middle = mark.mark.outline.empty() ? mark.mark.centre : (mark.mark.outline[0] + mark.mark.outline[2]) * .5f;
        CHECK(!map.nearest({middle.x, 0, middle.y}, {.side = .2f}));
    }
    for (const auto one : all)
        map.remove(one);
    map.finish();
    CHECK(groundHash(map) == before && map.problems().empty());
    // Asked for in one step and answered over some, always the same ones.
    std::vector<Ticket> tickets;
    for (int i = 0; i < 40; ++i)
        tickets.push_back(map.find({-15, 0, dice() * 30 - 15}, {15, 0, dice() * 30 - 15}));
    map.forget(tickets[5]);
    CHECK(!map.take(tickets[0]));
    map.update();
    CHECK(map.take(tickets[0]) && !map.take(tickets[0]) && !map.take(tickets[5]));
}

void files() {
    const auto town = test::town(2, 3);
    Map made;
    made.add(view(town)), made.finish();
    const auto bytes = made.bake();
    std::printf("  baked: %zu kB for %u tiles\n", bytes.size() / 1024, made.stats().tiles);
    Map map;
    const auto report = map.load(bytes);
    CHECK(report && report.tiles == made.stats().tiles && groundHash(map) == groundHash(made));
    // Ground from a file can change like any other.
    const auto a = made.block(box({2, 3, 2}), {.at = {10, 0, 10}}), b = map.block(box({2, 3, 2}), {.at = {10, 0, 10}});
    made.finish(), map.finish();
    CHECK(groundHash(map) == groundHash(made) && groundHash(map) != 0);
    made.remove(a), map.remove(b), made.finish(), map.finish();
    CHECK(groundHash(map) == groundHash(made));
    Map thin({.body = {.radius = .25f}});
    const auto wrong = thin.load(bytes);
    CHECK(!wrong && wrong.why.contains("Settings::cell") && thin.stats().tiles == 0);
    CHECK(!thin.load({}) && thin.load(std::as_bytes(std::span("this is no ground at all, only some text that is long enough to have a head of a file, with all the numbers that say how the ground was made"))).why.contains("not made by Map::bake()"));
    // Damage is found, and the rest is loaded.
    Dice dice{21};
    for (int i = 0; i < 300; ++i) {
        auto damaged = bytes;
        const auto at = std::size_t(dice() * float(bytes.size() - 1));
        if (i % 3 == 0)
            damaged.resize(at);
        else
            damaged[at] ^= std::byte(1 << (i % 8));
        Map other({.threads = 0});
        const auto said = other.load(damaged);
        CHECK(!said && other.stats().tiles <= report.tiles);
    }
    auto away = bytes; // The position in the head of the first tile, which would lead to a body that this map does not have.
    away[103] ^= std::byte(0x40);
    Map far({.threads = 0}), slow({.threads = 0});
    const auto loaded = far.load(away), streamed = slow.stream(away);
    CHECK(loaded.refused.size() == 1 && loaded.refused[0].why.contains("position") && loaded.tiles + 1 == report.tiles);
    CHECK(streamed.refused.size() == 1 && streamed.tiles + 1 == report.tiles && slow.problems().size() == 1);
    auto fewer = bytes; // The number of tiles.
    fewer[8] ^= std::byte(1);
    Map none({.threads = 0});
    CHECK(!none.load(fewer) && none.stats().tiles <= report.tiles);
    // What was on its way before the load does not take ground away.
    Map busy({.threads = 0});
    (void)busy.block(box({1, 1, 1}), {.at = {200, 0, 200}}), busy.update();
    CHECK(busy.load(bytes) && busy.nearest({10, 0, 10}, {.side = 5}));
    for (int i = 0; i < 40; ++i) {
        busy.update();
        CHECK(busy.nearest({10, 0, 10}, {.side = 5}));
    }
    // The bytes of a tile without a sum over them, as another program could write them.
    const auto& w = Access::of(made);
    for (int i = 0; i < 4000; ++i) {
        const auto& slot = w.slots[std::size_t(dice() * float(w.slots.size()))];
        if (!slot.tile)
            continue;
        auto tile = detail::bytesOf(*slot.tile);
        for (int k = 0; k <= i % 3; ++k)
            tile[std::size_t(dice() * float(tile.size()))] = std::byte(std::uint8_t(dice() * 256));
        std::string why;
        CHECK(detail::tileOf(tile, w.recipe, why) || !why.empty());
    }
}

void saves() {
    test::Level level;
    floor(level, 0, 0, 20, 10), test::box(level, {}, {9.8f, 0, 0}, {10.2f, 3, 4}), test::box(level, {}, {9.8f, 0, 6}, {10.2f, 3, 10});
    const auto load = [&](Map& map) {
        map.add(view(level));
        const auto door = map.door(box({.4f, 2, 2}), {.at = {10, 1, 5}});
        map.link({.from = {8, 0, 1}, .to = {12, 0, 1}});
        map.finish();
        return door;
    };
    Map map;
    const auto door = load(map);
    map.open(door, true);
    const auto crate = map.block(box({1, 1, 1}), {.at = {4, .5f, 5}});
    map.finish();
    const auto bytes = map.save();
    Map other;
    const auto same = load(other);
    const auto extra = other.block(cylinder(2, 1), {.at = {16, 1, 5}}), own = other.block(cylinder(2, .5f), {.at = {13, 1, 2}}, false);
    other.finish();
    CHECK(other.restore(bytes) && other.isOpen(same));
    other.finish();
    CHECK(other.save() == bytes && !other.nearest({13, 0, 2}, {.side = .3f}));
    other.remove(own), other.finish();
    CHECK(groundHash(other) == groundHash(map) && !other.nearest({4, 0, 5}, {.side = .3f}) && other.nearest({16, 0, 5}, {.side = .3f}));
    other.remove(Obstacle{crate.number, other.id()}), other.finish();
    CHECK(other.nearest({4, 0, 5}, {.side = .3f}) && other.problems().empty());
    (void)extra;
    // The later of two zones is on top, and still is after a load that brings the first one back.
    Map zones;
    zones.add(view(level));
    const auto mud = zones.mark(box({2, 2, 2}), {.at = {5, 0, 5}}, 1);
    (void)zones.mark(box({2, 2, 2}), {.at = {5, 0, 5}}, 2), zones.finish();
    const auto both = zones.save();
    CHECK(zones.nearest({5, 0, 5})->kind == 2);
    zones.remove(mud);
    CHECK(zones.restore(both));
    zones.finish();
    CHECK(zones.nearest({5, 0, 5})->kind == 2);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        auto damaged = bytes;
        damaged[i] ^= std::byte(16);
        CHECK(!other.restore(damaged) && !other.restore(std::span(bytes).first(i)));
    }
}
// A world that is loaded in parts. What is not loaded is never taken for what is not there.
void inParts(const Body& body) {
    auto level = test::town(6, 3); // 132 m on a side.
    floor(level, 300, 0, 330, 30), floor(level, 200, 200, 216, 216); // Two islands. A link leads to the first one.
    const LinkSettings bridge{.from = {131, 0, 5}, .to = {301, 0, 5}, .seconds = 40, .kind = 3, .reach = 3};
    const Settings settings{.body = body, .threads = 0};
    Map whole({.body = body});
    whole.add(view(level));
    const auto over = whole.link(bridge);
    whole.finish();
    CHECK(whole.problems().empty());
    constexpr float size = 32;
    constexpr int many = 11;
    std::vector<std::vector<std::byte>> baked;
    const auto area = [](int i) { return Area{glm::vec2(float(i % many), float(i / many)) * size - size * .5f, glm::vec2(float(i % many + 1), float(i / many + 1)) * size - size * .5f}; };
    unsigned tiles = 0;
    for (int i = 0; i < many * many; ++i) {
        baked.push_back(whole.bake(area(i)));
        Map one(settings);
        const auto report = one.load(baked.back());
        CHECK(report);
        tiles += report.tiles;
    }
    CHECK(tiles == whole.stats().tiles);
    const auto overview = whole.bakeOverview(48);
    std::printf("  overview: %zu kB for %u tiles\n", overview.size() / 1024, tiles);
    { // All parts are the whole again, in any order and beside each other.
        Map all(settings);
        all.link(bridge);
        for (int i = 0; i < many * many; ++i) {
            const auto& bytes = baked[std::size_t(i * 47 % (many * many))];
            CHECK(i % 2 ? all.load(bytes) : all.stream(bytes));
        }
        while (all.stats().waiting)
            all.update();
        CHECK(groundHash(all) == groundHash(whole) && all.stats().islands == whole.stats().islands);
    }
    // Any parts loaded, with and without an overview, against the whole world.
    Dice dice{77};
    std::array<int, 4> seen{};
    double worst = 0, sum = 0;
    int counted = 0;
    for (int round = 0; round < 24; ++round) {
        Map map(settings);
        const bool knows = round % 3;
        if (knows) {
            CHECK(map.loadOverview(overview));
        } else // It had everything once.
            for (const auto& bytes : baked)
                CHECK(map.load(bytes));
        map.link(bridge);
        const float part = .15f + .8f * dice();
        for (int i = 0; i < many * many; ++i)
            if (const bool in = dice() < part; knows && in) {
                CHECK(map.load(baked[std::size_t(i)]));
            } else if (!knows && !in)
                map.unload(area(i));
        map.finish();
        CHECK(map.problems().empty());
        for (int i = 0; i < 60; ++i) {
            const auto a = whole.random(std::ref(dice))->at, b = whole.random(std::ref(dice))->at;
            const auto truth = whole.path(a, b), found = map.path(a, b);
            ++seen[std::size_t(found.is)];
            CHECK(truth || !found);
            if (truth)
                CHECK(found.is == Is::complete || found.is == Is::notLoaded);
            const auto start = map.nearest(a); // Maybe across the border of what is loaded.
            CHECK(start ? !found.corners.empty() && found.corners[0].at == start->at : found.is == Is::notLoaded && found.corners.empty());
            const bool here = start && length(start->at - a) < .1f;
            if (truth && found.is == Is::notLoaded && here) {
                CHECK(!map.loaded(found.missing));
                CHECK(length(found.missing - found.corners.back().at) < 7 || length(found.corners.back().at - bridge.from) < 4 || length(found.corners.back().at - bridge.to) < 4);
                if (knows && truth.seconds > 20) {
                    const double off = double((found.seconds + found.rest / 3.5f) / truth.seconds);
                    worst = std::max(worst, off), sum += off, ++counted;
                }
            }
            if (knows && !truth && truth.is == Is::ends && here) // The overview knows that there is no way.
                CHECK(found.is == Is::ends);
        }
    }
    std::printf("  complete %d, ends %d, notLoaded %d, none %d. What is said to be left: %.2f of the truth, at most %.2f\n", seen[0], seen[1], seen[2], seen[3], sum / counted, worst);
    CHECK(seen[0] > 50 && seen[2] > 200 && sum / counted > .85 && sum / counted < 1.2 && worst < 2);
    // Somebody walks through the world, and only the parts around are there.
    Map map(settings);
    CHECK(map.loadOverview(overview));
    const auto link = map.link(bridge);
    const auto crate = map.block(box({2, 2, 2}), {.at = {60, 1, 60}});
    glm::vec3 at = whole.nearest({3, 0, 128}, {.side = 4})->at;
    const glm::vec3 goal(325, 0, 25);
    const auto best = whole.path(at, goal);
    CHECK(best);
    glm::vec3 ahead = at;
    const auto keep = [&] {
        for (int i = 0; i < many * many; ++i) {
            const auto part = area(i);
            const auto away = [&](glm::vec3 p) { return detail::length(glm::max(glm::max(part.low - detail::flat(p), detail::flat(p) - part.high), glm::vec2(0))); };
            const float off = std::min(away(at), away(ahead) + 8);
            if (const bool there = map.loaded({(part.low.x + part.high.x) * .5f, 0, (part.low.y + part.high.y) * .5f}, size * .5f - .1f); !there && off < 12) {
                CHECK(map.stream(baked[std::size_t(i)]));
            } else if (off > 24)
                map.unload(part);
        }
    };
    float seconds = 0;
    unsigned most = 0;
    int asked = 0, leaps = 0;
    for (; length(at - goal) > .5f; ++asked) {
        CHECK(asked < 200);
        keep();
        do
            map.update();
        while (map.stats().waiting);
        most = std::max(most, map.stats().tiles);
        const auto path = map.path(at, goal);
        CHECK(path.is == Is::complete || path.is == Is::notLoaded);
        ahead = path.is == Is::notLoaded ? path.missing : at;
        float left = 16; // Metres until it asks again.
        for (std::size_t i = 1; i < path.corners.size() && left > 0; ++i) {
            const auto step = path.corners[i].at - path.corners[i - 1].at;
            if (path.corners[i - 1].jumps) {
                at = path.corners[i].at, seconds += detail::secondsOf(path.corners[i - 1].at, at, path.corners[i - 1].top) * 2, ++leaps; // Its price.
                continue;
            }
            if (path.corners[i - 1].link) {
                CHECK(path.corners[i - 1].link == link);
                at = path.corners[i].at, seconds += bridge.seconds, left = 0;
                continue;
            }
            const float size_ = length(step), part = std::min(1.f, left / std::max(size_, 1e-6f));
            at = path.corners[i - 1].at + step * part, left -= size_, seconds += size_ * part / 3.5f;
        }
    }
    std::printf("  walked for %.1f s, and %.1f s is best. Never more than %u of %u tiles\n", seconds, best.seconds, most, tiles);
    CHECK(seconds < best.seconds * 1.25f && most < tiles / 2 && map.problems().empty());
    // What was put there is still there when its ground comes back.
    CHECK(!map.nearest({60, 0, 60}, {.side = .5f}));
    map.unload({}), map.finish();
    CHECK(map.stats().tiles == 0 && map.stats().islands == 0 && !map.loaded({60, 0, 60}));
    CHECK(map.path({3, 0, 3}, {60, 0, 60}).is == Is::notLoaded);
    for (const auto& bytes : baked)
        CHECK(map.stream(bytes));
    map.finish();
    Map again({.body = body});
    again.add(view(level)), again.block(box({2, 2, 2}), {.at = {60, 1, 60}}), again.finish();
    CHECK(groundHash(map) == groundHash(again) && map.path({3, 0, 3}, goal));
    map.remove(crate), map.finish();
    CHECK(groundHash(map) == groundHash(whole));
    whole.remove(over), whole.finish();
    CHECK(whole.path({3, 0, 3}, goal).is == Is::ends);
    // Again and again, nothing grows.
    const auto& w = Access::of(map);
    std::array<std::size_t, 6> full{};
    for (int i = 0; i < 60; ++i) {
        map.unload(i % 2 ? Area{{0, 0}, {70, 200}} : Area{{50, 0}, {200, 80}});
        for (int k = 0; k < 6; ++k)
            map.update();
        for (const auto& bytes : baked)
            if (dice() < .3f || i % 10 == 9)
                CHECK(map.stream(bytes));
        if (i % 10 == 9) {
            map.finish();
            CHECK(groundHash(map) == groundHash(whole));
            const std::array now{w.slots.size(), std::size_t(w.sideRanges.end), std::size_t(w.pieceRanges.end), std::size_t(w.besideRanges.end), w.corners.size(), w.sources.size()};
            if (i > 20)
                for (std::size_t k = 0; k < now.size(); ++k)
                    CHECK(now[k] <= full[k] + full[k] / 10);
            else
                full = now;
        }
    }
    // Damage.
    for (int i = 0; i < 300; ++i) {
        auto damaged = overview;
        const auto place = std::size_t(dice() * float(overview.size() - 1));
        if (i % 3 == 0)
            damaged.resize(place);
        else
            damaged[place] ^= std::byte(1 << (i % 8));
        CHECK(!map.loadOverview(damaged));
    }
    CHECK(map.path({3, 0, 3}, goal));
    CHECK(refusal([&] { (void)map.bakeOverview(0); }).contains("size"));
    Map thin({.body = {.radius = .25f}});
    CHECK(thin.loadOverview(overview).why.contains("other Settings"));
    auto part = baked[0];
    part[part.size() / 2] ^= std::byte(1);
    const auto before = map.problems().size();
    CHECK(map.stream(part));
    map.finish();
    CHECK(map.problems().size() == before + 1);
}
// Ground that moves: the same ground, somewhere else.
void parts() { inParts({}); }
void partsJumping() { inParts({.jumpAcross = 1.5f, .jumpDown = 4, .jumpUp = 1}); }
void platforms() {
    constexpr float quarter = 1.57079633f;
    const auto turned = [](float yaw) { return glm::quat(test::cosine(yaw / 2), 0, test::sine(yaw / 2), 0); };
    const auto same = [](glm::vec3 a, glm::vec3 b) { return length(a - b) < 1e-3f; };
    const auto about = [](glm::vec3 a, glm::vec3 b) { return length(a - b) < .1f; };
    test::Level deck, quay; // A deck of 24 by 10 metres with a cabin in its middle, and land beside it.
    floor(deck, -12, -5, 12, 5), test::box(deck, {}, {-4, 0, -2}, {4, 3, 2});
    floor(quay, -30, 6, 30, 20);
    Map still, map;
    still.add(view(deck)), still.finish();
    const Pose far{{100, 3, -40}, turned(2)};
    const auto ship = map.platform(far);
    map.add(view(quay)), map.add(view(deck), {}, 1, ship);
    map.finish();
    CHECK(map.pose(ship).at == far.at && map.problems().empty() && map.stats().islands == 4); // The cabin has a roof and a floor.
    CHECK(!map.nearest({-10, 0, 0}, {.side = .5f}));
    const auto on = [&](glm::vec3 p) { return map.pose(ship).at + map.pose(ship).turn * p; };
    // Queries use world space. Paths on it are those of the deck at rest, bit for bit.
    const glm::vec3 from(-10, 0, .5f), to(10, 0, -.3f);
    const auto rest = still.path(from, to);
    for (const Pose& pose : {far, Pose{{-7, 0, 300}, turned(-1)}, Pose{{4, 9, 2}, glm::normalize(turned(.5f) * glm::quat(1, .1f, 0, -.05f))}}) {
        map.drive(ship, pose);
        const auto spot = map.nearest(on(from));
        CHECK(spot && spot->on == ship && same(spot->at, on(still.nearest(from)->at)));
        const auto path = map.path(on(from), on(to));
        CHECK(path && path.corners.size() == rest.corners.size() && path.corners.size() > 2 && std::abs(path.length - rest.length) < 1e-3f);
        for (std::size_t i = 0; i < path.corners.size(); ++i) {
            const auto& c = path.corners[i];
            CHECK(c.on == ship && same(c.local, rest.corners[i].at) && same(c.at, on(c.local)) && same(map.now(c), c.at));
        }
        const auto hit = map.line(*spot, on(to));
        CHECK(hit.wall && same(hit.at, on(still.line(*still.nearest(from), to).at)) && same(hit.normal, map.pose(ship).turn * glm::vec3(-1, 0, 0)));
        CHECK(same(map.slide(*spot, on({-10, 0, 9})).at, on(still.slide(*still.nearest(from), {-10, 0, 9}).at)) && map.slide(*spot, on(to)).on == ship);
        const auto wall = map.wall(*spot, 9);
        CHECK(wall.wall && std::abs(wall.distance - still.wall(*still.nearest(from), 9).distance) < 1e-3f);
        CHECK(map.reaches(on(from), on(to)) && !map.reaches(on(from), {0, 0, 12}));
        Dice dice{7};
        for (int i = 0; i < 50; ++i) {
            const auto any = map.random(std::ref(dice), on(from), 8);
            CHECK(any && any->on == ship && length(any->at - on(from)) < 8.1f);
        }
    }
    // A corner that was given out before it moved.
    const auto path = map.path(on(from), on(to));
    const auto before = path.corners[1].at;
    map.drive(ship, {{0, 0, 0}, {1, 0, 0, 0}});
    CHECK(!same(before, map.now(path.corners[1])) && same(map.now(path.corners[1]), path.corners[1].local) && map.fresh(path));

    // A gangway. Ways lead over it wherever the ship is, and end where they should.
    const auto gangway = map.link({.from = {0, 0, 7}, .to = {0, 0, 4}, .seconds = 2, .toOn = ship, .gap = 4});
    map.finish();
    for (const Pose& pose : {Pose{}, far}) {
        map.drive(ship, pose);
        const auto aboard = map.path({-20, 0, 15}, on({10, 0, 0}));
        CHECK(aboard && map.reaches({-20, 0, 15}, on({10, 0, 0})));
        const auto at = std::ranges::find(aboard.corners, gangway, &Corner::link);
        CHECK(at != aboard.corners.end() && !at->on && about(at->at, {0, 0, 7}) && (at + 1)->on == ship && about((at + 1)->local, {0, 0, 4}) && same((at + 1)->at, on((at + 1)->local)));
        const auto ashore = map.path(on({10, 0, 0}), {-20, 0, 15});
        CHECK(ashore && std::abs(ashore.length - aboard.length) < 1e-3f && ashore.corners.front().on == ship && !ashore.corners.back().on);
    }
    map.open(gangway, false), map.update();
    CHECK(map.path({-20, 0, 15}, on({10, 0, 0})).is == Is::ends);
    map.open(gangway, true), map.update();

    // Seconds in front of it count for the choice of a way.
    map.drive(ship, {});
    const auto quick = map.path({-20, 0, 8}, {20, 0, 8});
    const auto shuttle = map.link({.from = {-15, 0, 8}, .to = {15, 0, 8}, .seconds = 1, .wait = 3});
    map.finish();
    CHECK(quick && map.path({-20, 0, 8}, {20, 0, 8}).seconds < quick.seconds - 4);
    map.remove(shuttle);
    const auto rare = map.link({.from = {-15, 0, 8}, .to = {15, 0, 8}, .seconds = 1, .wait = 30});
    map.finish();
    CHECK(map.path({-20, 0, 8}, {20, 0, 8}).seconds == quick.seconds);
    map.remove(rare);

    // Obstacles, zones and doors go with it.
    map.drive(ship, {{0, 0, -50}, turned(quarter)});
    (void)map.block(box({1, 1, 1}), {.at = {-10, .5f, .5f}}, true, ship);
    (void)map.mark(box({2, 2, 2}), {.at = {10, 0, 0}}, 3, ship);
    const auto hatch = map.door(box({1, 2, 3.2f}), {.at = {0, 1, 3.5f}}, 0, ship), bulkhead = map.door(box({1, 2, 3.2f}), {.at = {0, 1, -3.5f}}, 0, ship);
    map.finish();
    CHECK(!map.nearest(on({-10, 0, .5f}), {.side = .3f}) && map.nearest(on({10, 0, 0}))->kind == 3 && map.path(on({-11, 0, -4}), on(to)).is == Is::ends);
    map.open(hatch, true), map.open(bulkhead, true), map.update();
    CHECK(map.path(on({-11, 0, -4}), on(to)));

    // Saved with its place. The ground of a platform comes from the game, before or after.
    const auto saved = map.save();
    for (const bool first : {true, false}) {
        Map other;
        const auto build = [&] {
            const auto again = first ? other.platform() : Platform{ship.number, other.id()};
            other.add(view(quay)), other.add(view(deck), {}, 1, again);
        };
        if (first)
            build();
        CHECK(other.restore(saved));
        if (!first)
            build();
        other.finish();
        CHECK(other.problems().empty() && groundHash(other) == groundHash(map) && (!first || other.save() == saved)); // Its ground has later numbers otherwise.
        CHECK(other.pose({ship.number, other.id()}).at == glm::vec3(0, 0, -50) && other.path({-20, 0, 15}, on({10, 0, 0})));
    }
    for (std::size_t i = 0; i < saved.size(); i += 3) {
        auto damaged = saved;
        damaged[i] ^= std::byte(4);
        CHECK(!map.restore(damaged));
    }

    // Two of one kind from one file, and what they leave behind.
    const auto baked = map.bake({}, ship);
    CHECK(map.bake({}).size() != baked.size());
    Map fleet;
    const auto one = fleet.platform({{0, 0, 0}}), two = fleet.platform({{0, 0, 60}, turned(1)});
    CHECK(fleet.load(baked, one) && fleet.load(baked, two));
    fleet.finish();
    const auto full = fleet.stats();
    CHECK(fleet.nearest({-10, 0, 3})->on == one && fleet.nearest({0, 0, 60 + 4})->on == two && full.islands == 6);
    fleet.link({.from = {11, 0, 4}, .to = {-11, 0, 4}, .fromOn = one, .toOn = two});
    fleet.finish();
    CHECK(fleet.path({-10, 0, 3}, fleet.pose(two).at + fleet.pose(two).turn * glm::vec3(10, 0, 3)));
    fleet.remove(two), fleet.finish();
    CHECK(!fleet.nearest({0, 0, 60 + 4}) && fleet.stats().polygons * 2 == full.polygons && fleet.problems().empty());
    fleet.drive(two, {});
    CHECK(fleet.problems().size() == 1 && fleet.problems()[0].contains("platform"));
    const auto three = fleet.platform({{0, 0, 60}});
    CHECK(three.number == 3 && !fleet.nearest({0, 0, 60 + 4}) && fleet.load(baked, three) && fleet.nearest({0, 0, 60 + 4})->on == three && !fleet.load(baked, two));
    for (int i = 0; i < 30; ++i) { // Nothing is left over.
        const auto next = fleet.platform({{0, 0, 200}});
        CHECK(fleet.load(baked, next));
        fleet.update(), fleet.remove(next), fleet.update();
    }
    const auto& w = Access::of(fleet);
    CHECK(w.spaces.size() == 4 && fleet.stats().polygons == full.polygons && w.sources.size() == Access::of(fleet).places.size());

    CHECK(refusal([&] { (void)map.platform({{0, 0, 0}, {2, 0, 0, 0}}); }).contains("unit quaternion") && refusal([&] { map.drive(ship, {{never, 0, 0}}); }).contains("finite position"));
    CHECK(refusal([&] { (void)map.link({.from = {0, 0, 7}, .to = {0, 0, 4}, .toOn = ship, .gap = -1}); }).contains("gap"));
}
void limits() { // Only the storage of a tile and its cost limit the sizes. A search that ends early is reported.
    test::Level plain;
    floor(plain, -5000, -5000, 5000, 5000);
    Map giant({.body = {.radius = 150, .height = 1500, .step = 160}, .cell = 50, .threads = 0});
    giant.add(view(plain)), giant.finish();
    const auto far = giant.path({-4000, 0, 0}, {4000, 0, 0}, {}, {.side = 100, .up = 60, .down = 60});
    CHECK(far && far.length > 7800 && far.length < 8200);
    CHECK(Map({.body = {.radius = 15, .height = 60, .step = 20, .jumpAcross = 150}, .cell = 5, .threads = 0}).settings().body.jumpAcross == 150);
    CHECK(refusal([] { Map({.body = {.radius = never}}); }).contains("Body::radius is inf m. It must be more than 0 and finite"));
    CHECK(refusal([] { Map({.body = {.height = -2}}); }).contains("Body::height is -2 m"));
    CHECK(refusal([] { Map({.cell = -1}); }).contains("Settings::cell is -1 m") && refusal([] { Map({.rise = never}); }).contains("Settings::rise is inf m"));
    CHECK(refusal([] { Map({.body = {.height = 1e30f}}); }).contains("1000 voxels"));
#ifndef __EMSCRIPTEN__
    CHECK(Access::of(Map({.threads = 65})).crew.size() == 65);
#endif
    test::Level level;
    floor(level, 0, 0, 20, 20), test::box(level, {}, {9, 0, 0}, {10, 3, 15});
    Map map({.threads = 0});
    map.add(view(level)), map.finish();
    Access::of(map).mostNodes = 1;
    CHECK(map.path({3, 0, 3}, {17, 0, 3}).is == Is::none && map.problems().empty());
    map.update();
    CHECK(map.problems().size() == 1 && map.problems()[0].contains("limit of 1 nodes"));
    Access::of(map).mostNodes = 0;
    CHECK(map.path({3, 0, 3}, {17, 0, 3}));
}
void farAway() { // With tiles of 0.16 m the keys of a body end before 1,000 km. What lies beyond is refused, and leaves nothing behind.
    const Settings settings{.body = {.radius = .05f, .height = .3f, .step = .08f}, .others = {{.radius = .06f, .height = .3f, .step = .08f}}, .cell = .01f, .tile = 16, .threads = 0};
    Map map(settings);
    const auto& w = Access::of(map);
    const auto shape = box({.5f, .5f, .5f});
    for (const glm::vec3 at : {glm::vec3(0, 0, 400000), {0, 0, -400000}, {400000, 0, 0}, {-400000, 0, 0}}) {
        const auto refused = [&](auto&& call) {
            const auto said = refusal(call);
            return said.contains(" is up to 40000") && said.contains(" m from the origin in x or z. The maximum is 335541 m");
        };
        CHECK(refused([&] { map.block(shape, {.at = at}); }) && refused([&] { map.mark(shape, {.at = at}, 1); }) && refused([&] { map.door(shape, {.at = at}); }));
        const std::vector<glm::vec3> points{{0, 0, 0}, {0, 0, 1}, {1, 0, 0}};
        CHECK(refused([&] { map.add({.points = points, .indices = {}}, {.at = at}); }));
    }
    CHECK(w.sources.empty() && w.marks.empty() && w.grounds.empty() && w.doors == 0 && map.problems().empty());
    // A save of a map with larger tiles can reach further.
    Map wide({.threads = 0});
    const auto kept = map.block(shape, {.at = {335500, 0, -335500}});
    wide.block(shape, {.at = {400000, 0, 0}});
    const auto before = map.save();
    CHECK(kept && !map.restore(wide.save()) && map.save() == before && map.problems().size() == 1 && map.problems()[0].contains("The maximum is 335541 m"));
    CHECK(wide.restore(before) && wide.restore(wide.save()));
    CHECK(w.sources.size() >= 2);
    for (const auto& [key, source] : w.sources) // All of them belong to the world and to the two bodies.
        CHECK(detail::spaceOf(key.second) == 0 && detail::bodyOf(key.first) < 2 && detail::inside(key.second) > 2090000 && detail::inside(key.first) < -2090000);
}
struct Part {
    std::string_view name;
    void (*run)();
};
constexpr Part list[]{{"slopes", slopesAndSteps}, {"wrong-use", wrongUse}, {"ways", ways}, {"both-ways", bothWays}, {"hairlines", hairlines}, {"seams", seams}, {"prices", prices}, {"doors", doorsAndLinks}, {"together", hangsTogether}, {"together-sizes", hangTogether}, {"together-jumping", hangsJumping}, {"jumps", jumps}, {"jumps-everywhere", jumpsEverywhere}, {"jumps-far", jumpsFar}, {"sizes", sizes}, {"convex", convex}, {"openings", openings}, {"crouching", crouching}, {"long-ways", longWays}, {"changes", changes}, {"files", files}, {"saves", saves}, {"parts", parts}, {"parts-jumping", partsJumping}, {"platforms", platforms}, {"crowded", crowded}, {"limits", limits}, {"far-away", farAway}};
} // namespace

int main(int count, char** names) { // All parts, or those that are named.
    int done = 0;
    for (const auto& part : list)
        if (count < 2 || std::any_of(names + 1, names + count, [&](const char* name) { return part.name == name; }))
            part.run(), std::printf("%.*s\n", int(part.name.size()), part.name.data()), ++done;
    CHECK(done > 0);
    std::puts("navigation tests passed");
}
