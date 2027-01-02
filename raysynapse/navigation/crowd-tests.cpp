// Crowds in difficult places: doors, corners, corridors, crossings, and goals that all of them share.
#include "crowd.hpp"
#include "map.hpp"
#include "test-scenes.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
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
float flat(glm::vec3 v) { return std::sqrt(v.x * v.x + v.z * v.z); }
struct Dice { // The same on every platform.
    std::uint32_t state = 1;
    float operator()() {
        state = state * 1664525 + 1013904223;
        return float(state >> 8) / 16777216.f;
    }
};
struct Actor {
    glm::vec3 at, goal;
};
struct Scene {
    test::Level level;
    std::vector<Actor> actors;
    void floor(float x0, float z0, float x1, float z1, float y = 0) { test::box(level, {}, {x0, y - .5f, z0}, {x1, y, z1}); }
    void wall(float x0, float z0, float x1, float z1) { test::box(level, {}, {x0, 0, z0}, {x1, 3, z1}); }
    void grid(int across, int down, glm::vec3 centre, float gap, glm::vec3 shift) {
        for (int i = 0; i < across * down; ++i) {
            const auto at = centre + glm::vec3(float(i % across) - float(across - 1) / 2, 0, float(i / across) - float(down - 1) / 2) * gap;
            actors.push_back({at, at + shift});
        }
    }
    void load(Map& map) const {
        map.add({.points = level.points, .indices = level.indices});
        map.finish();
    }
};
struct Result {
    float last = 0, overlap = 0, still = 0; // Seconds, parts of a radius, and seconds.
    std::uint64_t sum = 14695981039346656037u;
};
// Walks until all are there. Nobody leaves the ground, walks through another one for long, or stands still in between.
Result walk(const Scene& scene, const char* name, float most, float overlap, float stand, float beside, std::uint64_t sum) {
    Map map({.threads = 0});
    scene.load(map);
    Crowd crowd(map);
    std::vector<Member> all;
    for (const auto& one : scene.actors)
        all.push_back(crowd.add({.at = one.at}));
    for (std::size_t i = 0; i < all.size(); ++i)
        crowd.go(all[i], scene.actors[i].goal);
    Result out;
    std::vector<float> stood(all.size());
    for (int step = 1; float(step) * tick < most + 1; ++step) {
        map.update(), crowd.update(tick);
        const auto agents = crowd.agents();
        bool moving = false;
        for (std::size_t i = 0; i < agents.size(); ++i) {
            const auto& a = agents[i];
            const auto ground = map.nearest(a.at, {.side = .05f, .up = .3f, .down = .3f});
            CHECK(ground);
            const bool under = a.doing != Doing::arrived;
            moving = moving || under;
            stood[i] = under && flat(a.velocity) < .1f ? stood[i] + tick : 0;
            out.still = std::max(out.still, stood[i]);
            CHECK(a.doing != Doing::stopped && a.why == Why::nothing);
            for (std::size_t j = i + 1; j < agents.size(); ++j)
                out.overlap = std::max(out.overlap, (.6f - flat(agents[j].at - a.at)) / .3f);
            std::uint32_t bits[2];
            std::memcpy(bits, &a.at.x, 4), std::memcpy(bits + 1, &a.at.z, 4);
            for (const auto part : bits)
                out.sum = (out.sum ^ part) * 1099511628211u;
        }
        if (!moving)
            break;
        out.last = float(step) * tick;
    }
    std::printf("  %-10s %3zu there after %4.1f s, overlap %2.0f%%, longest stand %.1f s, %016llx\n", name, all.size(), double(out.last), double(out.overlap) * 100, double(out.still), static_cast<unsigned long long>(out.sum));
    CHECK(out.last < most && out.overlap < overlap && out.still < stand);
    CHECK(out.sum == sum); // The same steps on every platform. A change to how crowds move changes it.
    // Those who were pushed away walk back, and then all of them rest.
    int still = 0, step = 0;
    for (; still < 60 && step < 60 * 30; ++step) {
        map.update(), crowd.update(tick);
        still = std::ranges::all_of(crowd.agents(), [](const Agent& a) { return a.doing == Doing::arrived && flat(a.velocity) < .05f; }) ? still + 1 : 0;
    }
    float away = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        away = std::max(away, flat(crowd.state(all[i]).at - scene.actors[i].goal));
    std::printf("             at rest %.1f s later, at most %.2f m beside the goal\n", double(float(step) * tick), double(away));
    CHECK(still == 60 && away < beside);
    return out;
}

