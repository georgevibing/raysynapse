// Headless tests. The same checks run on Windows, Linux, macOS and WebAssembly. The last ones compare a complete run
// with a fixed checksum.
#include "../render/debug.hpp"
#include "character.hpp"
#include "physics.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>
#if !defined(__EMSCRIPTEN__)
#include <atomic>
#include <thread>
#endif
#if defined(__EMSCRIPTEN__) || defined(__linux__)
#include <malloc.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef near
#undef far
#endif

namespace {
using namespace raysynapse::physics;
using glm::vec3, glm::quat;

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
void near(double value, double expected, double within, const std::string& label) {
    check(std::abs(value - expected) <= within, label + ": " + std::to_string(value) + ", expected " + std::to_string(expected));
}
void refuses(const std::function<void()>& call, const std::string& part, const std::string& label) {
    try {
        call();
    } catch (const std::exception& error) {
        return check(std::string(error.what()).contains(part), label + " says \"" + error.what() + "\"");
    }
    check(false, label + " is accepted");
}
float length(vec3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}
quat around(vec3 axis, float angle) {
    return {std::cos(angle / 2), axis * std::sin(angle / 2)};
}
constexpr float frame = 1.f / 60;
constexpr float nan = std::numeric_limits<float>::quiet_NaN();

enum class Stuff { stone, ice, rubber, wood };
enum class In { world, players, debris, ghosts };
Settings rules() {
    return {.materials = {{.id = Stuff::stone, .name = "stone", .friction = .8f, .density = 2500},
                          {.id = Stuff::ice, .name = "ice", .friction = 0},
                          {.id = Stuff::rubber, .name = "rubber", .friction = 1, .bounce = .8f},
                          {.id = Stuff::wood, .name = "wood", .friction = .5f, .density = 600}},
            .layers = {{.id = In::world, .name = "world"},
                       {.id = In::players, .name = "players"},
                       {.id = In::debris, .name = "debris", .ignores = {In::players, In::debris}},
                       {.id = In::ghosts, .name = "ghosts", .ignores = {In::world}}},
            .bodies = 8192};
}
Body floor(World& world, float size = 200) {
    return world.add(box({size, 1, size}), {.at = {0, -.5f, 0}, .motion = Motion::still});
}
void run(World& world, float seconds) {
    for (int i = 0; i < int(seconds / frame + .5f); ++i)
        world.update(frame);
}

void shapes() {
    near(box({1, 2, 3}).volume(), 6, .05, "The volume of a box");
    near(ball(1).volume(), 4.18879, 1e-3, "The volume of a ball");
    near(capsule(2, .5f).maximum().y, 1, 1e-4, "A capsule is as high as its height with the round ends");
    near(cylinder(2, .5f).volume(), 1.5708, 1e-2, "The volume of a cylinder");
    near(capsule(1, .5f).volume(), .523599, 1e-3, "A capsule as high as it is wide is a ball");
    const vec3 corners[]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {.1f, .1f, .1f}};
    near(hull(corners).volume(), 1. / 6, 5e-3, "The volume of a hull");
    std::vector<vec3> cloud;
    for (int i = 0; i < 2000; ++i) {
        const float a = float(i) * 2.399963f, y = 1 - 2 * (float(i) + .5f) / 2000, r = std::sqrt(1 - y * y);
        cloud.push_back({r * std::cos(a), y, r * std::sin(a)});
    }
    near(hull(cloud).volume(), 4.18879, .2, "A hull of many points keeps its size");
    const std::uint32_t quad[]{0, 2, 1, 0, 1, 3};
    const auto surface = mesh(corners, quad);
    check(!surface.solid() && surface.triangles() == 2 && surface.volume() == 0, "A mesh is a surface with its triangles");
    const auto table = compound({{box({2, .1f, 1}), {{0, 1, 0}}}, {box({.1f, 1, .1f}), {{.9f, .5f, 0}}}, {box({.1f, 1, .1f}), {{-.9f, .5f, 0}}}});
    check(table.solid(), "A compound of solids is one");
    near(table.minimum().y, 0, .02, "The box around a compound");
    near(box({1, 1, 1}).scaled({2, 3, 4}).volume(), 24, .2, "A scaled box");
    near(box({1, 1, 1}).moved({{5, 0, 0}}).minimum().x, 4.5, 1e-3, "A moved box");
    check(Shape{} == Shape{} && !Shape{}, "An empty shape");

    refuses([] { (void)box({1, 0, 1}); }, "box", "A flat box");
    refuses([] { (void)box({1, nan, 1}); }, "box", "A box without a size");
    refuses([] { (void)ball(-1); }, "ball", "A ball of negative size");
    refuses([] { (void)capsule(.5f, .5f); }, "capsule", "A capsule lower than wide");
    refuses([] { (void)cylinder(1, 0); }, "cylinder", "A cylinder without a radius");
    refuses([] { const vec3 flat[]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}; (void)hull(flat); }, "hull", "A flat hull");
    refuses([] { (void)hull({}); }, "hull", "A hull of nothing");
    refuses([] { const vec3 bad[]{{0, 0, 0}, {nan, 0, 0}, {0, 1, 0}, {1, 1, 1}}; (void)hull(bad); }, "hull", "A hull with a point that is no number");
    refuses([&] { const std::uint32_t wrong[]{0, 1, 99}; (void)mesh(corners, wrong); }, "99", "A mesh with an index too far");
    refuses([&] { const std::uint32_t two[]{0, 1}; (void)mesh(corners, two); }, "three", "A mesh with two indices");
    refuses([&] { const Id one[]{Stuff::ice}; (void)mesh(corners, quad, one); }, "material", "A mesh with too few materials");
    refuses([] { const float four[4]{}; (void)heights(four, 3, 3, 1); }, "3 columns", "Heights with too few samples");
    refuses([] { (void)compound({}); }, "compound", "An empty compound");
    refuses([] { (void)compound({{Shape{}}}); }, "compound", "A compound with an empty shape");
    refuses([] { (void)capsule(2, .5f).scaled({1, 2, 1}); }, "scale", "A capsule scaled to an egg");
    refuses([] { (void)box({1, 1, 1}).scaled({1, 0, 1}); }, "scale", "A scale of zero");
}

