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

using namespace raysynapse::physics;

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
// Depth at which a ball with this fraction of the density of water floats.
double draught(double radius, double part) {
    double low = 0, high = 2 * radius;
    for (int i = 0; i < 60; ++i) {
        const double middle = (low + high) / 2;
        (middle * middle * (3 * radius - middle) < 4 * radius * radius * radius * part ? low : high) = middle;
    }
    return low;
}
// Light bodies settle at the draught of Archimedes' principle at every length of a step.
void lights() {
    struct Light {
        std::string name;
        Shape shape;
        double high, volume, ratio, under; // `ratio` is the density of water divided by that of the body.
    };
    const auto round = [](float radius, double ratio) {
        return Light{"A ball of " + std::to_string(radius) + " m", ball(radius), 2 * double(radius), 4.18879 * std::pow(double(radius), 3), ratio, draught(double(radius), 1 / ratio)};
    };
    for (const auto& one : {round(.4f, 335), round(.05f, 50), round(.01f, 50), round(.05f, 5000), Light{"A raft", box({4, .5f, 4}), .5, 8, 335, .5 / 335},
                            Light{"A thin plate", box({1, .02f, 1}), .02, .02, 5000, .02 / 5000}})
        for (const float tick : {1.f / 20, sixtieth, 1.f / 120}) {
            World world({.tick = tick});
            const Water lake(world);
            const float start = .3f + float(one.high / 2);
            const auto body = world.add(one.shape, {.at = {0, start, 0}, .mass = float(1000 * one.volume / one.ratio), .canSleep = false});
            float highest = -1, late = 0;
            const int steps = int(5 / tick + .5f);
            for (int i = 0; i < steps; ++i) {
                world.update(tick);
                highest = std::max(highest, world.exact(body).at.y);
                if (i > steps * 4 / 5)
                    late = std::max(late, glm::length(world.velocity(body)));
            }
            const auto how = one.name + " at " + std::to_string(int(1 / tick + .5f)) + " steps a second";
            near(one.high / 2 - world.exact(body).at.y, one.under, std::max(.05 * one.under, 1e-5), how + " floats at its draught");
            check(highest <= start, how + " does not gain height: " + std::to_string(highest));
            check(late < .01f, how + " is calm after four seconds: " + std::to_string(late));
        }
}
void loads() {
    // A light raft with a heavy box on it.
    for (const float tick : {1.f / 20, sixtieth, 1.f / 120}) {
        World world({.tick = tick});
        const Water lake(world);
        const auto raft = world.add(box({4, .5f, 4}), {.at = {0, .3f, 0}, .mass = 24, .canSleep = false});
        world.add(box({1, .5f, 1}), {.at = {0, .8f, 0}, .mass = 1000, .canSleep = false});
        for (int i = 0; i < int(8 / tick); ++i)
            world.update(tick);
        near(.25 - world.exact(raft).at.y, 1.024 / 16, .004, "A raft carries a ton at the draught of both");
    }
    // The whole volume of a round shape counts, and no more.
    World world({.materials = {{.id = Of::stone, .density = 1200}}});
    const Water lake(world);
    const auto drum = world.add(cylinder(1, .5f), {.at = {0, -1, 0}, .material = Of::stone}), pill = world.add(capsule(2, .5f), {.at = {5, -1, 0}, .material = Of::stone});
    play(world, 5);
    check(world.exact(drum).at.y < -3 && world.exact(pill).at.y < -3, "Round bodies that are heavier than water sink: " + std::to_string(world.exact(drum).at.y) + " " + std::to_string(world.exact(pill).at.y));
    // Drag slows a light body down and never turns it around.
    const auto thrown = world.add(ball(.4f), {.at = {10, -5, 0}, .mass = .8f, .velocity = {200, 0, 0}});
    float before = 200, least = 200;
    bool slower = true;
    for (int i = 0; i < 30; ++i) {
        world.update(sixtieth);
        const float now = world.velocity(thrown).x;
        slower &= now <= before, least = std::min(least, now), before = now;
    }
    check(slower && least >= 0 && before < 5, "Drag stops a light ball without an overshoot: " + std::to_string(least));
    // A wheel on an axle.
    World mill({.materials = {{.id = Of::wood, .density = 600}}});
    const Water river(mill, {.flow = {2, 0, 0}});
    const auto wheel = mill.add(cylinder(.5f, 1), {.turn = glm::angleAxis(1.570796f, glm::vec3(1, 0, 0)), .material = Of::wood, .moves = glm::bvec3(false), .turns = glm::bvec3(false, false, true)});
    play(mill, 10);
    const auto spin = mill.spin(wheel).z;
    play(mill, 2);
    near(mill.spin(wheel).z, double(spin), .01, "It turns evenly");
    check(std::isfinite(spin) && spin > .2f && glm::length(mill.exact(wheel).at) < 1e-4f, "A river turns a mill wheel: " + std::to_string(spin));
}
// A steady force drives a light raft at the speed where the quadratic drag equals it, at every length of a step.
void rows() {
    for (const float tick : {1.f / 20, sixtieth, 1.f / 120}) {
        World world({.tick = tick});
        const Water lake(world);
        const auto raft = world.add(box({4, .5f, 4}), {.at = {0, .2485f, 0}, .mass = 24, .drag = 0, .canSleep = false});
        for (int i = 0; i < int(30 / tick); ++i)
            world.update(tick, [&](float) { world.force(raft, {12, 0, 0}); });
        const double area = 4 * 24 / 16000.; // Of the submerged front, m^2.
        near(world.velocity(raft).x, std::sqrt(2 * 12 / (1000 * .5 * area)), .05, "A force of 12 N moves a raft at " + std::to_string(int(1 / tick + .5f)) + " steps a second");

        // The same under water, where the drag of a step is much larger than the mass.
        World deep({.gravity = {0, 0, 0}, .tick = tick});
        const Water sea(deep);
        const auto balloon = deep.add(ball(.4f), {.at = {0, -5, 0}, .mass = .8f, .drag = 0, .canSleep = false});
        for (int i = 0; i < int(5 / tick); ++i)
            deep.update(tick, [&](float) { deep.force(balloon, {100, 0, 0}); });
        near(deep.velocity(balloon).x, std::sqrt(2 * 100 / (1000 * .5 * .64)), .01, "A force of 100 N moves a balloon at " + std::to_string(int(1 / tick + .5f)) + " steps a second");
    }
}
void oddities() {
    for (const float tick : {1.f / 20, sixtieth}) {
        World world({.tick = tick});
        const Water lake(world);
        // Only the vertical axis is free, and it is none of the principal axes of the rod.
        const auto rod = world.add(box({5, .1f, .1f}), {.turn = glm::angleAxis(.785398f, glm::vec3(0, 0, 1)), .mass = 1, .spin = {0, .01f, 0}, .canSleep = false, .turns = glm::bvec3(false, true, false)});
        // The waterline of a plate with a keel is much larger than its submerged volume over its depth.
        const auto plate = world.add(compound({{box({4, .1f, 4}), {}}, {box({.1f, 2, .1f}), {{0, -1.05f, 0}}}}), {.at = {10, .113f, 0}, .turn = glm::angleAxis(.02f, glm::normalize(glm::vec3(1, 0, .2f))), .mass = 32.4f, .canSleep = false});
        float fastest = 0, late = 0;
        const int steps = int(10 / tick);
        for (int i = 0; i < steps; ++i) {
            world.update(tick);
            fastest = std::max(fastest, glm::length(world.spin(rod)));
            if (i > steps * 4 / 5)
                late = std::max(late, glm::length(world.velocity(plate)));
        }
        const auto how = " at " + std::to_string(int(1 / tick + .5f)) + " steps a second: ";
        check(fastest < .02f, "A rod with locked axes does not gain spin" + how + std::to_string(fastest));
        check(late < .05f, "A plate with a keel comes to rest" + how + std::to_string(late));
        near(world.exact(plate).at.y, .05 - (.0324 - .02) / 16, .005, "And floats at its draught" + how);
    }
}
// The water does not hold a round shape at any angle around its axis.
void rolls() {
    World world(settings());
    const Water lake(world);
    const auto lying = [](float angle, float tilt) { // The axis of the shape is along x, and one end is higher by the tilt.
        return glm::angleAxis(tilt, glm::vec3(0, 0, 1)) * glm::angleAxis(angle, glm::vec3(1, 0, 0)) * glm::angleAxis(1.570796f, glm::vec3(0, 0, 1));
    };
    std::vector<Body> logs;
    const auto lay = [&](const Shape& shape, float angle, float tilt) {
        logs.push_back(world.add(shape, {.at = {0, 0, 2 * float(logs.size())}, .turn = lying(angle, tilt), .material = Of::wood, .canSleep = false}));
    };
    for (const float angle : {0.f, .5f, .785398f})
        for (const float tilt : {0.f, .3f})
            lay(capsule(3, .3f), angle, tilt);
    const glm::vec3 heavy(-.05f, 0, 0); // Below the axis at an angle of 0.
    lay(capsule(3, .3f).balanced(heavy), .5f, 0);
    play(world, 10);
    for (const auto log : logs) {
        near(world.exact(log).at.y, .3 - .6 * .6, 1e-3, "A log floats at its draught at every angle");
        check(std::abs(world.spin(log).x) < 1e-3f, "And does not roll on: " + std::to_string(world.spin(log).x));
    }
    near((world.exact(logs.back()).turn * heavy).y, -.05, 1e-3, "The heavy side of a log turns down");

    // At 45 degrees the world bounds of this cylinder reach 2 cm below it. The body is turned, or the shape inside it.
    for (const bool inside : {false, true}) {
        World pond({.tick = 1.f / 20});
        const Water calm(pond);
        const auto reed = pond.add(inside ? cylinder(1, .05f).moved({.turn = lying(.785398f, 0)}) : cylinder(1, .05f),
                                   {.at = {0, .3f, 0}, .turn = inside ? glm::quat(1, 0, 0, 0) : lying(.785398f, 0), .mass = 20 * 3.14159f * .05f * .05f, .canSleep = false});
        float late = 0;
        for (int i = 0; i < 100; ++i) {
            pond.update(1.f / 20);
            if (i >= 80)
                late = std::max(late, glm::length(pond.velocity(reed)));
        }
        const std::string what = inside ? "A thin light cylinder with a turned shape" : "A thin light cylinder";
        check(late < .01f, what + " is calm after four seconds: " + std::to_string(late));
        near(pond.exact(reed).at.y, .05 - .02 * .1, 1e-4, what + " floats at its draught");
    }
}
void tides() {
    World world(settings());
    const Water sea(world, {.waves = [](glm::vec2, double) { return 80.f; }});
    const auto raft = world.add(box({2, .5f, 2}), {.at = {0, 76, 0}, .material = Of::wood});
    play(world, 10);
    near(world.exact(raft).at.y, 80 + .25 - .3, .02, "Waves of any height carry what floats");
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
    constexpr std::uint64_t everywhere = 6914814087428354080u;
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
    for (const auto test : {floats, lights, loads, rows, oddities, rolls, rivers, waves, tides, boats, shifts, swims, refuses, sameness})
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string("Stopped with ") + error.what());
        }
    if (!failures)
        std::puts("Water: all checks passed");
    return failures ? 1 : 0;
}
