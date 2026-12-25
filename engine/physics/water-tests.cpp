// Water: what floats and how deep, rivers, waves, splashes and swimmers.
#include "character.hpp"
#include "water.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace engine::physics;

namespace {
int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        ++failures;
    }
}
void near(double value, double expected, double within, const std::string& label) {
    check(std::abs(value - expected) <= within, label + ": " + std::to_string(value) + ", expected " + std::to_string(expected));
}
constexpr float sixtieth = 1.f / 60;
enum class Of { stone, wood, iron, foam, water };
Settings settings() {
    return {.materials = {{.id = Of::stone, .density = 2500}, {.id = Of::wood, .density = 600}, {.id = Of::iron, .density = 7800}, {.id = Of::foam, .density = 20}, {.id = Of::water, .density = 1000}}};
}
void play(World& world, float seconds) {
    for (int i = 0; i < int(seconds * 60 + .5f); ++i)
        world.update(sixtieth);
}

void floats() {
    World world(settings());
    world.add(box({60, 1, 60}), {.at = {0, -5.5f, 0}, .motion = Motion::still});
    Water lake(world, {.minimum = {-10, -5, -10}, .maximum = {10, 0, 10}});
    const auto wood = world.add(box({1, 1, 1}), {.at = {0, 1, 0}, .material = Of::wood});
    const auto iron = world.add(box({1, 1, 1}), {.at = {3, 1, 0}, .material = Of::iron});
    const auto foam = world.add(ball(.3f), {.at = {-3, -3, 0}, .material = Of::foam});
    const auto still = world.add(box({1, 1, 1}), {.at = {0, -2, 5}, .material = Of::water});
    const auto beside = world.add(box({1, 1, 1}), {.at = {15, 1, 0}, .material = Of::wood});
    play(world, 1);
    check(world.exact(foam).at.y > -.5f, "Foam shoots up");
    play(world, 20);
    near(world.exact(wood).at.y, .5 - .6, .03, "Wood floats with six tenths under water");
    near(world.exact(iron).at.y, -4.5, .02, "Iron lies on the ground");
    near(world.exact(still).at.y, -2, .3, "What weighs as much as water stays where it is");
    near(world.exact(foam).at.y, .3 - .05, .05, "Foam hardly dips in");
    near(world.exact(beside).at.y, -4.5, .02, "Beside the lake, wood falls");
    check(!world.awake(wood) && !world.awake(foam), "What floats comes to rest");
    check(lake.inside().size() == 4, "Four are in it, also asleep: " + std::to_string(lake.inside().size()));

    lake.level(-2);
    play(world, 15);
    near(world.exact(wood).at.y, -2.1, .03, "It sinks with the lake");
    lake.level(1);
    play(world, 15);
    near(world.exact(wood).at.y, .9, .03, "And rises with it");
    check(lake.depth({0, 0, 0}) == 1 && lake.depth({0, 3, 0}) == -2 && lake.depth({30, -1, 0}) == 0 && lake.surface({1, 7, 1}) == 1, "How deep it is");
    world.remove(wood);
    play(world, .1f);
    check(lake.inside().size() == 3, "What is gone is not in it");
}
void rivers() {
    World world(settings());
    Water river(world, {.minimum = {-1000, -5, -10}, .maximum = {1000, 0, 10}, .flow = {2, 0, 0}});
    const auto log = world.add(capsule(3, .3f), {.at = {0, 0, 0}, .turn = glm::angleAxis(1.5f, glm::vec3(1, 0, 0)), .material = Of::wood});
    play(world, 20);
    near(world.velocity(log).x, 1.7, .3, "A log goes with the river");
    const auto stone = world.add(ball(.5f), {.at = {0, 10, 0}, .material = Of::stone});
    int entered = 0;
    float speed = 0;
    for (int i = 0; i < 120; ++i) {
        world.update(sixtieth);
        for (const auto& splash : river.splashes())
            entered += splash.body == stone && splash.entered, speed = std::max(speed, splash.speed);
    }
    check(entered == 1, "One splash");
    near(speed, 13.6, .5, "As fast as it fell");
    world.velocity(log, {0, 12, 0});
    int left = 0;
    for (int i = 0; i < 60; ++i) {
        world.update(sixtieth);
        for (const auto& splash : river.splashes())
            left += splash.body == log && !splash.entered;
    }
    check(left == 1, "What jumps out says so once");
    river.flow({0, 0, 0});
    play(world, 30);
    near(world.velocity(log).x, 0, .1, "It stops with the river");
}
// A wave without a sine, so that all platforms draw the same one.
float swell(glm::vec2 at, double seconds) {
    double phase = double(at.x) * .05 + seconds * .2;
    phase -= std::floor(phase);
    const double way = phase < .5 ? phase * 4 - 1 : 3 - phase * 4; // From -1 to 1 and back.
    return float(way * (1.5 - .5 * way * way));                   // With round ends.
}
void waves() {
    World world(settings());
    Water sea(world, {.waves = swell});
    // A flat hull with a heavy keel.
    const auto ship = world.add(box({12, 3, 5}).balanced({0, -.8f, 0}), {.mass = 60000});
    const auto cork = world.add(ball(.2f), {.at = {30, 1, 0}, .material = Of::wood});
    play(world, 10);
    float lowest = 9, highest = -9, tilt = 0, apart = 0;
    for (int i = 0; i < 1200; ++i) {
        world.update(sixtieth);
        const auto pose = world.where(ship);
        lowest = std::min(lowest, pose.at.y), highest = std::max(highest, pose.at.y);
        tilt = std::max(tilt, 1 - (pose.turn * glm::vec3(0, 1, 0)).y);
        apart = std::max(apart, std::abs(world.where(cork).at.y - sea.surface(world.where(cork).at)));
    }
    check(highest - lowest > 1 && highest - lowest < 3, "A ship goes up and down: " + std::to_string(highest - lowest));
    check(tilt > .002f && tilt < .2f, "And pitches without turning over: " + std::to_string(tilt));
    check(apart < .3f, "A cork stays on the wave: " + std::to_string(apart));
    std::printf("  A ship in waves of 2 m moves by %.1f m and leans by %.0f degrees\n", double(highest - lowest), double(std::acos(1 - tilt)) * 57.3);
}
void boats() {
    World world(settings());
    Water sea(world, {.waves = swell});
    const auto boat = world.add(box({2, 1, 5}).balanced({0, -.3f, 0}), {.mass = 1500, .canSleep = false});
    const auto drive = [&](float seconds, float rudder) {
        for (int i = 0; i < int(seconds * 60 + .5f); ++i)
            world.update(sixtieth, [&](float tick) { // The propeller is at the back, and the rudder turns it.
                const auto at = world.exact(boat);
                const auto stern = at * glm::vec3(0, -.4f, -2.4f);
                if (sea.depth(stern) > 0)
                    world.push(boat, at.turn * glm::vec3(-rudder, 0, 1) * 5000.f * tick, stern);
            });
    };
    drive(15, 0);
    const auto ahead = world.velocity(boat);
    drive(3, .3f);
    const auto turned = world.exact(boat).turn * glm::vec3(0, 0, 1);
    check(ahead.z > 3 && ahead.z < 12 && std::abs(ahead.x) < .5f, "A boat drives ahead: " + std::to_string(ahead.z));
    check(turned.x > .3f && turned.z > -.9f, "And the rudder turns it: " + std::to_string(turned.x) + " " + std::to_string(turned.z));
    check((world.exact(boat).turn * glm::vec3(0, 1, 0)).y > .8f && sea.depth(world.exact(boat).at) < 1, "Upright and afloat");
    std::printf("  A boat of 1.5 t with 5 kN drives %.1f m/s\n", double(ahead.z));
}
void shifts() {
    World a(settings()), b(settings());
    Water seaA(a, {.waves = swell}), seaB(b, {.waves = swell});
    const auto one = a.add(box({2, 1, 2}), {.at = {3, 1, 0}, .material = Of::wood}), two = b.add(box({2, 1, 2}), {.at = {3, 1, 0}, .material = Of::wood});
    play(a, 5), play(b, 5);
    b.shift({2048, 0, -512});
    play(a, 5), play(b, 5);
    near(glm::distance(a.exact(one).at + glm::vec3(2048, 0, -512), b.exact(two).at), 0, .02, "Waves do not notice when the world moves");
    near(seaA.surface({3, 0, 0}), seaB.surface({2051, 0, -512}), 1e-3, "And are asked where they were");
}
void swims() {
    World world(settings());
    world.add(box({60, 1, 60}), {.at = {0, -5.5f, 0}, .motion = Motion::still});
    world.add(box({10, 5, 10}), {.at = {-10, -2.6f, 0}, .motion = Motion::still}); // The shore, 10 cm below the surface.
    Water lake(world, {.minimum = {-30, -5, -30}, .maximum = {30, 0, 30}});
    Character hero(world, {.at = {-8, -.1f, 0}});
    int splashes = 0;
    bool swam = false;
    for (int i = 0; i < 600; ++i) {
        const float depth = lake.depth(hero.exact());
        const bool deep = depth > 1.2f;
        swam |= deep;
        hero.fly(deep);
        hero.move(deep ? glm::vec3(2, std::clamp(depth - 1.4f, -1.f, 1.f) * 3, 0) : glm::vec3(3, 0, 0));
        world.update(sixtieth);
        for (const auto& splash : lake.splashes())
            splashes += splash.body == hero.body();
    }
    check(swam && hero.exact().x > 5, "Someone walks off the shore and swims");
    near(lake.depth(hero.exact()), 1.4, .15, "With the head above the water");
    check(splashes >= 1, "With a splash");
}
void refuses() {
    World world(settings());
    const auto refused = [&](const WaterSettings& wrong, const std::string& part) {
        try {
            const Water water(world, wrong);
        } catch (const std::invalid_argument& error) {
            return std::string(error.what()).contains(part);
        }
        return false;
    };
    constexpr float none = std::numeric_limits<float>::quiet_NaN();
    check(refused({.maximum = {0, -2000, 0}}, "minimum"), "Upside down");
    check(refused({.density = 0}, "density"), "Without weight");
    check(refused({.flow = {none, 0, 0}}, "flow") && refused({.drag = -1}, "drag"), "Without numbers");
    Water odd(world, {.waves = [](glm::vec2, double) { return std::numeric_limits<float>::quiet_NaN(); }});
    const auto crate = world.add(box({1, 1, 1}), {.at = {0, 0, 0}, .material = Of::wood});
    odd.level(-5000), odd.flow({none, 0, 0});
    play(world, 1);
    check(std::isfinite(world.exact(crate).at.y) && world.problems().size() == 2, "Waves that are no number do no harm");
    {
        std::optional<World> short_(std::in_place, settings());
        Water last(*short_);
        short_.reset();
        check(last.inside().empty() && last.seconds() == 0, "Water that outlives its world");
    }
}
std::uint64_t scene(bool back) {
    World world(settings());
    Water sea(world, {.flow = {.5f, 0, 0}, .waves = swell});
    std::vector<Body> all;
    for (int i = 0; i < 60; ++i)
        all.push_back(world.add(i % 3 ? box({.8f, .5f, 1.1f}) : ball(.4f), {.at = {float(i % 8) * 1.2f, 1 + float(i / 8) * .8f, float(i % 5)}, .material = i % 4 ? Of::wood : Of::foam}));
    play(world, 2);
    const auto save = world.save();
    if (back) {
        sea.level(3), sea.flow({});
        play(world, 2);
        check(world.load(save) && sea.settings().maximum.y == 0 && sea.settings().flow.x == .5f, "The water goes back too");
    }
    play(world, 5);
    std::uint64_t sum = 14695981039346656037u;
    for (const auto body : all)
        for (const float value : {world.exact(body).at.x, world.exact(body).at.y, world.exact(body).at.z, world.velocity(body).x, world.spin(body).y})
            sum = (sum ^ std::bit_cast<std::uint32_t>(value)) * 1099511628211u;
    return sum;
}
void sameness() {
    const auto sum = scene(false);
    check(scene(true) == sum, "After a load it goes on the same");
    constexpr std::uint64_t everywhere = 8782515948166892839u;
    check(sum == everywhere, "The result is " + std::to_string(sum) + ". Every platform has " + std::to_string(everywhere));
}
void times() {
    for (const bool waving : {false, true})
        for (const int count : {100, 1000}) {
            double with = 0, without = 0;
            for (const bool wet : {false, true}) {
                World world({.gravity = wet ? glm::vec3(0, -9.81f, 0) : glm::vec3(0), .threads = 0}); // Both hang free.
                std::optional<Water> sea;
                if (wet)
                    sea.emplace(world, waving ? WaterSettings{.waves = swell} : WaterSettings{});
                for (int i = 0; i < count; ++i)
                    world.add(box({1, 1, 1}), {.at = {float(i % 32) * 2, 0, float(i / 32) * 2}, .mass = 600, .canSleep = false});
                play(world, 2);
                double best = 1e9;
                for (int i = 0; i < 240; ++i) {
                    const auto start = std::chrono::steady_clock::now();
                    world.update(sixtieth);
                    best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
                }
                (wet ? with : without) = best;
            }
            std::printf("%d crates that float%s: %.3f ms a step more than without water\n", count, waving ? " on waves" : "", with - without);
        }
}
} // namespace

int main(int count, char** arguments) {
    if (count > 1 && std::string(arguments[1]) == "--time")
        return times(), 0;
    for (const auto test : {floats, rivers, waves, boats, shifts, swims, refuses, sameness})
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string("Stopped with ") + error.what());
        }
    if (!failures)
        std::puts("Water: all checks passed");
    return failures ? 1 : 0;
}