void refusals() {
    refuses([] { World world({.tick = 0}); }, "tick", "A step without length");
    refuses([] { World world({.bodies = 0}); }, "bodies", "A world without room");
    refuses([] { World world({.materials = {{.id = Stuff::ice, .friction = -1}}}); }, "friction", "Negative friction");
    refuses([] { World world({.materials = {{.id = Stuff::ice}, {.id = Stuff::ice}}}); }, "Two materials", "A material twice");
    refuses([] { World world({.layers = {{.id = Id(32)}}}); }, "31", "A layer too far");
    refuses([] { World world({.layers = {{.id = In::world, .name = "world", .ignores = {In::debris}}}}); }, "world", "A layer that ignores an unknown one");
    refuses([] { World world({.gravity = {0, nan, 0}}); }, "gravity", "Gravity that is no number");
    refuses([] { World world({.hitSpeed = -1}); }, "Settings::hitSpeed is -1", "A negative speed of a hit");
    refuses([] { World world({.scale = 0}); }, "Settings::scale is 0", "Bodies without a size");

    World world(rules());
    const vec3 corners[]{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    const std::uint32_t one[]{0, 2, 1};
    refuses([&] { world.add(Shape{}); }, "no shape", "A body without a shape");
    refuses([&] { world.add(mesh(corners, one)); }, "mesh", "A mesh that falls");
    refuses([&] { world.add(ball(1), {.at = {nan, 0, 0}}); }, "position", "A body nowhere");
    refuses([&] { world.add(ball(1), {.turn = {0, 0, 0, 0}}); }, "rotation", "A body without a direction");
    refuses([&] { world.add(ball(1), {.mass = -1}); }, "mass", "A negative mass");
    refuses([&] { world.add(ball(1), {.drag = -1}); }, "drag", "A negative drag");
    refuses([&] { world.add(ball(1), {.moves = glm::bvec3(false), .turns = glm::bvec3(false)}); }, "still", "A body that cannot move");
    check(world.stats().bodies == 0, "A refused body leaves nothing behind");

    World small({.bodies = 2});
    const auto first = small.add(ball(1));
    small.add(ball(1), {.at = {5, 0, 0}});
    refuses([&] { small.add(ball(1)); }, "Settings::bodies", "One body too many");
    small.remove(first);
    check(bool(small.add(ball(1))), "A place that is free again takes a new body");
    check(!small.alive(first) && !small.push(first, {1, 0, 0}) && !small.remove(first) && small.where(first) == Pose{}, "A body that is gone does nothing");
    check(!world.alive(first) && !world.velocity(first, {1, 0, 0}), "A body of another world does nothing");

    const auto crate = world.add(box({1, 1, 1}));
    check(!world.velocity(crate, {nan, 0, 0}) && !world.place(crate, {{0, INFINITY, 0}}), "Values that are no numbers are refused");
    check(world.problems().size() == 2, "Each problem is told once");
    world.velocity(crate, {nan, 0, 0});
    check(world.problems().size() == 2, "The same problem is not told twice");
    check(!world.drive(crate, {}), "drive() is for driven bodies");
    const auto ground = floor(world);
    refuses([&] { world.join(crate, crate, Weld{}); }, "itself", "A joint with itself");
    refuses([&] { world.join(ground, {}, Pin{}); }, "moving", "A joint of two that never move");
    refuses([&] { world.join(crate, {}, Hinge{.axis = {0, 0, 0}}); }, "hinge", "A hinge without an axis");
    refuses([&] { world.join(crate, ground, Hinge{.lowest = 1, .highest = 2}); }, "0", "A hinge that starts outside of its limits");
    refuses([&] { world.join(crate, first, Weld{}); }, "two bodies", "A joint with a body of another world");
    refuses([&] { Character hero(world, {.height = .3f}); }, "height", "A character lower than wide");
    refuses([&] { Character hero(world, {.slope = 2}); }, "slope", "A character that walks up walls");
    check(world.material("ice") == Id(Stuff::ice) && world.layer("debris") == Id(In::debris) && !world.material("mud"), "Materials and layers by name");
}

void falling() {
    World world(rules());
    floor(world);
    const auto crate = world.add(box({1, 1, 1}), {.at = {0, 5, 0}, .tag = 7});
    near(world.mass(crate), 2500, 5, "A crate of stone weighs what its material says");
    near(world.mass(world.add(ball(.5f), {.at = {9, 1, 0}, .mass = 3})), 3, 1e-3, "A mass that was given");
    // Free fall: half of g t squared.
    run(world, .5f);
    near(world.exact(crate).at.y, 5 - .5 * 9.81 * .25, .08, "How far a crate falls in half a second");
    bool told = false;
    std::vector<Contact> hits;
    for (int i = 0; i < 180; ++i) {
        world.update(frame);
        for (const auto& contact : world.contacts())
            hits.push_back(contact);
        for (const auto& moved : world.moved())
            told |= moved.tag == 7;
    }
    near(world.where(crate).at.y, .5, .025, "A crate rests on the ground");
    check(!world.awake(crate), "A crate that rests sleeps");
    check(world.moved().empty(), "Nobody moves any more");
    check(told, "moved() names the bodies that move");
    const auto first = std::ranges::find_if(hits, [](const Contact& c) { return c.type == Contact::Type::began && (c.tagA == 7 || c.tagB == 7); });
    check(first != hits.end(), "The crate hit the ground");
    if (first != hits.end()) {
        const auto& hit = *first;
        near(hit.speed, std::sqrt(2 * 9.81 * 4.5), .4, "How fast it hit");
        near(hit.impulse, 2500 * std::sqrt(2 * 9.81 * 4.5), 4000, "How hard it hit");
        near(std::abs(hit.normal.y), 1, 1e-3, "The way it hit");
        near(hit.at.y, 0, .1, "Where it hit");
    }
    // Between two steps the place is smooth.
    const auto drop = world.add(ball(.25f), {.at = {5, 50, 0}, .drag = 0});
    float last = 50, worst = 0, speed = 0;
    for (int i = 0; i < 200; ++i) {
        world.update(1.f / 144);
        const float now = world.where(drop).at.y, fallen = last - now;
        if (i > 20)
            worst = std::max(worst, std::abs(fallen - speed));
        speed = fallen;
        last = now;
    }
    check(worst < .0025f, "A fall is smooth at 144 frames a second, the largest jump is " + std::to_string(worst));
    // At any frame rate it takes the same steps.
    World slow(rules()), fast(rules());
    const auto a = slow.add(ball(1)), b = fast.add(ball(1));
    for (int i = 0; i < 30; ++i)
        slow.update(1.f / 30);
    for (int i = 0; i < 240; ++i)
        fast.update(1.f / 240);
    check(slow.steps() == 60 && fast.steps() == 60, "A second has 60 steps at 30 and at 240 frames a second");
    check(slow.exact(a) == fast.exact(b), "And both end at the same place");
    slow.update(10);
    check(slow.stats().steps == 4, "A long pause takes only a few steps");
    slow.update(frame);
    check(slow.stats().steps == 1, "And does not come back later");
    slow.update(nan);
    slow.update(-1);
    check(slow.stats().steps == 0 && !slow.problems().empty(), "A time that is no number is refused");
}

void motions() {
    World world(rules());
    floor(world);
    // A lift carries what stands on it, and is exactly where it should be.
    const auto lift = world.add(box({3, .5f, 3}), {.at = {0, .25f, 0}, .motion = Motion::driven});
    const auto rider = world.add(box({1, 1, 1}), {.at = {0, 1, 0}});
    for (int i = 1; i <= 120; ++i) {
        world.drive(lift, {{float(i) * .02f, .25f + float(i) * .02f, 0}});
        world.update(frame);
    }
    near(world.exact(lift).at.y, 2.65, 1e-3, "A lift is where it was sent");
    near(world.exact(rider).at.x, 2.4, .1, "Who stands on it came along");
    near(world.exact(rider).at.y, 3.4, .05, "And stands on it still");
    // It stops when nobody drives it.
    run(world, .5f);
    near(world.exact(lift).at.y, 2.65, 1e-3, "A lift stops when nobody drives it");
    check(length(world.velocity(lift)) < 1e-5f, "And has no speed");
    // Two steps in one update share the way.
    World two(rules());
    const auto door = two.add(box({1, 1, 1}), {.motion = Motion::driven});
    float most = 0;
    for (int i = 1; i <= 30; ++i) {
        two.drive(door, {{float(i) * .1f, 0, 0}});
        two.update(1.f / 30, [&](float) { most = std::max(most, length(two.velocity(door))); });
    }
    near(two.exact(door).at.x, 3, 1e-4, "Two steps in a frame reach the goal");
    near(most, 3, .01, "With one speed");
    // A fixed axis, a belt, ice, bounce and no gravity.
    World flat(rules());
    flat.add(box({200, 1, 200}), {.at = {0, -.5f, 0}, .motion = Motion::still, .material = Stuff::ice});
    const auto rail = flat.add(box({1, 1, 1}), {.at = {0, .5f, 0}, .material = Stuff::ice, .moves = {true, false, false}, .turns = glm::bvec3(false)});
    flat.push(rail, vec3(5000, 5000, 5000));
    run(flat, 1);
    near(flat.exact(rail).at.y, .5, 1e-3, "A locked axis stays");
    near(flat.exact(rail).at.z, 0, 1e-3, "Another locked axis stays");
    near(flat.exact(rail).at.x, 4.9, .1, "The free one moves");
    const auto belt = flat.add(box({40, 1, 4}), {.at = {0, 5, 30}, .motion = Motion::still, .belt = {2, 0, 0}});
    const auto parcel = flat.add(box({1, 1, 1}), {.at = {-15, 6, 30}});
    run(flat, 3);
    near(flat.velocity(parcel).x, 2, .1, "A belt carries a parcel");
    flat.belt(belt, {0, 0, 0});
    run(flat, 1);
    near(flat.velocity(parcel).x, 0, .05, "A belt that stands holds it");
    const auto jumper = flat.add(ball(.5f), {.at = {0, 3, -30}, .material = Stuff::rubber});
    float top = 0;
    for (int i = 0; i < 90; ++i) {
        flat.update(frame);
        if (i > 50)
            top = std::max(top, flat.exact(jumper).at.y);
    }
    near(top, .5 + 2.5 * .64, .3, "Rubber bounces to 0.8 squared of its height");
    const auto balloon = flat.add(ball(.5f), {.at = {50, 3, 0}, .gravity = 0});
    run(flat, 1);
    near(flat.exact(balloon).at.y, 3, 1e-4, "Without gravity it stays");
    flat.gravity(balloon, -1);
    run(flat, 1);
    check(flat.exact(balloon).at.y > 6, "With the opposite it rises");
    // Bodies change what they are.
    const auto block = flat.add(box({1, 1, 1}), {.at = {0, 10, 0}, .motion = Motion::still});
    run(flat, .5f);
    near(flat.exact(block).at.y, 10, 0, "A still body hangs in the air");
    check(flat.motion(block, Motion::moving), "It can fall from now on");
    run(flat, 3);
    near(flat.exact(block).at.y, .5, .03, "And falls");
    check(flat.shape(block, box({2, 2, 2})), "It grows");
    run(flat, 2);
    near(flat.exact(block).at.y, 1, .06, "And stands on its new shape");
    flat.gravity({0, 0, 0});
    flat.push(block, {0, 2500, 0});
    run(flat, 1);
    check(flat.exact(block).at.y > 1.5f, "In a world without gravity a push lasts");
}

void walls() {
    // No body passes through a thin floor at any speed.
    World world(rules());
    world.add(box({60, .01f, 60}), {.at = {0, -.005f, 0}, .motion = Motion::still});
    const vec3 corners[]{{100, 0, -30}, {160, 0, -30}, {160, 0, 30}, {100, 0, 30}};
    const std::uint32_t both[]{0, 2, 1, 0, 3, 2};
    world.add(mesh(corners, both), {.motion = Motion::still});
    std::vector<float> level(64 * 64, 0.f);
    world.add(heights(level, 64, 64, 1), {.at = {200, 0, -32}, .motion = Motion::still});
    const vec3 points[]{{-.2f, -.2f, -.2f}, {.3f, -.1f, 0}, {0, .3f, .1f}, {-.1f, 0, .3f}, {.1f, .1f, -.3f}};
    const Shape kinds[]{ball(.05f), box({.2f, .3f, .1f}), capsule(.6f, .1f), hull(points), cylinder(.1f, .2f),
                        compound({{box({.4f, .1f, .1f}), {}}, {ball(.1f), {{.2f, .1f, 0}}}})};
    std::vector<Body> all;
    for (int place = 0; place < 3; ++place)
        for (int i = 0; i < 300; ++i) {
            const float x = float(i % 20) - 10 + (place == 0 ? 0 : place == 1 ? 130.f : 232.f), z = float(i / 20) - 7;
            const quat turn(1, float(i % 7) - 3, float(i % 5) - 2, float(i % 3) - 1);
            all.push_back(world.add(kinds[i % 6], {.at = {x, 20 + float(i % 7), z}, .turn = turn, .velocity = {0, -30.f - float(i), 0}, .spin = {float(i % 5) * 5, 20, 10}, .group = 1}));
        }
    std::vector<bool> over(all.size(), true); // Some bounce until they are beside the floor.
    int fallen = 0;
    for (int step = 0; step < 240; ++step) {
        world.update(frame);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto at = world.centre(all[i]);
            const float x = at.x - (i < 300 ? 0 : i < 600 ? 130.f : 231.5f);
            if (over[i] && at.y < -.05f)
                ++fallen;
            over[i] = over[i] && at.y >= -.05f && std::abs(x) < 30 && std::abs(at.z) < 30;
        }
    }
    check(fallen == 0, std::to_string(fallen) + " of 900 fast bodies fell through a thin floor");
    // A bullet stops at a thin wall.
    const auto wall = world.add(box({.02f, 4, 4}), {.at = {20, 12, 0}, .motion = Motion::still});
    const auto bullet = world.add(ball(.02f), {.at = {0, 12, 0}, .velocity = {900, 0, 0}, .gravity = 0});
    run(world, .5f);
    check(world.exact(bullet).at.x < 20, "A bullet of 900 metres a second stops at a wall of 2 centimetres");
    (void)wall;
    // And a ball rolls over the edges between triangles without a hop.
    World rolling(rules());
    std::vector<vec3> grid;
    std::vector<std::uint32_t> triangles;
    for (int z = 0; z <= 4; ++z)
        for (int x = 0; x <= 40; ++x)
            grid.push_back({float(x), 0, float(z) - 2});
    for (std::uint32_t z = 0; z < 4; ++z)
        for (std::uint32_t x = 0; x < 40; ++x) {
            const auto at = z * 41 + x;
            triangles.insert(triangles.end(), {at, at + 41, at + 1, at + 1, at + 41, at + 42});
        }
    rolling.add(mesh(grid, triangles), {.motion = Motion::still, .material = Stuff::ice});
    const auto puck = rolling.add(box({.5f, .2f, .5f}), {.at = {2, .1f, .1f}, .material = Stuff::ice, .velocity = {10, 0, 0}, .drag = 0});
    float hop = 0;
    for (int i = 0; i < 150; ++i) {
        rolling.update(frame);
        hop = std::max(hop, std::abs(rolling.exact(puck).at.y - .1f));
    }
    check(hop < .03f, "A box slides over the edges of triangles without a hop, the highest is " + std::to_string(hop));
    near(rolling.velocity(puck).x, 10, .2, "And keeps its speed");
}

