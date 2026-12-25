// Crowds in places where they go wrong: doors, corners, corridors, crossings, and goals that all want.
#include "crowd.hpp"
#include "test-scenes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>

using namespace engine::navigation;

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
    const auto first = walk(s, "door", 40, .2f, 4, .8f, 0x1c76fcbbe7f0e570);
    CHECK(walk(s, "again", 40, .2f, 4, .8f, 0x1c76fcbbe7f0e570).sum == first.sum);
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
    walk(s, "corridor", 60, .25f, 6, 2, 0x632708a483b72a5a);
}
void crossing() {
    Scene s;
    s.floor(-18, -18, 18, 18), s.grid(7, 7, {-10, 0, 0}, 1, {20, 0, 0}), s.grid(7, 7, {0, 0, -10}, 1, {0, 0, 20});
    walk(s, "crossing", 40, .2f, 4, 2, 0x16ed7835aa4c1b87);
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
    map.open(near, false); // In front of its nose. It takes the other one.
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
        CHECK(arrived() == 40 && hops >= 3 && hops <= 24 && last < 56 * 30);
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
struct Part {
    std::string_view name;
    void (*run)();
};
constexpr Part parts[]{{"door", door}, {"corner", corner}, {"corridor", corridor}, {"crossing", crossing}, {"circle", circle}, {"one-goal", oneGoal}, {"changing-world", changingWorld}, {"ladders", ladders}, {"queues", queues}, {"others", others}, {"saves", saves}};
} // namespace

int main(int count, char** names) { // All parts, or those that are named.
    int done = 0;
    for (const auto& part : parts)
        if (count < 2 || std::any_of(names + 1, names + count, [&](const char* name) { return part.name == name; }))
            part.run(), std::printf("%.*s\n", int(part.name.size()), part.name.data()), ++done;
    CHECK(done > 0);
    std::puts("crowd tests passed");
}