void door() {
    Scene s;
    s.floor(-14, -8, 14, 8), s.wall(-.15f, -8, .15f, -.6f), s.wall(-.15f, .6f, .15f, 8);
    s.grid(5, 2, {-6, 0, 0}, 1.1f, {12, 0, 0}), s.grid(5, 2, {6, 0, 0}, 1.1f, {-12, 0, 0});
    const auto first = walk(s, "door", 40, .2f, 4, .8f, 0x3c298a93c0476965);
    CHECK(walk(s, "again", 40, .2f, 4, .8f, 0x3c298a93c0476965).sum == first.sum);
}
void corner() {
    Scene s;
    s.floor(-16, -16, 4, 4), s.wall(-16, -16, 0, 0);
    for (int i = 0; i < 28; ++i)
        s.actors.push_back({{-15 + float(i / 4) * .9f, 0, .6f + float(i % 4) * .85f}, {.6f + float(i % 4) * .85f, 0, -15 + float(6 - i / 4) * .9f}});
    walk(s, "corner", 30, .2f, 4, 2, 0xfd14224ab42833fe);
}
void corridor() {
    Scene s;
    s.floor(-20, -2, 20, 2);
    for (int i = 0; i < 40; ++i) {
        const float side = i % 2 ? 1.f : -1.f, far = float(i / 8) * .9f, z = float(i / 2 % 4) * .9f - 1.35f;
        s.actors.push_back({{side * (8 + far), 0, z}, {-side * (8 + float(4 - i / 8) * .9f), 0, z}});
    }
    walk(s, "corridor", 60, .25f, 6, 2.5f, 0x051bef5864cf2a24);
}
void crossing() {
    Scene s;
    s.floor(-18, -18, 18, 18), s.grid(7, 7, {-10, 0, 0}, 1, {20, 0, 0}), s.grid(7, 7, {0, 0, -10}, 1, {0, 0, 20});
    walk(s, "crossing", 40, .2f, 4, 2, 0x914ba16ffe9094d6);
}
void circle() {
    Scene s;
    s.floor(-12, -12, 12, 12);
    for (int i = 0; i < 50; ++i) {
        const float a = 6.2831853f * float(i) / 50;
        const glm::vec3 at(test::cosine(a) * 7.5f, 0, test::sine(a) * 7.5f);
        s.actors.push_back({at, -at});
    }
    walk(s, "circle", 30, .2f, 4, .5f, 0xbd0f15acc7e1a613);
}
void oneGoal() { // As near as there is room, and then at rest.
    Scene s;
    s.floor(-14, -14, 14, 14), s.grid(6, 6, {0, 0, 0}, 3, {0, 0, 0});
    Map map({.threads = 0});
    s.load(map);
    Crowd crowd(map);
    for (const auto& one : s.actors)
        crowd.go(crowd.add({.at = one.at}), {0, 0, 0});
    for (int i = 0; i < 30 * 30; ++i)
        map.update(), crowd.update(tick);
    for (const auto& a : crowd.agents())
        CHECK(a.doing == Doing::arrived && flat(a.at) < 4.5f && flat(a.velocity) < .05f);
    // Together: each has its own place around the goal, and they arrive at the same time.
    std::vector<Member> all;
    for (const auto& a : crowd.agents())
        all.push_back(a.member);
    crowd.go(all, {8, 0, 8});
    for (int i = 0; i < 30 * 30; ++i)
        map.update(), crowd.update(tick);
    for (const auto& a : crowd.agents())
        CHECK(a.doing == Doing::arrived && flat(a.at - glm::vec3(8, 0, 8)) < 5);
}
void changingWorld() {
    Scene s;
    s.floor(-10, -6, 10, 6), s.wall(-.2f, -6, .2f, -4), s.wall(-.2f, -2, .2f, 2), s.wall(-.2f, 4, .2f, 6);
    Map map({.threads = 0});
    s.load(map);
    const auto near = map.door(box({.4f, 2, 2.2f}), {.at = {0, 1, -3}}), far = map.door(box({.4f, 2, 2.2f}), {.at = {0, 1, 3}});
    map.open(near, true), map.open(far, true), map.finish();
    Crowd crowd(map);
    const auto one = crowd.add({.at = {-6, 0, -3}});
    const auto run = [&](float seconds) {
        for (float t = 0; t < seconds; t += tick)
            map.update(), crowd.update(tick);
    };
    crowd.go(one, {6, 0, -3}), run(1);
    map.open(near, false); // Right in front of it. It takes the other one.
    run(6);
    CHECK(crowd.state(one).doing == Doing::arrived && flat(crowd.state(one).at - glm::vec3(6, 0, -3)) < .2f);
    map.open(far, false), crowd.go(one, {-6, 0, 0}), run(6);
    CHECK(crowd.state(one).doing == Doing::stopped && crowd.state(one).why == Why::unreachable && crowd.state(one).at.x > 0);
    map.open(far, true), crowd.go(one, {-6, 0, 0}), run(1);
    const auto crate = map.block(box({1.5f, 2, 12}), {.at = {-3, 1, 0}}); // The whole width, while it walks.
    run(6);
    CHECK(crowd.state(one).doing == Doing::stopped && crowd.state(one).at.x > -2.5f);
    map.remove(crate), run(1), crowd.go(one, {-6, 0, 0}), run(6);
    CHECK(crowd.state(one).doing == Doing::arrived);
    crowd.go(one, {90, 0, 0}), run(8); // Beyond the edge of the world.
    CHECK(crowd.state(one).doing == Doing::stopped && crowd.state(one).why == Why::unreachable && crowd.state(one).at.x > 9);
    // Handles of somebody who left do nothing.
    crowd.remove(one), crowd.go(one, {0, 0, 0}), crowd.stop(one), run(.1f);
    CHECK(crowd.agents().empty() && crowd.state(one).tag == 0);
}
void ladders() {
    Scene s;
    s.floor(0, 0, 10, 6), s.floor(0, 10, 10, 16, 4);
    Map map({.threads = 0});
    s.load(map);
    const auto ladder = map.link({.from = {5, 0, 5}, .to = {5, 4, 11}, .seconds = 1.5f, .kind = 4});
    map.update();
    Crowd crowd(map);
    std::vector<Member> up, down;
    for (int i = 0; i < 4; ++i)
        up.push_back(crowd.add({.at = {2 + float(i) * 2, 0, 2}, .tag = std::uint64_t(i)})), down.push_back(crowd.add({.at = {2 + float(i) * 2, 4, 14}}));
    for (int i = 0; i < 4; ++i)
        crowd.go(up[std::size_t(i)], {2 + float(i) * 2, 4, 13}), crowd.go(down[std::size_t(i)], {2 + float(i) * 2, 0, 3});
    int begun = 0;
    for (int i = 0; i < 40 * 30; ++i) {
        map.update(), crowd.update(tick);
        for (const auto& one : crowd.crossings()) {
            CHECK(one.link == ladder && one.kind == 4 && std::abs(one.seconds - 1.5f) < 1e-4f);
            ++begun;
        }
        CHECK(std::ranges::count(crowd.agents(), Doing::crossing, &Agent::doing) <= 1); // It has room for one.
    }
    CHECK(begun == 8);
    for (const auto& a : crowd.agents())
        CHECK(a.doing == Doing::arrived);
    // The game plays the climb itself.
    const auto slow = crowd.add({.at = {5, 0, 3}, .crosses = false});
    crowd.go(slow, {5, 4, 14});
    for (int i = 0; i < 5 * 30; ++i)
        map.update(), crowd.update(tick);
    CHECK(crowd.state(slow).doing == Doing::crossing);
    crowd.finish(slow);
    for (int i = 0; i < 5 * 30; ++i)
        map.update(), crowd.update(tick);
    CHECK(crowd.state(slow).at.y > 3.9f && crowd.state(slow).doing != Doing::crossing);
}
void jumping() { // Down from a ledge, over a gap and onto a crate: beside each other, on their curve, and never into anybody who stands there.
    Scene s;
    s.floor(-10, -10, 40, 40);
    test::box(s.level, {}, {0, 0, 0}, {8, 3, 8}), test::box(s.level, {}, {9.5f, 0, 0}, {16, 3, 8}), test::box(s.level, {}, {4, 0, 14}, {7, 1, 17});
    const Settings settings{.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1.2f}, .threads = 0};
    const auto run = [&](Map& map, Crowd& crowd, float most, const char* name) { // Until all are there. Gives the number of jumps.
        int jumps = 0, step = 0;
        float touch = 0, last = 0, off = 0;
        std::vector<Crossing> flying;
        for (; float(step) * tick < most; ++step) {
            map.update(), crowd.update(tick);
            for (const auto& one : crowd.crossings()) {
                CHECK(one.jumps && !one.link && one.seconds > .1f && one.seconds < 1.6f);
                CHECK(flat(one.along(0) - one.from) < 1e-4f && flat(one.along(1) - one.to) < 1e-4f && std::abs(one.along(1).y - one.to.y) < 1e-3f && one.along(.3f).y > std::min(one.from.y, one.to.y));
                flying.push_back(one), ++jumps, last = float(step) * tick;
            }
            for (const auto& one : flying) { // Their height, from the highest place of the curve and the usual gravity.
                const auto a = crowd.state(one.member);
                const float along = flat(a.at - one.from) / flat(one.to - one.from), peak = std::max(one.from.y, one.to.y) + one.top;
                const float until = std::sqrt((peak - one.from.y) * 2 / 9.81f), t = along * one.seconds - until;
                if (a.doing == Doing::crossing && along > .3f && along < 1 && flat(a.at - one.from) + flat(a.at - one.to) < flat(one.to - one.from) + .001f)
                    off = std::max(off, std::abs(peak - t * t * 9.81f / 2 - a.at.y));
            }
            bool there = true;
            const auto agents = crowd.agents();
            for (std::size_t i = 0; i < agents.size(); ++i) {
                const auto& a = agents[i];
                there = there && (a.doing == Doing::arrived || a.doing == Doing::standing);
                CHECK(a.doing != Doing::stopped);
                if (a.doing != Doing::crossing)
                    CHECK(map.nearest(a.at, {.side = .05f, .up = .1f, .down = .1f}));
                for (std::size_t j = i + 1; j < agents.size(); ++j)
                    if (std::abs(agents[j].at.y - a.at.y) < 1.7f)
                        touch = std::max(touch, .6f - flat(agents[j].at - a.at));
            }
            if (there)
                break;
        }
        std::printf("  %s: %zu there after %.1f s, the last jump after %.1f s, at most %.2f m into each other and %.3f m off the curve\n", name, crowd.agents().size(), double(float(step) * tick), double(last), double(touch), double(off));
        CHECK(float(step) * tick < most && touch < .2f && off < .01f);
        return jumps;
    };
    const auto many = [&](Crowd& crowd, glm::vec3 from, glm::vec3 to, int count) {
        for (int i = 0; i < count; ++i)
            crowd.go(crowd.add({.at = from + glm::vec3(float(i % 8) * .8f - 2.8f, 0, float(i / 8) * .8f - 1.6f)}), to + glm::vec3(float(i % 8) * .7f - 2.4f, 0, float(i / 8) * .7f - 1.4f));
    };
    Map map(settings);
    s.load(map);
    {
        Crowd crowd(map);
        many(crowd, {4, 3, 4}, {4, 0, 25}, 40);
        CHECK(run(map, crowd, 30, "down") == 40);
    }
    {
        Crowd crowd(map);
        many(crowd, {4, 3, 4}, {12.8f, 3, 4}, 40);
        CHECK(run(map, crowd, 30, "across") == 40);
    }
    {
        Crowd crowd(map);
        for (int i = 0; i < 4; ++i)
            crowd.go(crowd.add({.at = {4 + float(i), 0, 10}}), {4.9f + float(i % 2) * 1.1f, 1, 14.9f + float(i / 2) * 1.1f});
        CHECK(run(map, crowd, 20, "onto a crate") == 4);
    }
    // One takes off from the place, stays on the curve and lands on the ground. Copies of it in the air go on alike.
    Crowd crowd(map);
    const auto hero = crowd.add({.at = {4, 3, 4}});
    crowd.go(hero, {4, 0, 25});
    Crossing jump;
    for (int i = 0; i < 300 && !jump.jumps; ++i) {
        map.update(), crowd.update(tick);
        for (const auto& one : crowd.crossings())
            jump = one;
    }
    CHECK(jump.jumps && flat(crowd.state(hero).at - jump.from) < .1f);
    float seconds = 0;
    Map other(settings);
    s.load(other);
    Crowd copy(other);
    for (; crowd.state(hero).doing == Doing::crossing; seconds += tick) {
        CHECK(seconds < 2);
        crowd.update(tick);
        if (const auto now = crowd.state(hero); now.doing == Doing::crossing)
            CHECK(flat(now.at - jump.along((seconds + tick) / jump.seconds)) < .05f && std::abs(now.at.y - jump.along((seconds + tick) / jump.seconds).y) < .05f);
        if (seconds == 0) {
            const auto bytes = crowd.save();
            CHECK(copy.restore(bytes) && copy.save() == bytes);
        } else {
            copy.update(tick);
            CHECK(copy.state({hero.number, copy.id()}).at == crowd.state(hero).at);
        }
    }
    CHECK(std::abs(seconds - jump.seconds) < .05f + tick && std::abs(crowd.state(hero).at.y) < .05f);
    for (int i = 0; i < 300; ++i)
        map.update(), other.update(), crowd.update(tick), copy.update(tick);
    CHECK(crowd.state(hero).doing == Doing::arrived && copy.state({hero.number, copy.id()}).doing == Doing::arrived);
    // Somebody stands where all want to land, and something is put there just before.
    Crowd full(map);
    const auto stands = full.add({.at = {4, 0, 9.2f}, .weight = 100}), jumps = full.add({.at = {4, 3, 6}});
    full.go(jumps, {4, 0, 25});
    const auto block = map.block(box({8, 1.5f, 3}), {.at = {4, .75f, 9.8f}}); // Not in the ground yet.
    for (int i = 0; i < 20; ++i) {
        full.update(tick);
        CHECK(full.crossings().empty());
    }
    map.remove(block), map.finish();
    CHECK(run(map, full, 25, "beside one who stands") == 1 && flat(full.state(stands).at - glm::vec3(4, 0, 9.2f)) < 1);
    // The game plays the jump itself. And one who may not jump stays.
    Crowd own(map);
    const auto plays = own.add({.at = {4, 3, 6}, .crosses = false}), afraid = own.add({.at = {2, 3, 2}, .who = {.jumping = never}});
    own.go(plays, {4, 0, 25}), own.go(afraid, {4, 0, 25});
    for (int i = 0; i < 90; ++i)
        map.update(), own.update(tick);
    CHECK(own.state(plays).doing == Doing::crossing && own.state(plays).at.y > 2.9f && own.state(afraid).at.y > 2.9f && own.state(afraid).why == Why::unreachable);
    own.finish(plays), own.update(tick);
    CHECK(std::abs(own.state(plays).at.y) < .05f && own.state(plays).doing == Doing::going);
}
void jumpingChanges() { // The world and the orders change while people jump.
    const Body jumper{.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1};
    const auto until = [](Map& map, Crowd& crowd, Member one, Doing doing, float most) { // Seconds until it does that.
        int i = 0;
        for (; float(i) * tick < most && crowd.state(one).doing != doing; ++i)
            map.update(), crowd.update(tick);
        return float(i) * tick;
    };
    { // A piece of a wall falls, and there is rubble in the same step.
        Map map({.body = jumper, .threads = 0});
        Scene s, middle;
        s.floor(-15, -15, 15, 15), s.wall(-15, -.2f, -4, .2f), s.wall(4, -.2f, 15, .2f), s.load(map);
        middle.wall(-4, -.2f, 4, .2f);
        const auto piece = map.add({.points = middle.level.points, .indices = middle.level.indices});
        map.finish(), map.remove(piece);
        map.block(box({8, .6f, .3f}), {.at = {0, .3f, 0}});
        Crowd crowd(map);
        const auto one = crowd.add({.at = {0, 0, -5}});
        crowd.go(one, {0, 0, 5});
        CHECK(until(map, crowd, one, Doing::arrived, 20) < 20);
    }
    { // Mounds and hollows on both sides of an edge. A way that was just made holds, and everybody jumps.
        Dice dice{19};
        std::vector<std::array<float, 4>> mounds;
        for (int i = 0; i < 40; ++i) {
            const float high = dice() * 1.2f - .6f, x = dice() * 24 - 12, z = dice() * 14 - 6;
            mounds.push_back({x, z, std::max(.8f + dice() * 1.7f, std::abs(high) * 2.2f), high});
        }
        const auto at = [&](float x, float z, float y) {
            for (const auto& [mx, mz, wide, high] : mounds)
                if (const float away = flat({x - mx, 0, z - mz}) / wide; away < 1)
                    y += high * (1 - away * away) * (1 - away * away);
            return glm::vec3(x, y, z);
        };
        std::vector<glm::vec3> points;
        for (float x = -10; x < 10; x += .25f)
            for (float z = -8; z < 8; z += .25f) {
                const float y = z < 0 ? 3.f : 0.f;
                for (const auto p : {at(x, z, y), at(x, z + .25f, y), at(x + .25f, z + .25f, y), at(x, z, y), at(x + .25f, z + .25f, y), at(x + .25f, z, y)})
                    points.push_back(p);
            }
        Map map({.body = {.step = .3f, .jumpDown = 5}, .threads = 0});
        map.add({.points = points, .indices = {}}), map.finish();
        int jumps = 0;
        for (float x = -9; x < 9; x += .5f) {
            const auto path = map.path({x, 3, -5}, {x, 0, 5});
            CHECK(map.fresh(path));
            if (!path)
                continue;
            Crowd crowd(map);
            const auto one = crowd.add({.at = {x, 3, -5}});
            crowd.go(one, {x, 0, 5}), ++jumps;
            CHECK(until(map, crowd, one, Doing::arrived, 20) < 20);
        }
        CHECK(jumps > 25);
    }
    { // A new goal just before the edge, while the map has a lot to do. It is not sent back up.
        Map map({.body = {.jumpDown = 4}, .searched = 40, .threads = 0});
        Scene s;
        s.floor(-10, -20, 10, 0, 3), s.floor(-10, 0, 10, 20), test::ramp(s.level, {{10, 0, 10}, 3.14159265f}, 3, 10, 3);
        s.floor(-20, 40, 20, 80); // Far away: a long way for the others.
        for (int i = 0; i < 19; ++i) {
            const float side = i % 2 ? 1.f : -1.f, z = 41.5f + float(i) * 2;
            s.wall(-19 + side, z, 19 + side, z + .4f);
        }
        s.load(map);
        Crowd crowd(map);
        const auto one = crowd.add({.at = {-6, 3, -4}});
        std::vector<Member> others;
        for (int i = 0; i < 30; ++i)
            others.push_back(crowd.add({.at = {-14.5f + float(i), 0, 40.7f}}));
        crowd.go(one, {-6, 0, 15});
        for (int i = 0; i < 300 && crowd.state(one).at.z < -.6f; ++i)
            map.update(), crowd.update(tick);
        for (const auto other : others)
            crowd.go(other, {0, 0, 79});
        crowd.go(one, {-3, 0, 17});
        int jumps = 0, late = 0;
        for (int i = 0; i < 30 * 60 && crowd.state(one).doing != Doing::arrived; ++i) {
            map.update(), crowd.update(tick);
            jumps += int(std::ranges::count(crowd.crossings(), one, &Crossing::member)), late += crowd.state(one).doing == Doing::crossing;
            CHECK(jumps < 2 && (!jumps || crowd.state(one).doing == Doing::crossing || crowd.state(one).at.y < .5f));
        }
        CHECK(jumps == 1 && late > 3 && crowd.state(one).doing == Doing::arrived);
    }
    for (const float across : {2.f, 5.f}) // A wall in a gap stops everybody at once, whether it is a block or new ground.
        for (const bool block : {true, false}) {
            Map map({.body = {.jumpAcross = across, .jumpDown = 4, .jumpUp = 1}, .threads = 0});
            Scene s, wall;
            s.floor(-12, -12, 12, -.75f), s.floor(-12, .75f, 12, 12), s.load(map);
            test::box(wall.level, {}, {-12, -3, -.05f}, {12, 3, .05f});
            Crowd crowd(map);
            for (int i = 0; i < 40; ++i) {
                const glm::vec3 at(-9 + float(i % 10) * 2, 0, -3 - float(i / 10));
                crowd.go(crowd.add({.at = at}), at * glm::vec3(1, 0, -1));
            }
            int before = 0;
            for (bool shut = false; int i : {0, 1}) { // Until the first ones jump, and eight seconds after that.
                for (int k = 0; k < 30 * 8 && (i || !before); ++k) {
                    map.update(), crowd.update(tick);
                    CHECK(!shut || crowd.crossings().empty());
                    before += int(crowd.crossings().size());
                }
                if (i == 0 && block)
                    map.block(box({24, 6, .1f}), {});
                else if (i == 0)
                    map.add({.points = wall.level.points, .indices = wall.level.indices});
                shut = true;
            }
            CHECK(before > 0 && before < 40);
        }
    { // Two blocks per second at random places. Their ground is there soon, however far the bodies jump.
        const Body far{.jumpAcross = 4, .jumpDown = 4};
        Map map({.body = far, .others = {{.radius = .4f, .height = 2, .jumpAcross = 4, .jumpDown = 4}}, .threads = 0});
        Scene s;
        s.floor(-40, -40, 40, 40), s.load(map);
        Dice dice{7};
        std::vector<std::pair<glm::vec3, int>> open;
        std::vector<Obstacle> all;
        int most = 0, after = 0;
        for (int i = 0; i < 30 * 30 || map.stats().waiting; ++i) {
            if (i % 15 == 0 && i < 30 * 30) {
                const float x = dice() * 70 - 35, z = dice() * 70 - 35;
                all.push_back(map.block(box({1.6f, 2, 1.6f}), {.at = {x, 0, z}})), open.push_back({{x, 0, z}, i});
            }
            map.update(), after += i >= 30 * 30;
            CHECK(after < 30 * 30);
            std::erase_if(open, [&](const auto& one) { return !map.nearest(one.first, {.side = .1f, .up = .5f, .down = .5f}) && (most = std::max(most, i - one.second), true); });
        }
        std::printf("  a block is ground after at most %d steps, and all jumps are right %d steps after the last one\n", most, after);
        CHECK(open.empty() && most < 90);
    }
    { // A saved jump with a time that cannot be.
        Map map({.body = jumper, .threads = 0});
        Scene s;
        s.floor(-12, -12, 12, -.75f), s.floor(-12, .75f, 12, 12), s.load(map);
        Crowd crowd(map), other(map);
        const auto one = crowd.add({.at = {0, 0, -3}});
        crowd.go(one, {0, 0, 5});
        CHECK(until(map, crowd, one, Doing::crossing, 10) < 10);
        float in = 0;
        for (int i = 0; i < 4; ++i)
            map.update(), crowd.update(tick), in += tick;
        const auto good = crowd.save();
        CHECK(other.restore(good));
        int changed = 0;
        for (std::size_t i = 0; i + 12 <= good.size(); ++i)
            if (std::memcmp(good.data() + i, &in, 4) == 0)
                for (const float wild : {-1e30f, -1.f, 1e30f, std::nanf("")}) {
                    auto bytes = good;
                    std::memcpy(bytes.data() + i, &wild, 4), ++changed;
                    const auto sum = detail::hash(std::span(bytes).first(bytes.size() - 8));
                    std::memcpy(bytes.data() + bytes.size() - 8, &sum, 8);
                    CHECK(!other.restore(bytes));
                }
        CHECK(changed > 0);
    }
}
void orders() { // Calls at difficult moments: on a link, beside one, or right after the ground has changed.
    Scene s;
    s.floor(0, 0, 10, 10), s.floor(13, 0, 40, 10);
    struct World {
        Map map{Settings{.threads = 0}};
        Link link, far;
        Crowd crowd{map};
        void run(float seconds) {
            for (int i = 0; float(i) * tick < seconds; ++i)
                map.update(), crowd.update(tick);
        }
        void until(Member member, Doing doing) {
            for (int i = 0; crowd.state(member).doing != doing; ++i) {
                CHECK(i < 600);
                run(tick);
            }
        }
        std::ptrdiff_t on() const { return std::ranges::count(crowd.agents(), Doing::crossing, &Agent::doing); }
        explicit World(const Scene& scene, float seconds = 2, unsigned room = 1) {
            scene.load(map);
            link = map.link({.from = {9, 0, 5}, .to = {14, 0, 5}, .seconds = seconds, .room = room});
            far = map.link({.from = {5, 0, 9}, .to = {18, 0, 9}, .seconds = 1, .kind = 1});
            map.open(far, false), map.update();
        }
    };
    const glm::vec3 west(4, 0, 5), east(30, 0, 5);
    { // Who is followed leaves the game while the other one is on a link. That is free again afterwards.
        World w(s);
        const auto leader = w.crowd.add({.at = east}), dog = w.crowd.add({.at = west});
        w.crowd.follow(dog, leader), w.until(dog, Doing::crossing), w.run(.3f);
        w.crowd.remove(leader), w.run(3);
        CHECK(w.crowd.state(dog).at.x > 13.5f && w.crowd.state(dog).doing == Doing::arrived);
        w.crowd.go(dog, east), w.run(8), w.crowd.go(dog, west), w.run(16);
        CHECK(w.crowd.state(dog).doing == Doing::arrived && w.crowd.state(dog).at.x < 5);
    }
    { // A load, a changed ground and a stop on a link.
        World w(s);
        const auto one = w.crowd.add({.at = west});
        w.crowd.go(one, {14.3f, 0, 5}), w.until(one, Doing::crossing), w.run(.3f);
        CHECK(w.crowd.restore(w.crowd.save()));
        w.run(3);
        CHECK(w.crowd.state(one).doing == Doing::arrived);
        w.crowd.go(one, west), w.until(one, Doing::crossing);
        const auto crate = w.map.block(box({3, 2, 3}), {.at = {30, 1, 5}});
        w.run(.3f), w.crowd.stop(one), w.run(4);
        CHECK(std::abs(w.crowd.state(one).at.x - 9) < .3f && w.crowd.state(one).doing == Doing::arrived);
        w.map.remove(crate), w.map.finish();
        w.crowd.go(one, west), w.run(4); // Before the crowd has seen the new ground.
        CHECK(w.crowd.state(one).doing == Doing::arrived);
        (void)w.map.block(box({22, 2, 22}), {.at = {5, 1, 5}}), w.map.finish();
        w.crowd.go(one, {5, 0, 6}), w.run(1);
        CHECK(w.crowd.state(one).doing == Doing::stopped && w.crowd.state(one).why == Why::noGround);
    }
    { // Another goal just before a link. No place in its queue is kept.
        World w(s);
        const auto one = w.crowd.add({.at = west});
        w.crowd.go(one, east);
        while (w.crowd.state(one).at.x < 7.6f)
            w.run(tick);
        w.crowd.go(one, {2, 0, 8}), w.run(5);
        w.map.open(w.far, true), w.map.open(w.link, false), w.crowd.go(one, east), w.run(16);
        CHECK(w.crowd.state(one).at.x > 29);
        w.map.open(w.far, false), w.map.open(w.link, true), w.crowd.go(one, west), w.run(16);
        CHECK(w.crowd.state(one).doing == Doing::arrived && w.crowd.state(one).at.x < 5);
    }
    { // Somebody heavy stands right in front of the link.
        World w(s);
        const auto rock = w.crowd.add({.at = {9, 0, 5}, .weight = 1000}), one = w.crowd.add({.at = west});
        w.crowd.go(one, east), w.run(20);
        CHECK(w.crowd.state(one).at.x > 28 && w.crowd.state(rock).at.x < 9.5f);
    }
    for (const unsigned room : {1u, 3u}) // New goals all the time, and never more on a link than it has room for.
        for (const int every : {1, 7}) {
            World w(s, 3, room);
            std::vector<Member> all;
            for (int i = 0; i < 6; ++i)
                all.push_back(w.crowd.add({.at = {2 + float(i % 3), 0, 4 + float(i / 3) * 2}}));
            std::ptrdiff_t most = 0;
            for (int i = 0; i < 30 * 30; ++i) {
                w.map.update();
                if (i % every == 0)
                    for (const auto one : all)
                        w.crowd.go(one, {20 + float(i) * .015f, 0, 5}, {.stop = 1});
                w.crowd.update(tick), most = std::max(most, w.on());
            }
            CHECK(std::size_t(most) == room);
            for (const auto one : all)
                CHECK(w.crowd.state(one).at.x > 14);
        }
    { // A new goal in every step still leads them around walls. Then a group of which one member is left.
        Scene rooms;
        rooms.floor(0, 0, 30, 40);
        for (int i = 1; i < 4; ++i)
            rooms.wall(float(i % 2) * 2, float(i) * 10, 28 + float(i % 2) * 2, float(i) * 10 + .5f);
        Map map({.searched = 256, .threads = 0});
        rooms.load(map);
        Crowd crowd(map);
        std::vector<Member> all;
        for (int i = 0; i < 40; ++i)
            all.push_back(crowd.add({.at = {2 + float(i % 20), 0, 2 + float(i / 20)}}));
        for (int i = 0; i < 50 * 30; ++i) {
            map.update();
            for (const auto one : all)
                crowd.go(one, {15, 0, 35 + float(i % 2) * .01f}, {.stop = 3});
            crowd.update(tick);
        }
        for (const auto& a : crowd.agents())
            CHECK(a.at.z > 29);
        const std::array pair{all[0], all[1]};
        crowd.remove(all[0]), crowd.go(pair, {5, 0, 32});
        for (int i = 0; i < 10 * 30; ++i)
            map.update(), crowd.update(tick);
        CHECK(flat(crowd.state(all[1]).at - glm::vec3(5, 0, 32)) < 1);
        crowd.place(all[1], {1e12f, 0, 0}), crowd.update(tick);
    }
    { // Pushed away after a stop, it goes back to where it stood, also if a door opens meanwhile.
        Scene hall;
        hall.floor(0, 0, 40, 10), hall.wall(6, 0, 30, 4.4f), hall.wall(6, 5.6f, 30, 10);
        Map map({.threads = 0});
        hall.load(map);
        const auto door = map.door(box({.5f, 2, 1}), {.at = {38, 1, 1}});
        map.finish();
        Crowd crowd(map);
        const auto run = [&](int steps) { for (int i = 0; i < steps; ++i) map.update(), crowd.update(tick); };
        const auto one = crowd.add({.at = {5, 0, 5}});
        crowd.go(one, {35, 0, 5}), run(60), crowd.stop(one);
        const auto post = crowd.state(one).at;
        const auto player = crowd.add({.at = post - glm::vec3(3, 0, 0), .weight = 1000, .driven = true});
        for (int i = 0; i < 140; ++i)
            crowd.moved(player, post + glm::vec3(float(i) * .05f - 3, 0, 0), {1.5f, 0, 0}), run(1);
        CHECK(crowd.state(one).at.x > post.x + 2);
        crowd.remove(player);
        for (int i = 0; i < 300 && !(flat(crowd.state(one).velocity) > 2); ++i)
            run(1);
        map.open(door, true);
        for (int i = 0; i < 600; ++i) {
            run(1);
            CHECK(crowd.state(one).at.x < post.x + 5);
        }
        CHECK(flat(crowd.state(one).at - post) < .3f);
    }
    for (const float speed : {1.5f, 5.f, 8.f}) { // Alone, to where no way leads, with walls around. It gets as far as it can, and stops there.
        std::uint32_t seed = 5;
        const auto in = [&](float a, float b) { return seed = seed * 1664525 + 1013904223, a + (b - a) * float(seed >> 8) / 16777216.f; };
        for (int level = 0; level < 6; ++level) {
            Scene field;
            field.floor(0, 0, 30, 30), field.floor(50, 0, 60, 60);
            for (int i = 0; i < 8; ++i) {
                const float x = in(1, 26), z = in(1, 26), wide = in(.5f, 4), deep = in(.5f, 4);
                field.wall(x, z, x + wide, z + deep);
            }
            Map map({.threads = 0});
            field.load(map);
            for (int i = 0; i < 20; ++i) {
                const float x = in(1, 29), z = in(1, 29), toX = in(31, 60), toZ = in(-5, 60);
                Crowd crowd(map);
                const auto one = crowd.add({.at = {x, 0, z}, .speed = speed});
                crowd.go(one, {toX, 0, toZ});
                for (int k = 0; k < 60 * 30 && crowd.state(one).doing == Doing::going; ++k)
                    map.update(), crowd.update(tick);
                CHECK(crowd.state(one).doing == Doing::stopped);
            }
        }
    }
}
void queues() { // Two ways over a river: stones for one at a time, and a bridge 24 metres further on.
    for (const bool open : {false, true}) {
        Scene s;
        s.floor(0, 0, 34, 10), s.floor(0, 14, 34, 24), s.floor(28, 9, 31, 15);
        Map map({.threads = 0});
        s.load(map);
        const auto bridge = map.door(box({3, 2, 3}), {.at = {29.5f, 0, 12}});
        map.link({.from = {4, 0, 9.6f}, .to = {4, 0, 14.4f}, .seconds = 2});
        map.open(bridge, open), map.finish();
        std::optional<Crowd> crowd(map);
        std::vector<Member> all;
        for (int i = 0; i < 40; ++i)
            all.push_back(crowd->add({.at = {1.5f + float(i % 8) * .8f, 0, 2 + float(i / 8) * .8f}, .speed = 2}));
        for (int i = 0; i < 40; ++i)
            crowd->go(all[std::size_t(i)], {1.5f + float(i % 8) * .8f, 0, 18 + float(i / 8) * .8f});
        unsigned hops = 0;
        int last = 0;
        const auto arrived = [&] { return std::ranges::count(crowd->agents(), Doing::arrived, &Agent::doing); };
        for (int i = 0; i < 120 * 30 && arrived() < 40; ++i, last = i) {
            if (i == 10 * 30)
                map.open(bridge, true);
            map.update(), crowd->update(tick);
            hops += unsigned(crowd->crossings().size());
        }
        std::printf("  %s: %u over the stones, all there after %.1f s\n", open ? "both ways open" : "the bridge opens after 10 s", hops, double(last) * double(tick));
        // Forty over the stones take 80 seconds, and forty over the bridge about 30.
        CHECK(arrived() == 40 && hops >= 3 && hops <= 24 && last < 60 * 30);
        // A crowd that is gone leaves no queue behind.
        for (const auto one : all)
            crowd->go(one, {4, 0, 5});
        for (int i = 0; i < 12 * 30; ++i)
            map.update(), crowd->update(tick);
        const float busy = map.path({4, 0, 16}, {4, 0, 8}).seconds;
        crowd.reset();
        const float quiet = map.path({4, 0, 16}, {4, 0, 8}).seconds;
        CHECK(busy > quiet + 1 && quiet < 5);
    }
}
void beside() { // A goal at a wall, nearer than a body goes, and somebody who stands around: that is there as well.
    test::Level level;
    test::box(level, {}, {-8, -1, -8}, {8, 0, 8}), test::box(level, {}, {-8, 0, 1}, {8, 3, 1.4f});
    Map map({.threads = 0});
    map.add({.points = level.points, .indices = level.indices}), map.finish();
    for (const float size : {.1f, .2f, .3f})
        for (const float from : {-4.f, -1.f, 0.f, 3.f}) {
            Crowd crowd(map);
            const auto one = crowd.add({.at = {from, 0, .6f}, .radius = size});
            (void)crowd.add({.at = {.7f, 0, -.4f}, .radius = size});
            crowd.go(one, {0, 0, .7f}, {.stop = 0});
            for (int step = 0; step < 60 * 12 && crowd.state(one).doing == Doing::going; ++step)
                map.update(), crowd.update(tick);
            CHECK(crowd.state(one).doing == Doing::arrived && flat(crowd.state(one).at - glm::vec3(0, 0, .7f)) < .3f);
        }
}
void boxedIn() { // People who stand in the way: around them if that is possible, and through them if they are light enough.
    const auto away = [](const Crowd& crowd, const std::vector<Member>& who, const std::vector<glm::vec3>& from) {
        float most = 0;
        for (std::size_t i = 0; i < who.size(); ++i)
            most = std::max(most, flat(crowd.state(who[i]).at - from[i]));
        return most;
    };
    { // Along a wall into a pocket of three, whose gaps are too narrow. The way out leads back.
        Scene s;
        s.floor(-10, -.3f, 10, 8);
        Map map({.threads = 0});
        s.load(map);
        float late = 0, held = 0;
        for (int k = 0; k < 24; ++k) {
            const float shift = float(k % 6) * .06f, wide = .95f + float(k / 6) * .05f;
            const std::vector<glm::vec3> posts{{shift, 0, .3f}, {-.55f, 0, .3f + wide}, {-1.45f, 0, .55f + wide}, {shift + .9f, 0, .9f}};
            Crowd crowd(map);
            std::vector<Member> stand;
            for (const auto& at : posts)
                stand.push_back(crowd.add({.at = at, .weight = 100}));
            const auto one = crowd.add({.at = {-6, 0, 0}, .speed = 1 + float(k % 4)});
            crowd.go(one, {6, 0, 0});
            float moved = 0;
            int steps = 0;
            for (; steps < 25 * 30 && crowd.state(one).doing != Doing::arrived; ++steps)
                map.update(), crowd.update(tick), moved = std::max(moved, away(crowd, stand, posts)), held = std::max(held, crowd.state(one).held);
            late = std::max(late, float(steps) * tick - 12 / float(1 + k % 4));
            CHECK(crowd.state(one).doing == Doing::arrived && moved < .06f);
        }
        std::printf("  past people at a wall: held for %.1f s, and there after %.1f s more than alone\n", double(held), double(late));
        CHECK(held < 2.5f && late < 9);
    }
    for (const float weight : {1.f, 3.f, 6.f, 1000.f}) { // In a corridor for one. Whoever stands there goes along and comes back, or stands firm.
        Scene s;
        s.floor(-8, -.5f, 8, .5f), s.floor(4, -3, 8, 3);
        Map map({.threads = 0});
        s.load(map);
        Crowd crowd(map);
        const glm::vec3 post(1, 0, 0);
        const auto guard = crowd.add({.at = post, .weight = weight}), one = crowd.add({.at = {.4f, 0, 0}, .speed = 1.5f});
        crowd.go(one, {7, 0, 2});
        float moved = 0, held = 0;
        int steps = 0;
        for (; steps < 30 * 30 && crowd.state(one).doing != Doing::arrived; ++steps)
            map.update(), crowd.update(tick), moved = std::max(moved, away(crowd, {guard}, {post})), held = std::max(held, crowd.state(one).held);
        std::printf("  behind a weight of %g in a corridor: %s after %.1f s, moved %.2f m\n", double(weight), name(crowd.state(one).doing), double(float(steps) * tick), double(moved));
        CHECK(weight < 1000 ? crowd.state(one).doing == Doing::arrived && held < 3 : crowd.state(one).doing == Doing::going && moved < .03f);
        for (int i = 0; i < 20 * 30; ++i)
            map.update(), crowd.update(tick);
        CHECK(away(crowd, {guard}, {post}) < .1f && crowd.state(guard).doing == Doing::standing);
    }
    struct Bend { // Half the width of the passage, somebody beside it, and where the other one starts.
        float wide, x, z, start;
    };
    for (const auto& [wide, x, z, start] : {Bend{.5f, .4f, .6f, -2}, Bend{.5f, .45f, .5f, -2.5f}}) { // Around a bend. There is just enough room beside the one who stands.
        Scene s;
        s.floor(-6, -wide, wide, wide), s.floor(-wide, -wide, wide, 6), s.floor(wide - .01f, -wide - .3f, 2, wide + .3f);
        Map map({.threads = 0});
        s.load(map);
        Crowd crowd(map);
        const glm::vec3 post(x, 0, z);
        const auto guard = crowd.add({.at = post, .radius = .25f, .weight = 20}), one = crowd.add({.at = {start, 0, 0}, .speed = 3.5f});
        crowd.go(one, {0, 0, 5});
        int steps = 0;
        for (; steps < 40 * 30 && crowd.state(one).doing != Doing::arrived; ++steps)
            map.update(), crowd.update(tick);
        std::printf("  around a bend beside somebody: %s after %.1f s\n", name(crowd.state(one).doing), double(float(steps) * tick));
        CHECK(steps < 12 * 30 && away(crowd, {guard}, {post}) < .5f);
    }
    { // Somebody who was carried away from its post goes back over a link, and the game carries it. So it has to know.
        Scene s;
        s.floor(0, 0, 10, 10), s.floor(14, 0, 24, 10);
        Map map({.threads = 0});
        s.load(map);
        const auto rope = map.link({.from = {9, 0, 5}, .to = {15, 0, 5}, .seconds = 1});
        map.update();
        Crowd crowd(map);
        const glm::vec3 post(5, 0, 5);
        const auto one = crowd.add({.at = post, .crosses = false});
        crowd.moved(one, {18, 0, 5}, {0, 0, 0});
        int on = 0, told = 0;
        for (int i = 0; i < 30 * 30; ++i) {
            map.update(), crowd.update(tick);
            for (const auto& crossing_ : crowd.crossings())
                told += crossing_.link == rope;
            if (crowd.state(one).doing == Doing::crossing && ++on % 30 == 0)
                crowd.finish(one);
        }
        CHECK(told == 1 && on == 30 && flat(crowd.state(one).at - post) < .15f && crowd.state(one).doing == Doing::standing);
    }
    { // A follower who gets no nearer rests there, so that others can tell that the place is taken.
        Scene s;
        s.floor(0, 0, 10, 10), s.floor(14, 0, 24, 10);
        Map map({.threads = 0});
        s.load(map);
        Crowd crowd(map);
        const auto leader = crowd.add({.at = {16, 0, 5}}), one = crowd.add({.at = {5, 0, 5}, .weight = 20}), late = crowd.add({.at = {2, 0, 8}});
        crowd.follow(one, leader);
        int restless = 0;
        for (int i = 0; i < 20 * 30; ++i) {
            if (i == 8 * 30)
                crowd.go(late, crowd.state(one).at);
            map.update(), crowd.update(tick);
            restless += i >= 5 * 30 && crowd.state(one).doing != Doing::arrived;
        }
        CHECK(restless < 40 && crowd.state(one).why == Why::unreachable && crowd.state(late).doing == Doing::arrived);
        crowd.place(leader, {23, 0, 1}); // Farther away, and it looks again at once.
        for (int i = 0; i < 5 * 30; ++i)
            map.update(), crowd.update(tick);
        CHECK(crowd.state(one).doing == Doing::arrived && crowd.state(one).at.z < 3);
    }
}
void others() { // Bodies that the game moves, and those who follow.
    Scene s;
    s.floor(-10, -10, 10, 10);
    Map map({.threads = 0});
    s.load(map);
    Crowd crowd(map);
    const auto player = crowd.add({.at = {0, 0, 0}, .weight = 1000, .driven = true}), dog = crowd.add({.at = {-3, 0, 0}, .speed = 5});
    crowd.go(dog, {3, 0, 4}); // Whoever asks at once gets no old answer.
    CHECK(crowd.state(dog).doing == Doing::going && std::abs(crowd.state(dog).left - std::hypot(6.f, 4.f)) < .1f);
    crowd.stop(dog);
    CHECK(crowd.state(dog).doing == Doing::standing && crowd.state(dog).left == 0);
    crowd.follow(dog, player);
    glm::vec3 at(0);
    for (int i = 0; i < 10 * 30; ++i) {
        const glm::vec3 velocity = i < 60 ? glm::vec3(3, 0, 0) : i < 120 ? glm::vec3(0, 0, -3) : glm::vec3(0);
        at += velocity * tick;
        crowd.moved(player, at, velocity);
        map.update(), crowd.update(tick);
        CHECK(flat(crowd.state(player).at - at) < .01f);
    }
    const float away = flat(crowd.state(dog).at - at);
    CHECK(away > .5f && away < 2.2f && flat(crowd.state(dog).velocity) < .1f);
    // The player walks through a standing one, who makes way.
    crowd.stop(dog);
    const auto there = crowd.state(dog).at;
    const auto way = (there - at) * (1 / away);
    for (int i = 0; i < 60; ++i) {
        at += way * (2 * tick), crowd.moved(player, at, way * 2.f), map.update(), crowd.update(tick);
        CHECK(flat(crowd.state(dog).at - at) > .45f);
    }
}
void saves() {
    Scene s;
    s.floor(-12, -8, 12, 8), s.wall(-.15f, -8, .15f, -1), s.wall(-.15f, 1, .15f, 8), s.floor(-12, 12, 12, 18, 3);
    s.grid(4, 3, {-6, 0, 0}, 1.1f, {12, 0, 0}), s.grid(4, 3, {6, 0, 0}, 1.1f, {-12, 0, 0});
    const auto fill = [&](Map& map) {
        s.load(map);
        map.link({.from = {4, 0, 7}, .to = {4, 3, 13}, .seconds = 3}), map.update();
    };
    Map map({.threads = 0}), other({.threads = 0});
    fill(map), fill(other);
    Crowd crowd(map), copy(other);
    for (const auto& one : s.actors)
        crowd.go(crowd.add({.at = one.at, .tag = 7}), one.goal);
    const auto climber = crowd.add({.at = {4, 0, 5}}), climbing = crowd.add({.at = {4, 0, 6.8f}});
    crowd.go(climber, {4, 3, 16}), crowd.go(climbing, {6, 3, 16});
    for (int i = 0; i < 75; ++i)
        map.update(), crowd.update(tick);
    CHECK(crowd.state(climbing).doing == Doing::crossing);
    const auto bytes = crowd.save();
    CHECK(copy.restore(bytes) && copy.agents().size() == crowd.agents().size() && copy.save().size() == bytes.size());
    for (std::size_t i = 0; i < copy.agents().size(); ++i) {
        const auto &a = crowd.agents()[i], &b = copy.agents()[i];
        CHECK(a.at == b.at && a.velocity == b.velocity && a.doing == b.doing && a.tag == b.tag && a.member.number == b.member.number);
    }
    for (int i = 0; i < 30 * 30; ++i)
        map.update(), other.update(), crowd.update(tick), copy.update(tick);
    for (const auto* one : {&crowd, &copy})
        for (const auto& a : one->agents())
            CHECK(a.doing == Doing::arrived);
    CHECK(copy.state({climber.number, copy.id()}).at.y > 2.9f);
    // Two that load the same bytes go on alike.
    Map third({.threads = 0});
    fill(third);
    Crowd twin(third);
    CHECK(copy.restore(bytes) && twin.restore(bytes));
    for (int i = 0; i < 300; ++i)
        other.update(), third.update(), copy.update(tick), twin.update(tick);
    CHECK(copy.save() == twin.save());
    const auto before = copy.save();
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        auto damaged = bytes;
        damaged[i] ^= std::byte(4);
        CHECK(!copy.restore(damaged) && !copy.restore(std::span(bytes).first(i)));
    }
    CHECK(copy.save() == before);
}
void loading() { // A world of three parts, one behind the other.
    Scene s;
    s.floor(0, 0, 96, 32), s.wall(40, 0, 41, 24);
    const auto part = [](int i) { return Area{{float(i) * 32 - 1, -100}, {float(i) * 32 + 31, 100}}; };
    Map whole{Settings{.threads = 0}};
    s.load(whole);
    std::array<std::vector<std::byte>, 3> baked;
    for (int i = 0; i < 3; ++i)
        baked[std::size_t(i)] = whole.bake(part(i));
    const auto overview = whole.bakeOverview(32);
    const glm::vec3 west(3, 0, 5), east(90, 0, 5);
    const auto walk = [&](bool gaps) {
        Map map{Settings{.threads = 0}};
        CHECK(map.loadOverview(overview));
        CHECK(map.load(baked[0]));
        if (!gaps) {
            CHECK(map.load(baked[1]));
            CHECK(map.load(baked[2]));
        }
        Crowd crowd{map};
        const auto one = crowd.add({.at = west}), stands = crowd.add({.at = {20, 0, 28}});
        const auto run = [&](float seconds) {
            for (int i = 0; float(i) * tick < seconds; ++i)
                map.update(), crowd.update(tick);
        };
        crowd.go(one, east);
        if (gaps) {
            run(12); // It waits at the end of what is there, and does not give up.
            const auto waits = crowd.state(one);
            CHECK(waits.doing == Doing::stopped && waits.why == Why::notLoaded && waits.at.x > 28 && waits.at.x < 33);
            CHECK(map.stream(baked[1]));
            run(4);
            CHECK(crowd.state(one).doing == Doing::going && crowd.state(one).at.x > 34);
            const auto still = crowd.state(stands).at;
            map.unload({}); // Under its feet.
            run(1);
            const auto held = crowd.state(one);
            run(5);
            CHECK(crowd.state(one).at == held.at && crowd.state(one).why == Why::notLoaded && crowd.state(one).velocity == glm::vec3(0) && crowd.state(stands).at == still && crowd.state(stands).doing == Doing::standing);
            CHECK(crowd.restore(crowd.save()));
            run(1);
            CHECK(crowd.state(one).at == held.at);
            for (const int i : {2, 0, 1})
                CHECK(map.stream(baked[std::size_t(i)]));
            run(1);
            CHECK(length(crowd.state(stands).at - still) < .02f);
        }
        run(40);
        CHECK(crowd.state(one).doing == Doing::arrived && length(crowd.state(one).at - east) < .3f && map.problems().empty());
    };
    walk(false), walk(true);
}
glm::quat turned(float yaw) { return {test::cosine(yaw / 2), 0, test::sine(yaw / 2), 0}; }
// A crowd on the deck of a ship that sails, turns and rolls does the same as on one that lies still, to the last bit.
void ship() {
    Scene s;
    s.floor(-14, -7, 14, 7), s.wall(-5, -2, 5, 2), s.wall(8, -7, 8.4f, 1);
    struct Voyage {
        Map map{{.threads = 0}};
        Platform on;
        std::unique_ptr<Crowd> crowd;
        std::vector<Member> all;
        Voyage(const Scene& scene, bool ground) {
            on = ground ? Platform{} : map.platform();
            map.add({.points = scene.level.points, .indices = scene.level.indices}, {}, 1, on);
            map.finish();
            crowd = std::make_unique<Crowd>(map);
            for (int i = 0; i < 20; ++i)
                all.push_back(crowd->add({.at = {-12 + float(i % 4) * 1.2f, 0, -5 + float(i / 4) * 2.2f}, .on = on}));
        }
        void step(int i, const Pose& pose) {
            if (on)
                map.drive(on, pose);
            if (i % 600 == 0)
                for (std::size_t k = 0; k < all.size(); ++k)
                    crowd->go(all[k], {(i % 1200 ? -1.f : 1.f) * (11 - float(k % 3)), 0, 5 - float(k / 3) * 1.5f}, {.on = on});
            map.update(), crowd->update(tick);
        }
    };
    Voyage land(s, true), lies(s, false), sails(s, false);
    for (int i = 0; i < 1200; ++i) {
        const float t = float(i) * tick;
        const Pose pose{{t * 9, test::sine(t) * .5f, 100 - t * t * .1f}, glm::normalize(turned(t * .4f) * glm::quat(1, test::sine(t * 1.3f) * .05f, 0, test::sine(t) * .08f))};
        land.step(i, {}), lies.step(i, {}), sails.step(i, pose);
        CHECK(lies.crowd->save() == sails.crowd->save());
        for (std::size_t k = 0; k < land.all.size(); ++k) {
            const auto &a = land.crowd->agents()[k], &b = lies.crowd->agents()[k], &c = sails.crowd->agents()[k];
            CHECK(a.at == b.at && a.velocity == b.velocity && a.doing == b.doing && b.on == lies.on && c.on == sails.on);
            CHECK(length(c.at - (pose.at + pose.turn * a.at)) < 1e-3f && length(c.facing - pose.turn * a.facing) < 1e-3f);
        }
    }
    for (const auto& a : sails.crowd->agents())
        CHECK(a.doing == Doing::arrived);
}
// A lift of three metres between two floors. Nobody steps into the shaft, and all get where they want.
void lift() {
    Scene s;
    s.floor(0, 0, 10, 10), s.floor(0, 13.2f, 10, 23, 6);
    test::Level cabin;
    test::box(cabin, {}, {-1.5f, -.2f, -1.5f}, {1.5f, 0, 1.5f});
    Map map({.threads = 0});
    s.load(map);
    const auto lift = map.platform({{5, 0, 11.6f}});
    map.add({.points = cabin.points, .indices = cabin.indices}, {}, 1, lift);
    const auto below = map.link({.from = {5, 0, 9.5f}, .to = {0, 0, -.6f}, .seconds = .6f, .toOn = lift});
    const auto above = map.link({.from = {5, 6, 13.7f}, .to = {0, 0, .6f}, .seconds = .6f, .toOn = lift});
    map.finish();
    Crowd crowd(map);
    std::vector<Member> up, down;
    for (int i = 0; i < 5; ++i)
        up.push_back(crowd.add({.at = {1 + float(i) * 2, 0, 3}})), down.push_back(crowd.add({.at = {1 + float(i) * 2, 6, 20}}));
    for (std::size_t i = 0; i < 5; ++i)
        crowd.go(up[i], {1 + float(i) * 2, 6, 19}), crowd.go(down[i], {1 + float(i) * 2, 0, 4});
    float height = 0, stands = 0, target = 0;
    unsigned waited = 0;
    std::vector<std::byte> middle;
    const auto step = [&](Map& m, Crowd& c, Platform on) {
        // It comes to who waits, and goes when nobody has got on or off for two seconds.
        for (const auto& one : c.crossings()) {
            CHECK(length(one.from - one.to) < 2.1f);
            stands = 0;
        }
        if (stands += tick; height == target && stands > 2)
            target = 6 - target;
        height = std::clamp(target, height - 2 * tick, height + 2 * tick);
        if (height != target)
            stands = 0;
        m.drive(on, {{5, height, 11.6f}});
        m.update(), c.update(tick);
        waited = std::max({waited, c.waiting({below.number, m.id()}), c.waiting({above.number, m.id()})});
        for (const auto& a : c.agents()) {
            CHECK(a.doing != Doing::stopped);
            if (a.on)
                CHECK(std::abs(a.at.y - height) < .1f || a.doing == Doing::crossing);
            else if (a.doing != Doing::crossing)
                CHECK(std::abs(a.at.y) < .1f || std::abs(a.at.y - 6) < .1f);
        }
    };
    int seconds = 0;
    for (int i = 0; i < 240 * 30 && std::ranges::count(crowd.agents(), Doing::arrived, &Agent::doing) < 10; ++i, seconds = i / 30) {
        step(map, crowd, lift);
        if (middle.empty() && height > 2 && height < 4 && std::ranges::any_of(crowd.agents(), [](const Agent& a) { return bool(a.on); }))
        {
            const auto before = std::vector(crowd.agents().begin(), crowd.agents().end());
            middle = crowd.save();
            CHECK(crowd.restore(middle)); // On the way.
            for (std::size_t k = 0; k < before.size(); ++k)
                CHECK(crowd.agents()[k].at == before[k].at && crowd.agents()[k].on == before[k].on && crowd.agents()[k].doing == before[k].doing);
        }
    }
    std::printf("  lift: %d s, %u waited at once\n", seconds, waited);
    CHECK(!middle.empty() && waited > 1 && std::ranges::count(crowd.agents(), Doing::arrived, &Agent::doing) == 10 && map.problems().empty());
    for (std::size_t i = 0; i < 5; ++i)
        CHECK(crowd.state(up[i]).at.y > 5.9f && crowd.state(down[i]).at.y < .1f && !crowd.state(up[i]).on);
}
// By ship to the other shore: on board over a gangway, off on the other side, and what happens when it is gone.
void ferry() {
    Scene s;
    s.floor(-10, 0, 10, 10), s.floor(-10, 60, 10, 70);
    test::Level deck;
    test::box(deck, {}, {-8, -.5f, -4}, {8, 0, 4});
    Map map({.threads = 0});
    s.load(map);
    const Pose here{{0, 0, 14.5f}}, there{{0, 0, 55.5f}, turned(3.14159265f)}; // It turns on the way, so the same side is at the quay.
    const auto ferry = map.platform(here);
    map.add({.points = deck.points, .indices = deck.indices}, {}, 1, ferry);
    map.link({.from = {0, 0, 9.5f}, .to = {0, 0, -3.5f}, .seconds = 1, .toOn = ferry});
    map.link({.from = {0, 0, 60.5f}, .to = {0, 0, -3.5f}, .seconds = 1, .toOn = ferry});
    map.finish();
    Crowd crowd(map);
    std::vector<Member> all;
    for (int i = 0; i < 6; ++i)
        all.push_back(crowd.add({.at = {-5 + float(i) * 2, 0, 3}}));
    const auto guest = crowd.add({.at = {5, 0, 2}, .driven = true}), sailor = crowd.add({.at = {6, 0, 14}}), late = crowd.add({.at = {-8, 0, 2}});
    CHECK(crowd.state(sailor).on == ferry && !crowd.state(late).on);
    const auto run = [&](float time, const std::function<void(int)>& more = {}) {
        for (int i = 0; float(i) * tick < time; ++i) {
            if (more)
                more(i);
            map.update(), crowd.update(tick);
        }
    };
    crowd.go(all, {0, 0, 65});
    run(20);
    for (const auto one : all) // They stand on board and wait for the other shore.
        CHECK(crowd.state(one).on == ferry && crowd.state(one).doing == Doing::waiting);
    // The body of the game steps on by itself, and its place is in the world.
    crowd.moved(guest, {6, 0, 14.5f}, {0, 0, 1});
    run(tick);
    CHECK(crowd.state(guest).on == ferry);
    const auto sail = [&](float time, const Pose& a, const Pose& b) {
        run(time, [&](int i) {
            const float t = std::min(1.f, float(i + 1) * tick / time);
            map.drive(ferry, {a.at + (b.at - a.at) * t, glm::normalize(a.turn * (1 - t) + b.turn * t)});
        });
    };
    const auto stood = crowd.state(sailor).at;
    sail(10, here, there);
    CHECK(length(crowd.state(sailor).at - (there.at + there.turn * (stood - here.at))) < .5f && crowd.state(sailor).on == ferry);
    const auto keep = crowd.save();
    const auto lands = [&](Crowd& c, Map& m) {
        for (int i = 0; i < 25 * 30; ++i)
            m.update(), c.update(tick);
        for (const auto one : all) {
            const auto a = c.state({one.number, c.id()});
            CHECK(a.doing == Doing::arrived && !a.on && a.at.z > 60);
        }
    };
    { // The same from a saved game, with a ship that the game makes again.
        Map again({.threads = 0});
        Crowd other(again);
        CHECK(!other.restore(keep)); // Its ship is not there.
        CHECK(again.restore(map.save()));
        s.load(again);
        again.add({.points = deck.points, .indices = deck.indices}, {}, 1, {ferry.number, again.id()});
        again.finish();
        CHECK(other.restore(keep) && crowd.restore(keep));
        lands(other, again);
        lands(crowd, map);
        CHECK(other.save() == crowd.save());
    }
    // Whoever is on board or wants to be there when the ship is gone.
    crowd.go(late, {0, 0, 0}, {.on = ferry}), crowd.go(all[0], {3, 0, 0}, {.on = ferry});
    crowd.go(sailor, {-3, 0, 1}, {.on = ferry});
    run(1);
    const auto was = crowd.state(sailor).at;
    map.remove(ferry);
    run(1);
    CHECK(!crowd.state(sailor).on && length(crowd.state(sailor).at - was) < .5f && crowd.state(sailor).doing == Doing::stopped);
    CHECK(crowd.state(late).doing == Doing::stopped && crowd.state(late).why == Why::unreachable && crowd.state(late).at.y > -.1f);
    crowd.place(sailor, {0, 0, 5}), crowd.go(late, {2, 0, 5});
    run(8);
    CHECK(crowd.state(late).doing == Doing::arrived && map.problems().empty() && crowd.restore(crowd.save()));
}
// Others stand close around a place, but not on it. Whoever is sent there gets as near as it can, and says that it has arrived.
void between() {
    test::Level level;
    test::box(level, {}, {-8, -.5f, -8}, {8, 0, 8});
    Map map({.threads = 0});
    map.add({.points = level.points, .indices = level.indices});
    map.finish();
    for (int turn = 0; turn < 16; ++turn)
        for (const float apart : {.62f, .7f, .78f, .9f}) {
            Crowd crowd(map);
            for (const auto& [x, z] : {std::pair(1.f, 0.f), {-1.f, 0.f}, {0.f, 1.f}, {0.f, -1.f}})
                crowd.add({.at = {x * apart, 0, z * apart}});
            const float angle = float(turn) * .3927f;
            const auto last = crowd.add({.at = {5 * std::cos(angle), 0, 5 * std::sin(angle)}});
            crowd.go(last, {0, 0, 0});
            for (int i = 0; i < 60 * 15; ++i)
                map.update(), crowd.update(tick);
            CHECK(crowd.state(last).doing == Doing::arrived && flat(crowd.state(last).at) < 1.91f);
        }
}
// The ship goes at every possible moment: while somebody waits for it, steps on, rides, steps off or asks for a way.
void sinking() {
    test::Level land, deck;
    test::box(land, {}, {-6, -.5f, -10}, {6, 0, 0}), test::box(land, {}, {-6, -.5f, 6}, {6, 0, 16});
    test::box(deck, {}, {-3, -.5f, -2.5f}, {3, 0, 2.5f});
    for (int when = 0; when < 200; when += 3)
        for (const bool between : {false, true}) {
            Map map({.threads = 0});
            Crowd crowd(map);
            map.add({.points = land.points, .indices = land.indices});
            const auto spare = map.platform({{50, 0, 0}}), raft = map.platform({{0, 0, 3}});
            map.add({.points = deck.points, .indices = deck.indices}, {}, 1, raft);
            map.link({.from = {0, 0, -.5f}, .to = {0, 0, -2}, .seconds = .5f, .toOn = raft}), map.link({.from = {0, 0, 2}, .to = {0, 0, 6.5f}, .seconds = .5f, .fromOn = raft});
            map.finish();
            std::vector<Member> all;
            for (int i = 0; i < 4; ++i)
                all.push_back(crowd.add({.at = {-3 + float(i) * 2, 0, -3}}));
            const auto rider = crowd.add({.at = {1, 0, 3}}), friendly = crowd.add({.at = {0, 0, -6}});
            crowd.follow(friendly, rider);
            for (int i = 0; i < when + 400; ++i) {
                if (i % 25 == 0 && i <= when)
                    for (const auto one : all)
                        crowd.go(one, {2 - float(i % 3), 0, 12});
                if (i == when && !between)
                    map.remove(raft);
                map.update();
                if (i == when && between)
                    map.remove(raft);
                crowd.update(tick);
                for (const auto& a : crowd.agents()) {
                    CHECK(flat(a.at) < 20 && std::abs(a.at.y) < .2f);
                    CHECK(i < when || !a.on);
                    CHECK(i < when + 20 || a.doing != Doing::crossing);
                }
            }
            for (const auto one : all) { // Who is not over yet stops at the water. Who was on the raft may have no ground.
                const auto a = crowd.state(one);
                CHECK(a.doing == Doing::stopped || (a.doing == Doing::arrived && a.at.z > 5.5f));
            }
            CHECK(crowd.restore(crowd.save()) && map.problems().empty());
            map.remove(spare);
        }
}
void sizes() { // Dogs, people and giants, who walk around each other and each where it fits.
    const std::array<Body, 3> bodies{{{}, {.radius = .2f, .height = .8f, .step = .3f}, {.radius = .9f, .height = 2.9f, .step = .5f, .slope = .7f}}};
    Scene s;
    s.floor(0, 0, 44, 30);
    for (const auto& [x, z] : {std::pair(15.f, 8.f), {15.f, 22.f}, {22.f, 15.f}, {29.f, 8.f}, {29.f, 22.f}})
        s.wall(x - 1, z - 1, x + 1, z + 1);
    Map map({.body = bodies[0], .others = {bodies[1], bodies[2]}, .threads = 0});
    s.load(map);
    Crowd crowd(map);
    struct One {
        Member member;
        glm::vec3 goal;
        std::size_t body;
    };
    std::vector<One> all;
    for (int i = 0; i < 36; ++i) { // Half of them from each side.
        const auto body = std::size_t(i % 6 == 0 ? 2 : i % 2 ? 1 : 0);
        const float x = 2.5f + float(i / 2 % 3) * 2.4f, z = 3 + float(i / 6) * 4.8f;
        const glm::vec3 from(i % 2 ? 44 - x : x, 0, z), to(44 - from.x, 0, z);
        all.push_back({crowd.add({.at = from, .speed = body == 1 ? 4.5f : 3.5f, .weight = body == 2 ? 6.f : 1.f, .who = {.body = std::uint8_t(body)}, .tag = std::uint64_t(body)}), to, body});
        crowd.go(all.back().member, to);
    }
    float last = 0, overlap = 0, pushed = 0;
    for (int step = 1; step < 40 * 30; ++step) {
        map.update(), crowd.update(tick);
        const auto agents = crowd.agents();
        bool moving = false;
        for (std::size_t i = 0; i < agents.size(); ++i) {
            const auto& a = agents[i];
            const auto body = all[i].body;
            CHECK(map.nearest(a.at, {.side = .05f, .up = .3f, .down = .3f}, {.body = std::uint8_t(body)}) && a.doing != Doing::stopped);
            moving = moving || a.doing != Doing::arrived;
            for (std::size_t j = i + 1; j < agents.size(); ++j) {
                const float small = std::min(bodies[body].radius, bodies[all[j].body].radius);
                overlap = std::max(overlap, (bodies[body].radius + bodies[all[j].body].radius - flat(agents[j].at - a.at)) / small);
            }
            if (body == 2)
                pushed = std::max(pushed, std::abs(a.at.z - all[i].goal.z));
        }
        if (moving)
            last = float(step) * tick;
    }
    std::printf("  dogs, people and giants: there after %.1f s, overlap %.0f%%, a giant leaves its line by %.1f m\n", double(last), double(overlap) * 100, double(pushed));
    CHECK(last < 25 && overlap < .35f);
    for (const auto& one : all)
        CHECK(flat(crowd.state(one.member).at - one.goal) < 1.2f);
    // A group of all sizes: each to a place where it fits.
    std::vector<Member> group;
    for (std::size_t i = 0; i < 9; ++i)
        group.push_back(all[i].member);
    crowd.go(group, {22, 0, 27});
    const auto bytes = crowd.save();
    for (int step = 0; step < 25 * 30; ++step)
        map.update(), crowd.update(tick);
    for (std::size_t i = 0; i < group.size(); ++i) {
        const auto a = crowd.state(group[i]);
        CHECK(a.doing == Doing::arrived && flat(a.at - glm::vec3(22, 0, 27)) < 8);
        for (std::size_t j = i + 1; j < group.size(); ++j)
            CHECK(flat(crowd.state(group[j]).at - a.at) > (bodies[all[i].body].radius + bodies[all[j].body].radius) * .95f);
    }
    CHECK(crowd.restore(bytes) && crowd.save() == bytes);
    Map small({.threads = 0});
    s.load(small);
    Crowd other(small);
    CHECK(!other.restore(bytes));
    const auto refused = [](const auto& what) {
        try {
            what();
        } catch (const std::invalid_argument& error) {
            return std::string(error.what());
        }
        return std::string();
    };
    CHECK(refused([&] { (void)crowd.add({.radius = .4f}); }).contains("Settings::others") && refused([&] { (void)crowd.add({.who = {.body = 3}}); }).contains("Who::body"));
    CHECK(crowd.add({.at = {5, 0, 15}, .who = {.body = 2}}));
}
void ducking() { // Twelve through a duct of 1.3 m. They bend down before it, creep, and get up behind it.
    Scene s;
    s.floor(0, 0, 20, 20), s.wall(0, 9, 9, 11), s.wall(11, 9, 20, 11);
    test::box(s.level, {}, {9, 1.3f, 9}, {11, 3, 11});
    Map map({.body = {.crouched = 1.1f}, .threads = 0});
    s.load(map);
    Crowd crowd(map);
    std::vector<Member> all;
    for (int i = 0; i < 12; ++i)
        all.push_back(crowd.add({.at = {4 + float(i), 0, 3 + float(i % 3)}}));
    const auto tall = crowd.add({.at = {10, 0, 2}, .who = {.crouching = never}});
    for (const auto one : all)
        crowd.go(one, {10, 0, 16});
    crowd.go(tall, {10, 0, 16});
    float slow = 9, fast = 0, early = 9;
    unsigned bent = 0, loaded = 0;
    std::vector<bool> was(all.size());
    for (int step = 0; step < 30 * 30; ++step) {
        map.update(), crowd.update(tick);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto a = crowd.state(all[i]);
            const float off = std::abs(a.at.z - 10) - 1; // Metres from the duct.
            CHECK(off > .3f || a.crouched); // The body reaches under it from here on.
            CHECK(off < 1.6f || !a.crouched);
            if (a.crouched && !was[i] && a.at.z < 10)
                early = std::min(early, std::hypot(off, std::max(0.f, std::abs(a.at.x - 10) - 1))), ++bent; // Some come along the wall.
            was[i] = a.crouched;
            if (off < -.5f)
                slow = std::min(slow, flat(a.velocity)), fast = std::max(fast, flat(a.velocity));
        }
        CHECK(!crowd.state(tall).crouched && crowd.state(tall).at.z < 9);
        if (step % 20 == 0) { // Whoever is loaded under the ceiling is still bent.
            Crowd again(map);
            CHECK(again.restore(crowd.save()));
            for (const auto one : all) {
                const bool low = again.state({one.number, again.id()}).crouched;
                CHECK(low == crowd.state(one).crouched);
                loaded += low;
            }
        }
    }
    std::printf("  through a duct: at most %.1f m/s, bent down %.2f m before it or earlier\n", double(fast), double(early));
    CHECK(bent >= all.size() && loaded > 5 && fast < 2.2f && early > .5f && crowd.state(tall).why == Why::unreachable);
    for (const auto one : all)
        CHECK(crowd.state(one).doing == Doing::arrived && !crowd.state(one).crouched);
}
void slowStart() { // In small steps and far out, where a step is less than the last digit of a place.
    test::Level level;
    test::box(level, {}, {3000, -1, 3000}, {3064, 0, 3064});
    Map map({.threads = 0});
    map.add({level.points, level.indices}), map.finish();
    Crowd crowd(map);
    const auto one = crowd.add({.at = {3002, 0, 3002}, .speed = 3, .acceleration = 1});
    crowd.go(one, {3020, 0, 3020});
    for (int i = 0; i < 240 * 20; ++i)
        map.update(), crowd.update(1.f / 240);
    CHECK(crowd.state(one).doing == Doing::arrived);
}