void stacks() {
    const auto tower = [](World& world, bool sleeps) {
        floor(world);
        std::vector<Body> all;
        for (int i = 0; i < 10; ++i)
            all.push_back(world.add(box({1, 1, 1}), {.at = {0, .5f + float(i), 0}, .canSleep = sleeps}));
        run(world, 60);
        float away = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto pose = world.exact(all[i]);
            away = std::max({away, std::abs(pose.at.x), std::abs(pose.at.z)});
            near(pose.at.y, .5 + double(i), .06, "Box " + std::to_string(i) + " of a tower stays at its height");
        }
        return std::pair(all, away);
    };
    World world(rules()), restless(rules());
    const auto [still, moved] = tower(world, true);
    check(moved < .02f && world.stats().awake == 0, "A tower of ten stands still for a minute, a box moved " + std::to_string(moved));
    // The stack stays upright without sleeping.
    check(tower(restless, false).second < .25f, "A tower that may not sleep stands too");
    // It collapses without the lowest crate.
    world.remove(still[0]);
    run(world, 1);
    near(world.exact(still[1]).at.y, .5, .1, "Without the lowest the next one lies on the ground");
    // A body that falls asleep in a trigger stays inside.
    World plate(rules());
    floor(plate);
    const auto zone = plate.add(box({4, 4, 4}), {.motion = Motion::still, .trigger = true});
    const auto weight = plate.add(box({1, 1, 1}), {.at = {0, 3, 0}});
    int in = 0, out = 0, began = 0, ended = 0;
    const auto listen = [&](float seconds) {
        for (int i = 0; i < int(seconds * 60); ++i) {
            plate.update(frame);
            for (const auto& visit : plate.visits())
                ++(visit.entered ? in : out);
            for (const auto& contact : plate.contacts())
                began += contact.type == Contact::Type::began, ended += contact.type == Contact::Type::ended;
        }
    };
    listen(4);
    check(!plate.awake(weight) && in == 1 && out == 0 && plate.inside(zone).size() == 1, "It went in once and stays inside while it sleeps");
    check(began == 1 && ended == 0 && plate.touching(weight).size() == 2, "And it still touches the floor");
    plate.wake(weight);
    listen(2);
    check(in == 1 && out == 0 && began == 1 && ended == 0, "Nothing happened when it woke up and slept again");
    plate.place(weight, {{9, .5f, 0}});
    plate.sleep(weight);
    listen(.1f);
    check(out == 1 && plate.inside(zone).empty(), "Placed somewhere else it left, also when it sleeps there");
    plate.place(weight, {{0, .5f, 0}});
    listen(3);
    plate.push(weight, {0, 20000, 0});
    listen(.5f);
    check(in == 2 && out == 2 && plate.touching(weight).empty(), "Thrown out it left");
    // Asleep they wait, also when the ground is taken away.
    World sleepy(rules());
    const auto ground = floor(sleepy);
    const auto crate = sleepy.add(box({1, 1, 1}), {.at = {0, .5f, 0}});
    run(sleepy, 3);
    check(!sleepy.awake(crate) && sleepy.stats().awake == 0, "A crate sleeps");
    sleepy.remove(ground);
    run(sleepy, 1);
    check(sleepy.exact(crate).at.y < -2, "A crate falls when its ground is removed");
}

// Settings that depend on the size, the number and the speed of the bodies.
void ranges() {
    // A floor of 8,100 crates that touch each other.
    World full;
    full.add(box({200, 1, 200}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    for (int i = 0; i < 8100; ++i)
        full.add(box({1, 1, 1}), {.at = {float(i % 90) - 45, .5f, float(i / 90) - 45}});
    for (int i = 0; i < 3; ++i)
        full.update(frame);
    check(full.problems().empty(), "The default capacity holds 24,000 pairs" + (full.problems().empty() ? std::string() : ": " + full.problems()[0]));

    for (const float least : {.3f, 2.f}) {
        auto settings = rules();
        settings.hitSpeed = least;
        World world(settings);
        floor(world);
        const auto crate = world.add(box({1, 1, 1}), {.at = {0, .5f, 0}, .canSleep = false});
        run(world, 1);
        world.velocity(crate, {0, -1, 0});
        world.update(frame);
        const bool hit = std::ranges::any_of(world.contacts(), [](const Contact& contact) { return contact.type == Contact::Type::hit; });
        check(hit == (least < 1), "A hit of 1 m/s is told from Settings::hitSpeed, here " + std::to_string(least));
    }

    // Five dice of 2 cm on each other.
    auto small = rules();
    small.scale = .02f;
    World table(small);
    floor(table, 2);
    Body top;
    for (int i = 0; i < 5; ++i)
        top = table.add(box({.02f, .02f, .02f}), {.at = {0, .01f + .02f * float(i), 0}});
    run(table, 3);
    near(table.exact(top).at.y, .09, .002, "Small bodies stand on each other");

    World space({.gravity = {0, 0, 0}});
    const auto die = space.add(box({.01f, .01f, .01f}), {.spinDrag = 0}); // One gram, with a moment of inertia of 1.67e-8 kg m^2.
    space.push(die, {1e-5f, 0, 0}, {0, .005f, 0});
    near(space.spin(die).z, -3, .1, "A small die turns by its own inertia");
    const auto shot = space.add(ball(.1f), {.at = {0, 50, 0}, .velocity = {1500, 0, 0}, .drag = 0});
    run(space, 1);
    near(space.velocity(shot).x, 1500, 1, "A fast body keeps its speed");
    near(space.exact(shot).at.x, 1500, 2, "And goes as far");
}
void layers() {
    World world(rules());
    floor(world);
    const auto player = world.add(box({1, 1, 1}), {.at = {0, .5f, 0}, .motion = Motion::still, .layer = In::players});
    const auto shard = world.add(box({.5f, .5f, .5f}), {.at = {0, 3, 0}, .layer = In::debris});
    const auto ghost = world.add(box({.5f, .5f, .5f}), {.at = {5, 3, 0}, .layer = In::ghosts});
    run(world, 2);
    near(world.exact(shard).at.y, .25, .02, "Debris falls through a player onto the ground");
    check(world.exact(ghost).at.y < -5, "A ghost falls through the ground");
    check(world.layer(shard, In::world), "It changes its layer");
    world.place(shard, {{0, 3, 0}});
    run(world, 2);
    near(world.exact(shard).at.y, 1.25, .03, "And lies on the player now");
    (void)player;
    // Bodies of one group pass through each other.
    const auto a = world.add(box({1, 1, 1}), {.at = {20, .5f, 0}, .group = 3});
    const auto b = world.add(box({1, 1, 1}), {.at = {20, 3, 0}, .group = 3});
    run(world, 2);
    near(world.exact(b).at.y, .5, .02, "Two of a group pass through each other");
    check(world.awake(a) || true, "");
    // A trigger reports bodies and does not stop them.
    const auto zone = world.add(box({4, 4, 4}), {.at = {40, 2, 0}, .motion = Motion::still, .trigger = true, .tag = 99});
    const auto runner = world.add(ball(.5f), {.at = {34, .5f, 0}, .velocity = {8, 0, 0}, .spin = {0, 0, -16}, .drag = 0, .spinDrag = 0, .tag = 5});
    const auto lift = world.add(box({1, 1, 1}), {.at = {40, 10, 0}, .motion = Motion::driven, .tag = 6});
    std::string story;
    for (int i = 0; i < 120; ++i) {
        world.drive(lift, {{40, 10 - float(i) * .07f, 0}});
        world.update(frame);
        for (const auto& visit : world.visits()) {
            check(visit.trigger == zone && visit.triggerTag == 99, "The trigger is named");
            story += (visit.entered ? "+" : "-") + std::to_string(visit.bodyTag);
        }
        for (const auto& contact : world.contacts())
            check(contact.a != zone && contact.b != zone, "A trigger makes no contacts");
    }
    check(story == "+5-5+6" || story == "+5+6-5", "The runner came and went and the lift came: " + story);
    near(world.velocity(runner).x, 8, .1, "The trigger did not slow it down");
    check(world.inside(zone).size() == 1 && world.inside(zone)[0] == lift, "inside() names who is there");
    world.remove(lift);
    world.update(frame);
    check(world.visits().size() == 1 && !world.visits()[0].entered && world.visits()[0].bodyTag == 6, "One that is removed inside leaves");
    check(world.inside(zone).empty(), "Nobody is inside any more");
}

void questions() {
    World world(rules());
    const auto ground = floor(world);
    const auto crate = world.add(box({1, 1, 1}), {.at = {5, .5f, 0}, .motion = Motion::still, .material = Stuff::wood, .tag = 3});
    const auto pillar = world.add(compound({{box({1, 1, 1}), {{0, .5f, 0}}}, {box({1, 1, 1}, Id(Stuff::ice)), {{0, 1.5f, 0}}}}), {.at = {10, 0, 0}, .motion = Motion::still});
    const auto zone = world.add(box({1, 1, 1}), {.at = {2, .5f, 0}, .motion = Motion::still, .trigger = true});
    const auto hit = world.ray({0, .5f, 0}, {20, 0, 0});
    check(hit && hit->body == crate && hit->tag == 3 && hit->material == Id(Stuff::wood), "A ray meets the crate first");
    if (hit) {
        near(hit->distance, 4.5, 1e-3, "How far the crate is");
        near(hit->normal.x, -1, 1e-4, "Its side faces the ray");
        near(hit->at.x, 4.5, 1e-3, "Where the ray hits");
    }
    check(world.ray({0, .5f, 0}, {20, 0, 0}, {.triggers = true})->body == zone, "With triggers it meets the trigger");
    check(world.ray({0, .5f, 0}, {20, 0, 0}, {.ignore = crate})->body == pillar, "Without the crate it meets the pillar");
    const auto upper = world.ray({0, 1.5f, 0}, {20, 0, 0});
    check(upper && upper->part == 1 && upper->material == Id(Stuff::ice), "It names the part of a compound and what that is made of");
    check(!world.ray({0, .5f, 0}, {4, 0, 0}), "A short ray meets nothing");
    check(!world.ray({0, .5f, 0}, {0, 0, 0}) && !world.ray({nan, 0, 0}, {1, 0, 0}), "A ray without a way meets nothing");
    check(!world.ray({0, .5f, 0}, {20, 0, 0}, {.layers = {In::debris}}), "A ray asks only the layers it was told");
    const auto all = world.through({0, .5f, 0}, {20, 0, 0});
    check(all.size() == 2 && all[0].body == crate && all[1].body == pillar, "through() names both, nearest first");
    const auto swept = world.sweep(ball(.5f), {{0, 1.4f, 0}}, {20, 0, 0});
    check(swept && swept->body == crate, "A thick ray meets the crate that a thin one misses");
    if (swept)
        near(swept->distance, 4.2, .02, "How far a ball rolls until it touches");
    const auto lying = world.sweep(box({1, 1, 1}), {{0, 5, 0}}, {0, -10, 0});
    check(lying && lying->body == ground, "A box falls onto the ground");
    if (lying) {
        near(lying->distance, 4.5, .02, "How far it falls");
        near(lying->normal.y, 1, 1e-3, "The ground faces up");
    }
    const auto found = world.overlap(ball(1), {{5, 1, 0}});
    check(found.size() == 2 && std::ranges::contains(found, crate) && std::ranges::contains(found, ground), "overlap() names what is in a ball");
    check(world.overlap(ball(.4f), {{0, 3, 0}}).empty(), "And nothing in the air");
#if !defined(__EMSCRIPTEN__)
    // Queries from other threads while the world is changed.
    std::atomic<bool> stop{false};
    std::atomic<int> asked{0}, wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            while (!stop) {
                const auto seen = world.ray({float(t) * .1f, .5f, 0}, {20, 0, 0}, {.layers = {In::world}});
                wrong += !seen || seen->body != crate;
                wrong += world.overlap(ball(1), {{5, 1, 0}}, {.layers = {In::world}}).size() != 2;
                ++asked;
            }
        });
    std::vector<Body> rain;
    for (int i = 0; i < 300 || (asked < 100 && i < 20000); ++i) {
        std::this_thread::yield();
        rain.push_back(world.add(ball(.2f), {.at = {float(i % 17), 4, float(i % 5)}, .layer = In::debris}));
        if (i > 100) {
            world.remove(rain.front());
            rain.erase(rain.begin());
        }
        world.update(frame);
    }
    stop = true;
    for (auto& thread : threads)
        thread.join();
    check(asked > 20 && wrong == 0, "Other threads ask at any time: " + std::to_string(asked) + " answers, " + std::to_string(wrong) + " wrong");
#endif
}

void joints() {
    World world(rules());
    const auto ground = floor(world);
    // A door with a limit, a motor and a goal.
    const auto door = world.add(box({1, 2, .1f}), {.at = {.5f, 1.2f, 0}, .mass = 20});
    const auto hinge = world.join(door, {}, Hinge{.at = {0, 1.2f, 0}, .axis = {0, 1, 0}, .lowest = 0, .highest = 1.5f}, {.tag = 42});
    check(world.tag(hinge) == 42 && world.alive(hinge), "A joint keeps its tag");
    world.motor(hinge, 2, 500);
    run(world, 2);
    near(std::abs(world.value(hinge)), 1.5, .03, "A motor turns a door to its limit");
    world.aim(hinge, .5f, 500);
    run(world, 3);
    near(world.value(hinge), .5, .03, "A door goes to its goal");
    // A pendulum keeps its length, a rope only does not grow.
    const auto bob = world.add(ball(.2f), {.at = {12, 5, 0}, .mass = 5, .drag = 0});
    world.join(bob, {}, Pin{{10, 5, 0}});
    const auto weight = world.add(ball(.2f), {.at = {20, 5, 0}, .mass = 5});
    world.join(weight, {}, Rope{.a = {20, 5, 0}, .b = {20, 6, 0}, .longest = 3});
    float longest = 0, shortest = 100;
    for (int i = 0; i < 240; ++i) {
        world.update(frame);
        const float now = length(world.exact(bob).at - vec3(10, 5, 0));
        longest = std::max(longest, now), shortest = std::min(shortest, now);
    }
    check(longest < 2.03f && shortest > 1.97f, "A pendulum keeps its length");
    near(world.exact(weight).at.y, 3, .05, "A weight hangs at the end of its rope");
    // A slider, a weld and a limb.
    const auto drawer = world.add(box({1, .3f, 1}), {.at = {30, 1, 0}, .mass = 5});
    const auto slider = world.join(drawer, {}, Slider{.axis = {1, 0, 0}, .lowest = 0, .highest = .8f});
    world.motor(slider, 1, 200);
    run(world, 2);
    near(std::abs(world.value(slider)), .8, .02, "A drawer opens to its end");
    near(world.exact(drawer).at.y, 1, .01, "And does not fall");
    const auto left = world.add(box({1, 1, 1}), {.at = {40, 3, 0}}), right = world.add(box({1, 1, 1}), {.at = {41, 3, 0}});
    world.join(left, right, Weld{});
    run(world, 2);
    near(length(world.exact(left).at - world.exact(right).at), 1, .01, "Two that are welded stay together");
    const auto body = world.add(box({.4f, .6f, .3f}), {.at = {50, 5, 0}, .motion = Motion::still});
    const auto arm = world.add(capsule(.6f, .08f), {.at = {50, 4.3f, 0}, .mass = 4});
    const auto shoulder = world.join(body, arm, Limb{.at = {50, 4.6f, 0}, .swing = .5f, .twist = .2f});
    world.push(arm, {8, 0, 0});
    float swing = 0;
    for (int i = 0; i < 120; ++i) {
        world.update(frame);
        const auto down = world.exact(arm).turn * vec3(0, -1, 0);
        swing = std::max(swing, std::acos(std::clamp(-down.y, -1.f, 1.f)));
    }
    check(swing > .3f && swing < .62f, "A limb stays in its cone: " + std::to_string(swing));
    world.aim(shoulder, around({0, 0, 1}, .4f), 200);
    run(world, 2);
    near(std::abs(world.exact(arm).turn.z), std::sin(.2), .03, "And holds a pose against its weight");
    // A knee: it swings .5 around a middle that lies .4 to the side of where it hangs, and hardly across.
    for (const auto& [way, most] : {std::pair{vec3(0, 0, 1), .9f}, {vec3(0, 0, -1), .1f}, {vec3(1, 0, 0), .1f}, {vec3(-1, 0, 0), .1f}}) {
        const auto thigh = world.add(ball(.1f), {.at = {54, 5, 0}, .motion = Motion::still});
        const auto shin = world.add(capsule(.6f, .08f), {.at = {54, 4.6f, 0}, .mass = 4});
        world.join(thigh, shin, Limb{.at = {54, 4.9f, 0}, .swing = .5f, .twist = .05f, .side = {0, 0, 1}, .aside = .1f, .middle = around({1, 0, 0}, -.4f)});
        run(world, .1f);
        check(length(world.exact(shin).at - vec3(54, 4.6f, 0)) < .01f, "A knee hangs where it was made");
        float bent = 0;
        for (int i = 0; i < 60; ++i) {
            world.push(shin, way * .8f);
            world.update(frame);
            bent = std::max(bent, std::asin(std::clamp(dot(world.exact(shin).turn * vec3(0, -1, 0), way), -1.f, 1.f)));
        }
        near(bent, most, .08, "A knee bends its own way only");
        world.remove(thigh), world.remove(shin);
    }
    // One that breaks, and one that holds.
    const auto lamp = world.add(ball(.2f), {.at = {60, 5, 0}, .mass = 10});
    const auto chain = world.join(lamp, {}, Pin{{60, 6, 0}}, {.force = 500, .tag = 8});
    run(world, 1);
    check(world.alive(chain), "10 kilograms hang on 500 newtons");
    world.push(lamp, {0, -100, 0});
    bool told = false;
    for (int i = 0; i < 60; ++i) {
        world.update(frame);
        for (const auto joint : world.broken())
            told |= joint == chain;
    }
    check(told && !world.alive(chain) && world.exact(lamp).at.y < 3, "A blow breaks it");
    // The two of a joint do not hit each other, until it is gone.
    const auto lower = world.add(box({1, 1, 1}), {.at = {70, .5f, 0}, .motion = Motion::still});
    const auto upper = world.add(box({1, 1, 1}), {.at = {70, 3, 0}});
    const auto guide = world.join(upper, lower, Slider{.axis = {0, 1, 0}});
    run(world, 2);
    near(world.exact(upper).at.y, .5, .05, "Two that are joined pass through each other");
    world.place(upper, {{70, 3, 0}});
    world.remove(guide);
    run(world, 2);
    near(world.exact(upper).at.y, 1.5, .05, "And hit each other when the joint is gone");
    const auto count = world.stats().joints;
    world.remove(door);
    check(world.stats().joints == count - 1 && !world.alive(hinge), "A joint goes with its body");
    check(!world.motor(hinge, 1, 1) && !world.remove(hinge), "And does nothing any more");
    (void)ground;
}