void longSteps() { // One long update gives the same as several short ones.
    Scene s;
    s.floor(-10, -10, 90, 10), s.grid(4, 4, {0, 0, 0}, 1, {80, 0, 0});
    Map map({.searched = 1000000, .threads = 0}); // Both crowds get their paths in the same update.
    s.load(map);
    Crowd one(map), many(map);
    for (auto* crowd : {&one, &many})
        for (const auto& actor : s.actors)
            crowd->go(crowd->add({.at = actor.at}), actor.goal);
    const auto same = [&] {
        return std::ranges::equal(one.agents(), many.agents(), [](const Agent& a, const Agent& b) { return a.at == b.at && a.velocity == b.velocity && a.facing == b.facing && a.doing == b.doing; });
    };
    for (int i = 0; i < 6; ++i) {
        map.update(), one.update(.5f);
        for (int k = 0; k < 5; ++k)
            many.update(.1f);
        CHECK(same());
    }
    CHECK(one.agents()[0].at.x - s.actors[0].at.x > 8); // 3 s at 3.5 m/s.
    map.update(), one.update(100); // Only the first second counts.
    for (int k = 0; k < 10; ++k)
        many.update(.1f);
    CHECK(same());
}
void largeBodies() { // Five in a row, who stay. Somebody of their size takes a way around them.
    Scene s;
    s.floor(-30, -20, 30, 20);
    Map map({.body = {.radius = 1.5f, .height = 6, .step = 1}, .threads = 0});
    s.load(map);
    Crowd crowd(map);
    for (int i = -2; i <= 2; ++i)
        (void)crowd.add({.at = {0, 0, float(i) * 3}, .weight = 1000});
    const auto walker = crowd.add({.at = {-20, 0, 0}, .speed = 7});
    crowd.go(walker, {20, 0, 0});
    float seconds = 0;
    for (; seconds < 20 && crowd.state(walker).doing != Doing::arrived; seconds += tick)
        map.update(), crowd.update(tick);
    std::printf("  around five large bodies in %.1f s\n", double(seconds));
    CHECK(seconds < 15);
}
struct Part {
    std::string_view name;
    void (*run)();
};
constexpr Part parts[]{{"door", door}, {"corner", corner}, {"corridor", corridor}, {"crossing", crossing}, {"circle", circle}, {"one-goal", oneGoal}, {"changing-world", changingWorld}, {"ladders", ladders}, {"queues", queues}, {"jumping", jumping}, {"jumping-changes", jumpingChanges}, {"orders", orders}, {"slow-start", slowStart}, {"beside", beside}, {"boxed-in", boxedIn}, {"others", others}, {"loading", loading}, {"saves", saves}, {"ship", ship}, {"lift", lift}, {"ferry", ferry}, {"sinking", sinking}, {"between", between}, {"sizes", sizes}, {"ducking", ducking}, {"long-steps", longSteps}, {"large-bodies", largeBodies}};
} // namespace

int main(int count, char** names) { // All parts, or those that are named.
    int done = 0;
    for (const auto& part : parts)
        if (count < 2 || std::any_of(names + 1, names + count, [&](const char* name) { return part.name == name; }))
            part.run(), std::printf("%.*s\n", int(part.name.size()), part.name.data()), ++done;
    CHECK(done > 0);
    std::puts("crowd tests passed");
}