void shifts() {
    // The same moment in two worlds, and one of them moves by kilometres.
    struct Place {
        World world{rules()};
        std::vector<Body> all;
        Joint door;
        std::optional<Character> hero;
        Place() {
            all.push_back(floor(world));
            for (int i = 0; i < 4; ++i)
                all.push_back(world.add(box({1, 1, 1}), {.at = {0, .5f + float(i), 0}}));
            all.push_back(world.add(box({1, 2, .1f}), {.at = {5, 1.2f, 0}, .gravity = 0}));
            door = world.join(all.back(), {}, Hinge{.at = {4.5f, 1, 0}});
            world.motor(door, 1, 100);
            all.push_back(world.add(box({3, .2f, 3}), {.at = {-6, 1, 0}, .motion = Motion::driven})); // A lift.
            hero.emplace(world, CharacterSettings{.at = {-6, 1.1f, 0}});
        }
        void play(int from, int count, glm::vec3 origin) {
            for (int i = from; i < from + count; ++i) {
                world.drive(all.back(), {origin + glm::vec3(-6, 1 + float(i) * .01f, 0)});
                world.update(frame);
                news += world.contacts().size();
            }
        }
        std::size_t news = 0;
    };
    Place still, moves;
    still.play(0, 120, {});
    moves.play(0, 120, {});
    const auto save = moves.world.save();
    const glm::vec3 by{-1024, 64, 512};
    const auto awake = moves.world.stats().awake;
    moves.news = still.news = 0;
    moves.world.shift(by);
    check(moves.world.origin() == by && moves.world.where(moves.all[4]).at == still.world.where(still.all[4]).at + by, "Everything is somewhere else");
    check(moves.hero->where() == still.hero->where() + by && moves.hero->grounded(), "Who walks too");
    check(moves.world.ray(by + glm::vec3(0, 20, 0), {0, -30, 0}).has_value() && !moves.world.ray({0, 20, 0}, {0, -30, 0}), "Questions find it there");
    moves.world.update(0);
    check(moves.world.stats().awake == awake, "Nothing woke up");
    moves.play(120, 120, by);
    still.play(120, 120, {});
    float apart = 0;
    for (std::size_t i = 0; i < still.all.size(); ++i)
        apart = std::max(apart, glm::distance(moves.world.exact(moves.all[i]).at - by, still.world.exact(still.all[i]).at));
    near(apart, 0, .01, "And goes on as the other one does");
    near(std::cos(moves.world.value(moves.door) - still.world.value(still.door)), 1, 1e-3, "Also a door on the world");
    near(glm::distance(moves.hero->exact() - by, still.hero->exact()), 0, .01, "And who stands on a lift");
    check(moves.news == 0, "Without news");
    check(moves.world.load(save) && moves.world.origin() == glm::vec3(0) && moves.world.exact(moves.all[0]).at.x == 0, "A save from before goes back there");
    moves.play(120, 120, {});
    check(moves.world.exact(moves.all[4]).at == still.world.exact(still.all[4]).at && moves.hero->exact() == still.hero->exact(), "To the last bit");
    moves.world.shift({0, std::numeric_limits<float>::infinity(), 0});
    check(moves.world.origin() == glm::vec3(0) && moves.world.problems().size() == 1, "Nowhere is no place");
}
void blasts() {
    World world(rules());
    floor(world);
    std::vector<Body> ring;
    for (int i = 0; i < 8; ++i) {
        const float a = float(i) * .785398f;
        ring.push_back(world.add(box({.5f, .5f, .5f}), {.at = {2 * std::cos(a), .25f, 2 * std::sin(a)}, .mass = 10}));
    }
    const auto far = world.add(box({.5f, .5f, .5f}), {.at = {20, .25f, 0}, .mass = 10});
    run(world, 1);
    check(world.blast({0, 0, 0}, 5, 500) == 8, "A blast reaches eight");
    check(world.blast({0, 0, 0}, 5, 0, {.ignore = ring[0]}) == 7, "And leaves out who is ignored");
    run(world, 1);
    float least = 100;
    for (const auto body : ring)
        least = std::min(least, length(world.exact(body).at));
    check(least > 4, "All fly away");
    near(world.exact(far).at.x, 20, .01, "One that is far stays");
}

#if defined(__SANITIZE_ADDRESS__)
#define CHECKED_MEMORY 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CHECKED_MEMORY 1
#endif
#endif
void leaks() {
    const auto memory = [] {
#if defined(CHECKED_MEMORY) // AddressSanitizer keeps freed memory in quarantine.
        return std::size_t(0);
#elif defined(__EMSCRIPTEN__)
        return std::size_t(mallinfo().uordblks);
#elif defined(__linux__)
        return std::size_t(mallinfo2().uordblks);
#elif defined(__APPLE__)
        malloc_statistics_t stats{};
        malloc_zone_statistics(nullptr, &stats);
        return std::size_t(stats.size_in_use);
#else
        return std::size_t(0);
#endif
    };
    World world(rules());
    floor(world);
    std::vector<std::size_t> used;
    for (int round = 0; round < 12; ++round) {
        std::vector<Body> all;
        for (int i = 0; i < 3000; ++i)
            all.push_back(world.add(i % 2 ? box({.4f, .4f, .4f}) : ball(.2f), {.at = {float(i % 20) - 10, .5f + float(i / 400), float(i / 20 % 20) - 10}}));
        for (int i = 0; i + 1 < 3000; i += 50)
            world.join(all[std::size_t(i)], all[std::size_t(i) + 1], Rope{.a = world.exact(all[std::size_t(i)]).at, .b = world.exact(all[std::size_t(i) + 1]).at});
        for (int i = 0; i < 10; ++i)
            world.update(frame);
        for (const auto body : all)
            check(world.remove(body), "A body is removed once");
        world.update(frame);
        world.update(frame);
        check(world.stats().bodies == 1 && world.stats().joints == 0 && world.stats().touching == 0, "Only the ground is left");
        used.push_back(memory());
    }
    const auto grown = double(used.back()) - double(used[5]);
    check(grown < 100000, "36000 bodies came and went and left " + std::to_string(int(grown)) + " bytes");
}

void pictures() {
    World world(rules());
    floor(world);
    world.watch(true);
    const vec3 points[]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    std::vector<float> hills(16 * 16);
    for (std::size_t i = 0; i < hills.size(); ++i)
        hills[i] = float(i % 3) * .2f;
    world.add(heights(hills, 16, 16, 1), {.at = {5, 0, 5}, .motion = Motion::still});
    const auto a = world.add(compound({{box({1, 1, 1}), {}}, {ball(.5f), {{0, 1, 0}}}, {capsule(1, .2f), {{1, 0, 0}, around({0, 0, 1}, 1)}}, {hull(points), {}}, {cylinder(1, .3f), {}}}), {.at = {0, 1, 0}});
    world.join(a, {}, Pin{{0, 3, 0}});
    world.add(box({1, 1, 1}), {.at = {-4, .5f, 0}});
    run(world, .2f);
    raysynapse::render::DebugLines lines;
    world.draw(lines, {.eye = {0, 2, 0}});
    const auto many = lines.size();
    check(many > 300, "The picture has " + std::to_string(many) + " lines");
    lines.clear();
    world.draw(lines, {.eye = {0, 2, 0}, .shapes = false, .contacts = false});
    check(lines.size() >= 1 && lines.size() < 10, "Only the joint");
    lines.clear();
    world.draw(lines, {.eye = {0, 2, 0}, .shapes = false, .joints = false});
    check(lines.size() >= 4, "Only what touches");
    lines.clear();
    world.draw(lines, {.eye = {0, 2000, 0}});
    check(lines.size() == 0, "Far away it shows nothing");
}

// ---- Characters ----

struct Walk {
    World world{rules()};
    Body ground = floor(world);
    float highest = -100, lowest = 100, worst = 0; // Of where(), and its largest change in a frame.
    int air = 0;
    vec3 last{0};
    void go(Character& hero, vec3 speed, float seconds) {
        hero.move(speed);
        last = hero.where();
        for (int i = 0; i < int(seconds / frame + .5f); ++i) {
            world.update(frame);
            const auto now = hero.where();
            highest = std::max(highest, now.y), lowest = std::min(lowest, now.y);
            worst = std::max(worst, std::abs(now.y - last.y));
            air += !hero.grounded();
            last = now;
        }
    }
};
void characters() {
    {
        World world(rules());
        world.add(box({60, .01f, 60}), {.at = {0, -.005f, 0}, .motion = Motion::still}); // Much thinner than the way of one step.
        Character hero(world, {.at = {0, 500, 0}});
        run(world, 9);
        near(hero.velocity().y, -9 * 9.81, 2, "A long fall has no largest speed");
        run(world, 2);
        near(hero.exact().y, 0, .05, "And ends on the ground");
    }
    for (const float stop : {0.f, 2.f}) { // Nobody steers in the air.
        World world(rules());
        floor(world);
        Character hero(world, {.inAirStop = stop});
        hero.move({5, 0, 0});
        run(world, 1);
        hero.jump(2);
        world.update(frame);
        hero.move({});
        run(world, .5f);
        near(hero.velocity().x, 5 - .5 * double(stop), .1, "The speed of a jump with a stop of " + std::to_string(stop));
    }
    refuses([] { World world(rules()); Character hero(world, {.inAirStop = -1}); }, "inAirStop", "A negative stop");
    { // Level ground.
        Walk w;
        Character hero(w.world, {.at = {0, .5f, 0}, .tag = 1});
        w.go(hero, {}, 1);
        near(hero.exact().y, 0, .025, "It stands on the ground");
        check(hero.grounded() && hero.ground().body == w.ground, "And knows on what");
        w.go(hero, {5, 0, 0}, .5f);
        near(hero.velocity().x, 5, .05, "It walks as fast as it wants");
        const float from = hero.exact().x;
        w.go(hero, {5, 0, 0}, 2);
        near(hero.exact().x - from, 10, .1, "10 metres in 2 seconds");
        w.go(hero, {}, .5f);
        const float stop = hero.exact().x;
        w.go(hero, {}, 1);
        near(hero.exact().x, stop, 1e-4, "It stands still without a tremble");
        // A jump is as high as it was asked, at any length of a step.
        for (const float tick : {1.f / 30, 1.f / 60, 1.f / 120}) {
            auto settings = rules();
            settings.tick = tick;
            World other(settings);
            floor(other);
            Character jumper(other);
            for (int i = 0; i < 30; ++i)
                other.update(frame);
            jumper.jump(1.2f);
            float top = 0;
            bool up = false;
            for (int i = 0; i < 120; ++i) {
                other.update(frame);
                up |= jumper.jumped();
                top = std::max(top, jumper.exact().y);
            }
            near(top, 1.2, .06, "A jump of 1.2 metres with steps of " + std::to_string(tick));
            check(up && jumper.grounded(), "It left the ground and is back");
        }
        hero.jump(1);
        float landed = 0;
        for (int i = 0; i < 90; ++i) {
            w.world.update(frame);
            landed = std::max(landed, hero.landed());
        }
        near(landed, std::sqrt(2 * 9.81), .4, "It tells how fast it landed");
        // A jump that comes a little too early still counts, and one long before does not.
        hero.jump(1);
        for (int i = 0; i < 3; ++i)
            w.world.update(frame);
        while (!(hero.exact().y < .25f && hero.velocity().y < 0))
            w.world.update(frame);
        hero.jump(1);
        bool again = false;
        for (int i = 0; i < 10; ++i) {
            w.world.update(frame);
            again |= hero.jumped();
        }
        check(again, "A jump just before the ground counts");
    }
    { // Stairs: up and down with where() smooth, without a hop, and not onto a wall.
        Walk w;
        for (int i = 0; i < 12; ++i)
            w.world.add(box({.3f, .18f * float(i + 1), 3}), {.at = {2 + .3f * float(i), .09f * float(i + 1), 0}, .motion = Motion::still});
        w.world.add(box({6, 2.16f, 3}), {.at = {8.45f, 1.08f, 0}, .motion = Motion::still});
        Character hero(w.world);
        w.go(hero, {}, .2f);
        w.worst = 0, w.air = 0;
        w.go(hero, {3, 0, 0}, 2.4f);
        near(hero.exact().y, 2.16, .03, "It is at the top of the stairs");
        near(hero.exact().x, 7.2, .5, "Stairs do not slow it down much");
        check(w.air == 0, "It never lost the ground on the way up, " + std::to_string(w.air) + " frames");
        check(w.worst < .11f, "The way up is smooth, the largest jump is " + std::to_string(w.worst));
        w.worst = 0, w.air = 0;
        w.go(hero, {-3, 0, 0}, 2.4f);
        near(hero.exact().y, 0, .03, "It is down again");
        check(w.air == 0, "It never lost the ground on the way down, " + std::to_string(w.air) + " frames");
        check(w.worst < .11f, "The way down is smooth, the largest jump is " + std::to_string(w.worst));
        // A block that is higher than a stair stops it.
        w.world.add(box({1, .6f, 3}), {.at = {-3, .3f, 0}, .motion = Motion::still});
        w.go(hero, {-3, 0, 0}, 2);
        near(hero.exact().x, -2.2, .05, "A high block stops it");
        near(hero.exact().y, 0, .03, "At its foot");
    }
    { // Slopes: even speed up and down, no sliding while it stands, and no way up where it is too steep.
        Walk w;
        const auto slope = [&](float z, float angle, float length) {
            const auto turn = around({0, 0, 1}, angle);
            w.world.add(box({length, 1, 3}), {.at = vec3(2, 0, z) + turn * vec3(length / 2, -.5f, 0), .turn = turn, .motion = Motion::still});
        };
        slope(0, .52f, 20);   // 30 degrees.
        slope(10, 1.05f, 20); // 60 degrees.
        Character hero(w.world);
        w.go(hero, {4, 0, 0}, 1.5f);
        w.air = 0;
        const auto low = hero.exact();
        w.go(hero, {4, 0, 0}, 1);
        near(length(hero.exact() - low), 4, .15, "Uphill it is as fast as on level ground");
        w.go(hero, {}, .5f);
        const auto stop = hero.exact();
        w.go(hero, {}, 2);
        near(length(hero.exact() - stop), 0, .005, "It stands on a slope without sliding");
        w.go(hero, {-4, 0, 0}, 1);
        check(w.air == 0, "Downhill it keeps the ground, " + std::to_string(w.air) + " frames");
        near(length(hero.exact() - stop), 4, .4, "Downhill it is as fast");
        Character climber(w.world, {.at = {0, 0, 10}});
        w.go(climber, {4, 0, 0}, 3);
        check(climber.exact().y < .8f, "It does not walk up 60 degrees: " + std::to_string(climber.exact().y));
        climber.place({4, 3.6f, 10});
        w.go(climber, {}, 2);
        check(climber.exact().y < .2f, "It slides down what is too steep: " + std::to_string(climber.exact().y));
        check(climber.grounded(), "And stands at the bottom");
    }
    { // Lifts and turntables.
        Walk w;
        const auto lift = w.world.add(box({4, .4f, 4}), {.at = {0, -.2f, 0}, .motion = Motion::driven});
        Character hero(w.world, {.at = {.5f, 0, 0}});
        w.world.remove(w.ground);
        float t = 0, off = 0;
        w.air = 0;
        for (int i = 0; i < 600; ++i) {
            t += frame;
            w.world.drive(lift, {{3 * std::sin(t), -.2f + 2 * std::sin(1.3f * t), 0}});
            w.world.update(frame);
            if (i > 10) {
                w.air += !hero.grounded();
                off = std::max(off, length(hero.where() - w.world.where(lift).at - vec3(.5f, .2f, 0)));
            }
        }
        check(w.air == 0, "It never lost the lift, " + std::to_string(w.air) + " frames");
        check(off < .005f, "It stands still on a lift that moves, " + std::to_string(off) + " metres off");
        check(length(hero.walking()) < .3f, "It does not walk while the lift carries it");
        // A jump takes the speed of the lift along.
        const float gone = hero.exact().x;
        for (int i = 0; i < 60; ++i) {
            w.world.drive(lift, {w.world.exact(lift).at + vec3(3 * frame, 0, 0)});
            w.world.update(frame);
        }
        hero.jump(1);
        for (int i = 0; i < 60; ++i) {
            w.world.drive(lift, {w.world.exact(lift).at + vec3(3 * frame, 0, 0)});
            w.world.update(frame);
        }
        near(hero.exact().x - gone, 6, .6, "It lands on the lift it jumped from");
        check(hero.grounded(), "And stands there");
        const auto table = w.world.add(cylinder(.4f, 4), {.at = {50, -.2f, 0}, .motion = Motion::driven});
        hero.place({52, 0, 0});
        w.go(hero, {}, .2f);
        float turned = 0;
        for (int i = 0; i < 120; ++i) {
            w.world.drive(table, {{50, -.2f, 0}, around({0, 1, 0}, float(i + 1) * frame)});
            w.world.update(frame);
            turned += hero.turned();
        }
        near(turned, 2, .05, "A turntable turns it");
        near(length(hero.exact() - vec3(50, 0, 0)), 2, .1, "It stays at its place on the turntable");
        const auto want = around({0, 1, 0}, 2) * vec3(2, 0, 0) + vec3(50, 0, 0);
        near(length(hero.exact() - want), 0, .15, "And went around with it");
    }
    { // A train with a floor and walls of their own, at 108 kilometres an hour, and a raft that gives way.
        Walk w;
        const auto car = w.world.add(box({20, .4f, 3}), {.at = {0, 2, 0}, .motion = Motion::driven});
        const auto end = w.world.add(box({.2f, 2, 3}), {.at = {9, 3.2f, 0}, .motion = Motion::driven});
        Character hero(w.world, {.at = {0, 2.2f, 0}});
        hero.move({2, 0, 0});
        float x = 0, most = 0;
        for (int i = 0; i < 480; ++i) {
            x += .5f;
            w.world.drive(car, {{x, 2, 0}}), w.world.drive(end, {{x + 9, 3.2f, 0}});
            w.world.update(frame);
            most = std::max(most, hero.exact().x - x);
        }
        near(hero.exact().x - x, 8.6, .05, "It walks to the end of a train and stops at its wall");
        check(most < 8.65f && hero.grounded(), "It never went into that wall");
        near(length(hero.walking()), 0, .05, "There it does not walk any more");
        const auto wall = w.world.add(box({.2f, 6, 6}), {.at = {x + 30, 4, 0}, .motion = Motion::still});
        for (int i = 0; i < 60; ++i) {
            x += .5f;
            w.world.drive(car, {{x, 2, 0}});
            w.world.remove(end);
            w.world.update(frame);
        }
        check(hero.exact().x < w.world.exact(wall).at.x, "A wall that does not come along stops it");
        const auto raft = w.world.add(box({3, .3f, 3}), {.at = {0, 5, 50}, .mass = 400, .gravity = 0, .drag = 0, .spinDrag = 0, .turns = glm::bvec3(false)});
        w.world.velocity(raft, {1, 0, 0});
        Character sailor(w.world, {.at = {0, 5.15f, 50}});
        run(w.world, 2);
        near(sailor.exact().x, w.world.exact(raft).at.x, .02, "A raft takes it along");
        check(sailor.grounded() && w.world.velocity(raft).y < -1, "And sinks below its weight");
    }
    { // Edges, crouching, ceilings.
        Walk w;
        w.world.add(box({4, 3, 4}), {.at = {0, 1.5f, 0}, .motion = Motion::still});
        Character hero(w.world, {.at = {0, 3, 0}});
        w.go(hero, {4, 0, 0}, .55f);
        check(!hero.grounded() || hero.exact().x < 2.31f, "It walks over an edge");
        while (hero.airborne() < .05f)
            w.world.update(frame);
        hero.jump(1);
        w.go(hero, {4, 0, 0}, .2f);
        check(hero.velocity().y > 0 && hero.exact().y > 3, "A jump a moment after the edge counts");
        w.go(hero, {}, 2);
        near(hero.exact().y, 0, .03, "It lands below");
        w.world.add(box({4, 1, 4}), {.at = {10, 1.8f, 0}, .motion = Motion::still}); // 1.3 metres of room.
        hero.place({6, 0, 0});
        w.go(hero, {3, 0, 0}, 2);
        near(hero.exact().x, 7.7, .05, "A low ceiling stops it");
        hero.crouch(true);
        w.go(hero, {2, 0, 0}, 1);
        check(hero.crouched() && hero.exact().x > 9, "Crouched it goes below");
        near(hero.height(), 1.1, 1e-5, "It is lower then");
        hero.crouch(false);
        w.go(hero, {}, 1);
        check(hero.crouched(), "It cannot stand up below the ceiling");
        w.go(hero, {3, 0, 0}, 1.5f);
        check(!hero.crouched(), "It stands up as soon as there is room");
        hero.place({10, 0, 5});
        w.world.add(box({4, 1, 4}), {.at = {10, 2.6f, 5}, .motion = Motion::still}); // 30 centimetres above its head.
        w.go(hero, {}, .2f);
        hero.jump(2);
        w.highest = 0;
        w.go(hero, {}, .5f);
        check(w.highest < .35f && hero.grounded(), "A ceiling ends a jump");
    }
    { // Things in the way, and other characters.
        Walk w;
        const auto crate = w.world.add(box({.8f, .8f, .8f}), {.at = {2, .4f, 0}, .mass = 20, .tag = 9});
        const auto block = w.world.add(box({2, 2, 2}), {.at = {2, 1, 10}, .mass = 20000});
        Character hero(w.world, {.tag = 1}), other(w.world, {.at = {0, 0, 10}, .tag = 2});
        bool told = false;
        hero.move({3, 0, 0}), other.move({3, 0, 0});
        for (int i = 0; i < 120; ++i) {
            w.world.update(frame);
            for (const auto& contact : w.world.contacts())
                told |= contact.a == hero.body() && contact.b == crate && contact.tagA == 1 && contact.tagB == 9;
        }
        check(told, "It tells what it runs into");
        check(w.world.exact(crate).at.x > 3, "It pushes a crate away: " + std::to_string(w.world.exact(crate).at.x));
        near(w.world.exact(block).at.x, 2, .02, "And not a block of 20 tons");
        near(other.exact().x, .68, .05, "Which stops it");
        hero.place({0, 0, -10}), other.place({3, 0, -10});
        w.go(hero, {3, 0, 0}, .1f);
        other.move({});
        w.go(hero, {3, 0, 0}, 2);
        check(length(hero.exact() - other.exact()) > .55f, "Two characters do not walk through each other: " + std::to_string(length(hero.exact() - other.exact())));
        const auto seen = w.world.ray({-5, 1, -10}, {20, 0, 0});
        check(seen && seen->tag == 1, "A ray finds a character");
        check(w.world.ray(hero.exact() + vec3(0, 1, 0), {20, 0, 0}, {.ignore = hero.body()})->tag == 2, "And its own ray does not find itself");
        // A crate falls on its head and does not press it into the ground.
        hero.place({30, 0, 0});
        w.world.add(box({1, 1, 1}), {.at = {30, 5, 0}, .mass = 100});
        w.go(hero, {}, 2);
        check(hero.exact().y > -.05f, "A crate does not press it into the ground");
        // A blow throws it, and it flies over what is in the way.
        hero.place({40, 0, 0});
        w.go(hero, {}, .2f);
        hero.push({80 * 3, 80 * 5, 0});
        w.go(hero, {}, .3f);
        check(!hero.grounded() && hero.exact().y > .8f && hero.exact().x > 40.5f, "A blow throws it");
        w.go(hero, {}, 2);
        hero.fly(true);
        const float level = hero.exact().y;
        w.go(hero, {0, 2, 0}, 1);
        near(hero.exact().y - level, 2, .15, "It climbs while it flies");
        w.go(hero, {}, 1);
        near(hero.exact().y - level, 2, .2, "And stays there");
        const auto trigger = w.world.add(box({2, 2, 2}), {.at = {60, 1, 0}, .motion = Motion::still, .trigger = true});
        hero.fly(false);
        hero.place({57, 0, 0});
        bool entered = false;
        hero.move({3, 0, 0});
        for (int i = 0; i < 60; ++i) {
            w.world.update(frame);
            for (const auto& visit : w.world.visits())
                entered |= visit.trigger == trigger && visit.bodyTag == 1;
        }
        check(entered, "It walks into a trigger");
    }
    { // The world ends before the character, and the character moves.
        auto world = std::make_unique<World>(rules());
        floor(*world);
        Character hero(*world);
        Character moved = std::move(hero);
        world->update(frame);
        check(moved.grounded(), "A character can be moved");
        world.reset();
        moved.move({1, 0, 0});
        moved.place({1, 2, 3});
        check(!moved.body() && !moved.grounded(), "A character without a world does nothing");
    }
}

// ---- The same result everywhere ----

std::uint64_t hash(std::uint64_t so_far, const Pose& pose) {
    float values[]{pose.at.x, pose.at.y, pose.at.z, pose.turn.w, pose.turn.x, pose.turn.y, pose.turn.z};
    for (float value : values) {
        value += 0.f; // -0 and 0 are the same place.
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, 4);
        for (int i = 0; i < 4; ++i)
            so_far = (so_far ^ (bits >> 8 * i & 255)) * 1099511628211u;
    }
    return so_far;
}
// A mixed heap. It avoids functions whose rounding depends on the platform.
std::uint64_t heap(int threads, int steps = 300, bool urgent = false) {
    auto settings = rules();
    settings.threads = threads, settings.urgent = urgent;
    World world(settings);
    std::vector<float> hills(32 * 32);
    for (std::size_t i = 0; i < hills.size(); ++i)
        hills[i] = float(i * 7 % 5) * .125f;
    world.add(heights(hills, 32, 32, 2), {.at = {-32, 0, -32}, .motion = Motion::still});
    const vec3 points[]{{-.5f, -.25f, -.25f}, {.5f, -.25f, 0}, {0, .5f, .25f}, {-.25f, 0, .5f}, {.25f, .25f, -.5f}};
    const Shape kinds[]{ball(.25f), box({.5f, .75f, .5f}), capsule(1, .25f), hull(points), cylinder(.5f, .25f),
                        compound({{box({1, .25f, .25f}), {}}, {ball(.25f), {{.5f, .25f, 0}}}})};
    std::vector<Body> all;
    for (int i = 0; i < 400; ++i)
        all.push_back(world.add(kinds[i % 6], {.at = {float(i % 8) - 4, 3 + float(i / 64), float(i / 8 % 8) - 4}, .turn = {1, float(i % 3), float(i % 5), 1}, .material = Id(std::uint16_t(i % 4)), .spin = {1, 0, float(i % 2)}}));
    for (std::size_t i = 0; i + 1 < 60; i += 4)
        world.join(all[i], all[i + 1], Limb{.at = (world.exact(all[i]).at + world.exact(all[i + 1]).at) * .5f});
    Character hero(world, {.at = {-12, 2, 0}});
    for (int i = 0; i < steps; ++i) {
        hero.move(i % 100 < 70 ? vec3(4, 0, 0) : vec3(0, 0, -3));
        if (i % 60 == 0)
            hero.jump();
        if (i == 150)
            world.blast({0, 0, 0}, 8, 500);
        world.step();
    }
    std::uint64_t out = 14695981039346656037u;
    for (const auto body : all)
        out = hash(out, world.exact(body));
    return hash(out, {hero.exact()});
}
void sameness() {
    const auto first = heap(0);
    check(first == heap(0), "The same run twice has the same result");
#if !defined(__EMSCRIPTEN__)
    check(first == heap(3), "And with four threads");
    check(first == heap(1), "And with two");
    check(first == heap(3, 300, true), "And with threads that go before other programs");
#endif
    constexpr std::uint64_t everywhere = 16452773034490472130u;
    check(first == everywhere, "The result is " + std::to_string(first) + ". Every platform has " + std::to_string(everywhere) +
                                   ". If the change is meant to move bodies differently, write the new number here");
}

// Settings::urgent raises the priority of every worker on Windows and of none on other systems.
void urgency() {
#if !defined(__EMSCRIPTEN__)
    for (const bool urgent : {false, true}) {
        World world({.threads = 3, .urgent = urgent});
        const std::uint32_t wanted =
#ifdef _WIN32
            urgent ? 3 : 0;
#else
            0;
#endif
        for (int i = 0; i < 200 && world.stats().urgent < wanted; ++i) // Each thread asks for it as it starts.
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(world.stats().urgent == wanted, std::to_string(world.stats().urgent) + " threads go first, not " + std::to_string(wanted));
    }
#endif
    World alone({.threads = 0, .urgent = true});
    alone.step();
    check(!alone.stats().urgent, "Without threads only the caller goes first");
#ifdef _WIN32
    check(GetThreadPriority(GetCurrentThread()) == THREAD_PRIORITY_NORMAL, "After a step the caller is as it was");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    alone.step();
    check(GetThreadPriority(GetCurrentThread()) == THREAD_PRIORITY_TIME_CRITICAL, "And one that was higher stays there");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
#endif
}

// raysynapse-physics-tests --busy: measures the steps while all cores are loaded.
#if !defined(__EMSCRIPTEN__)
void busy() {
    std::atomic<bool> done{false};
    std::vector<std::thread> others;
    for (unsigned i = 0; i < std::thread::hardware_concurrency(); ++i)
        others.emplace_back([&] {
            volatile double x = 1;
            while (!done.load(std::memory_order_relaxed))
                x = x * 1.0000001 + 1e-9;
        });
    for (int round = 0; round < 2; ++round) // Interleaved, because the load of other programs varies.
        for (const auto& [threads, urgent] : {std::pair{0, false}, {0, true}, {3, false}, {3, true}}) {
            auto settings = rules();
            settings.threads = threads, settings.urgent = urgent;
            World world(settings);
            floor(world);
            for (int i = 0; i < 1000; ++i)
                world.add(i % 3 ? box({.6f, .6f, .6f}) : ball(.35f), {.at = {float(i % 10) * .8f, .5f + float(i / 100) * .8f, float(i / 10 % 10) * .8f}, .canSleep = false});
            std::vector<double> each;
            for (int i = 0; i < 160; ++i) {
                const auto start = std::chrono::steady_clock::now();
                world.step();
                each.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
                std::this_thread::sleep_for(std::chrono::milliseconds(2)); // The rest of a frame.
            }
            std::ranges::sort(each);
            std::printf("1000 bodies, %d threads%s: %.2f ms half of the time, %.2f ms in 95 of 100, %.1f ms at most\n", threads + 1, urgent ? ", urgent" : "", each[80], each[152], each.back());
        }
    done = true;
    for (auto& other : others)
        other.join();
}
#endif

// raysynapse-physics-tests --time: how long a step takes.
void times() {
    for (const int count : {100, 1000, 5000}) {
        for (const int threads : {0, -1}) {
            auto settings = rules();
            settings.threads = threads;
            World world(settings);
            if (threads && !world.stats().threads)
                continue;
            floor(world);
            std::vector<Body> all;
            const int side = count < 1000 ? 5 : count < 5000 ? 10 : 20;
            for (int i = 0; i < count; ++i)
                all.push_back(world.add(i % 3 ? box({.6f, .6f, .6f}) : ball(.35f), {.at = {float(i % side) * .8f, .5f + float(i / side / side) * .8f, float(i / side % side) * .8f}, .canSleep = false}));
            std::vector<double> each;
            for (int i = 0; i < 300; ++i) {
                const auto start = std::chrono::steady_clock::now();
                world.step();
                each.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
            std::ranges::sort(each);
            std::printf("%5d bodies, %u threads: %.2f ms half of the time, %.2f ms at worst in 95 of 100, %u pairs touch\n", count, world.stats().threads + 1, each[150], each[285], world.stats().touching);
        }
    }
    // Characters that walk over a mesh of 20,000 triangles, and the memory of that mesh.
    std::vector<vec3> points;
    std::vector<std::uint32_t> indices;
    for (int z = 0; z <= 100; ++z)
        for (int x = 0; x <= 100; ++x)
            points.push_back({float(x) - 50, .4f * std::sin(float(x) * .7f) * std::cos(float(z) * .5f), float(z) - 50});
    for (std::uint32_t z = 0; z < 100; ++z)
        for (std::uint32_t x = 0; x < 100; ++x)
            for (const std::uint32_t i : {0u, 101u, 1u, 1u, 101u, 102u})
                indices.push_back(z * 101 + x + i);
    for (const int count : {1, 50}) {
        World world({.threads = 0});
        world.add(mesh(points, indices), {.motion = Motion::still});
        std::vector<Character> all;
        for (int i = 0; i < count; ++i)
            all.emplace_back(world, CharacterSettings{.at = {float(i % 10) * 3 - 15, 1, float(i / 10) * 3 - 10}});
        std::vector<double> each;
        for (int i = 0; i < 400; ++i) {
            for (std::size_t c = 0; c < all.size(); ++c)
                all[c].move({3 * std::cos(float(i) * .01f + float(c)), 0, 3 * std::sin(float(i) * .01f + float(c))});
            const auto start = std::chrono::steady_clock::now();
            world.step();
            each.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::ranges::sort(each);
        std::printf("%5d characters: %.3f ms half of the time, %.3f ms at worst in 95 of 100\n", count, each[200], each[380]);
    }
}
} // namespace

int main(int count, char** arguments) {
    if (count > 1 && std::string(arguments[1]) == "--time")
        return times(), 0;
#if !defined(__EMSCRIPTEN__)
    if (count > 1 && std::string(arguments[1]) == "--busy")
        return busy(), 0;
#endif
    const std::pair<const char*, void (*)()> all[]{{"shapes", shapes}, {"refusals", refusals}, {"falling", falling}, {"motions", motions}, {"walls", walls}, {"stacks", stacks}, {"ranges", ranges},
                                                   {"layers", layers}, {"questions", questions}, {"joints", joints}, {"blasts", blasts}, {"shifts", shifts}, {"leaks", leaks}, {"pictures", pictures},
                                                   {"characters", characters}, {"sameness", sameness}, {"urgency", urgency}};
    for (const auto& [name, test] : all) {
        if (count > 1 && std::string(arguments[1]) != name)
            continue;
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string(name) + " stopped with " + error.what());
        }
    }
    if (!failures)
        std::puts("Physics: all checks passed");
    return failures ? 1 : 0;
}
