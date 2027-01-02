// What the views of the physics put into the shapes of a frame.
#include "../render/debug-draw.hpp"
#include "breakable.hpp"
#include "character.hpp"
#include "vehicle.hpp"
#include "water.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif

namespace {
using namespace raysynapse::physics;
using raysynapse::render::DebugDraw;
using glm::vec3;

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
constexpr float frame = 1.f / 60;
enum class Of { stone, wood };
enum class In { world, crates };
Settings rules() {
    return {.materials = {{.id = Of::stone, .name = "stone"}, {.id = Of::wood, .name = "wood", .density = 600}},
            .layers = {{.id = In::world, .name = "world"}, {.id = In::crates, .name = "crates"}}, .threads = 0};
}

// The shapes of one picture, seen from far enough to have all of them in it.
struct Seen {
    DebugDraw draws;
    std::vector<raysynapse::render::DebugRecord> list;
    raysynapse::render::DebugDrawStats stats;
    template <class F> explicit Seen(F&& draw) {
        draws.frame(frame);
        draw(draws);
        stats = draws.build({.eye = {0, 4, 40}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1.6f, .nearClip = .1f, .farClip = 500}, 900, list);
        check(!stats.dropped && !stats.refused && !stats.culled, "Every shape is a good one and in sight");
    }
    [[nodiscard]] std::size_t lines(vec3 colour) const { return count(colour, false); }
    [[nodiscard]] std::size_t faces(vec3 colour) const { return count(colour, true); }
    [[nodiscard]] std::size_t count(vec3 colour, bool face) const {
        return std::size_t(std::ranges::count_if(list, [&](const auto& one) {
            const vec3 own(one.color & 255, one.color >> 8 & 255, one.color >> 16 & 255);
            return bool(one.flags & raysynapse::render::DebugRecord::triangle) == face && glm::all(glm::lessThan(glm::abs(own - 255.f * colour), vec3(2)));
        }));
    }
};
constexpr vec3 grey(.55f), yellow(1, .8f, .2f), blue(.3f, .6f, 1), violet(.7f, .5f, 1), green(.2f, 1, .4f), contact(1, .3f, .1f), tie(.9f, .3f, 1), limit(.3f, .9f, .9f),
    hit(1, .35f, .3f), missed(.5f, .75f, 1);

void bodies() {
    World world(rules());
    check(Seen([&](auto& to) { world.draw(to); }).list.empty(), "An empty world shows nothing");
    const auto crate = box({1, 1, 1});
    world.add(box({10, 1, 10}, Of::stone), {.at = {0, -.5f, 0}, .motion = Motion::still});
    const auto falls = world.add(crate, {.at = {0, 3, 0}, .layer = In::crates, .material = Of::wood, .tag = 7});
    world.add(crate, {.at = {3, .5f, 0}, .asleep = true});
    world.add(crate, {.at = {-3, 2, 0}, .motion = Motion::driven});
    world.add(ball(1), {.at = {0, 2, -4}, .motion = Motion::still, .trigger = true});
    world.update(frame);
    const Seen all([&](auto& to) { world.draw(to); });
    check(all.lines(grey) == 12 && all.lines(yellow) == 12 && all.lines(blue) == 12 && all.lines(violet) == 12 && all.lines(green) > 30, "The colour says what a body does");
    check(all.faces(grey) == 12 && all.faces(yellow) == 12, "Faces lie between the lines");
    check(Seen([&](auto& to) { world.draw(to, {.fill = 0}); }).stats.triangles == 0, "Without faces");
    check(Seen([&](auto& to) { world.draw(to, {.shapes = false}); }).list.empty(), "Without shapes");
    check(Seen([&](auto& to) { world.draw(to, {.eye = {0, 500, 0}}); }).list.empty(), "Far away it shows nothing");
    check(Seen([&](auto& to) { world.draw(to, {.eye = {0, std::numeric_limits<float>::quiet_NaN(), 0}}); }).list.empty(), "An eye that is nowhere sees nothing");
    check(Seen([&](auto& to) { world.draw(to, {.shapes = false, .centres = true}); }).stats.lines == 15, "A centre has three axes");
    check(Seen([&](auto& to) { world.draw(to, {.shapes = false, .bounds = true}); }).stats.lines == 60, "Each box has twelve edges");
    check(Seen([&](auto& to) { world.draw(to, {.shapes = false, .speeds = true}); }).stats.lines > 0, "What falls has an arrow");
    const Seen layers([&](auto& to) { world.draw(to, {.paint = Picture::Paint::layer}); });
    check(layers.lines(yellow) == 0 && layers.list.size() == all.list.size(), "Colours by layer");
    const Seen one([&](auto& to) { world.draw(to, {.shapes = false, .chosen = falls}); });
    check(one.lines(vec3(1)) > 12 + 40, "The chosen one has its outline and words");
    world.remove(falls);
    check(Seen([&](auto& to) { world.draw(to, {.shapes = false, .chosen = falls}); }).list.empty(), "Nobody is chosen any more");
}

void shapes() {
    World world(rules());
    const vec3 points[]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const auto lines = [&](const Shape& shape) {
        World alone(rules());
        alone.add(shape, {.motion = Motion::still});
        return Seen([&](auto& to) { alone.draw(to); }).stats;
    };
    check(lines(hull(points)).lines == 6 && lines(hull(points)).triangles == 4, "A hull has each edge once");
    check(lines(cylinder(1, .3f)).lines > 60 && lines(capsule(1, .2f)).lines > 60 && lines(ball(1)).lines > 60, "Round ones");
    std::vector<float> hills(16 * 16, .2f);
    const auto field = lines(heights(hills, 16, 16, 1));
    check(field.triangles >= 2 * 15 * 15, // Jolt gives a few of them twice.
          "Hills have all their triangles: " + std::to_string(field.triangles));
    check(lines(box({1, 1, 1}).balanced({0, -.4f, 0})).lines == 12, "One with its weight low down");
    check(lines(ball(1).scaled({2, 2, 2})).lines > 60 && lines(hull(points).scaled({1, 3, 1})).lines == 6, "And others in another size");
    check(lines(compound({{box({1, 1, 1}), {}}, {box({1, 1, 1}), {{3, 0, 0}, {.924f, 0, .383f, 0}}}})).lines == 24, "And a compound its parts");
}

void joints() {
    World world(rules());
    const auto crate = box({1, 1, 1});
    const auto lines = [&](auto&& how, const JointSettings& settings = {}) {
        World alone(rules());
        const auto a = alone.add(crate, {.at = {0, 3, 0}}), b = alone.add(crate, {.at = {0, 1, 0}});
        alone.join(a, b, how, settings);
        alone.update(frame);
        return Seen([&](auto& to) { alone.draw(to, {.shapes = false}); });
    };
    check(lines(Weld{}).lines(tie) >= 5, "A weld");
    check(lines(Pin{{0, 2, 0}}).lines(tie) >= 5, "A pin");
    check(lines(Hinge{.at = {0, 2, 0}, .axis = {1, 0, 0}, .lowest = -1, .highest = 1}).lines(limit) > 8, "A hinge shows how far it opens");
    check(lines(Hinge{.at = {0, 2, 0}, .axis = {1, 0, 0}}).lines(limit) == 0, "And no limit without one");
    check(lines(Slider{.lowest = -1, .highest = 1}).lines(limit) == 7, "A slider shows both ends");
    check(lines(Rope{.a = {0, 2.5f, 0}, .b = {0, 1.5f, 0}}).lines(tie) >= 6, "A rope");
    check(lines(Limb{.at = {0, 2, 0}}).lines(limit) == 24 + 4, "A limb shows its cone");
    // A joint loaded up to its limit is drawn red.
    World hung(rules());
    const auto heavy = hung.add(crate, {.at = {0, 2, 0}, .mass = 1000});
    hung.join(heavy, {}, Pin{{0, 2.5f, 0}}, {.force = 11000});
    for (int i = 0; i < 30; ++i)
        hung.update(frame);
    const Seen load([&](auto& to) { hung.draw(to, {.shapes = false}); });
    check(load.lines(tie) == 0 && load.stats.lines > 0, "A joint near its end changes its colour");
}

void questions() {
    World world(rules());
    world.add(box({10, 1, 10}, Of::stone), {.at = {0, -.5f, 0}, .motion = Motion::still});
    const auto only = Picture{.eye = {0, 1, 20}, .shapes = false};
    (void)world.ray({0, 2, 0}, {0, -4, 0});
    check(Seen([&](auto& to) { world.draw(to, only); }).list.empty(), "Nobody watches");
    world.watch(true, true);
    check(world.ray({0, 2, 0}, {0, -4, 0}).has_value(), "It hits the ground");
    check(!world.ray({0, 2, 0}, {0, 4, 0}), "And not the sky");
    const Seen rays([&](auto& to) { world.draw(to, only); });
    check(rays.lines(hit) > 3 && rays.lines(missed) == 1, "Both ways are there");
    check(Seen([&](auto& to) { world.draw(to, only); }).list.empty(), "Each question is shown once");
    (void)world.sweep(ball(.3f), {{0, 1, 0}}, {0, 0, 9});
    check(Seen([&](auto& to) { world.draw(to, {.eye = {0, 1, 5}, .shapes = false}); }).list.empty(), "But not what passes the eye");
    (void)world.ray({0, 2, 5}, {0, -8, -5});
    check(Seen([&](auto& to) { world.draw(to, {.eye = {0, 2, 5}, .shapes = false}); }).stats.lines == 3, "Of a shot from the eye, where it hit");
    (void)world.sweep(ball(.5f), {{0, 3, 0}}, {0, -9, 0});
    (void)world.overlap(ball(.5f), {{0, .2f, 0}});
    (void)world.through({0, 2, 0}, {0, -4, 0});
    (void)world.sweep({}, {}, {0, -9, 0}); // No shape, no answer.
    const Seen more([&](auto& to) { world.draw(to, only); });
    check(more.lines(hit) > 3 * 60, "A shape is there at both ends, and where it was asked");
    for (int i = 0; i < 5000; ++i)
        (void)world.ray({0, 2, 0}, {0, 4, 0});
    const auto kept = Seen([&](auto& to) { world.draw(to, only); }).stats.lines;
    check(kept <= 512 && kept >= 400, "Only the newest are kept: " + std::to_string(kept));
    (void)world.ray({0, 2, 0}, {0, 4, 0});
    world.watch(true);
    check(Seen([&](auto& to) { world.draw(to, only); }).list.empty(), "And none after the end");
    // A crate that lies there touches the ground.
    world.add(box({1, 1, 1}), {.at = {0, .5f, 0}});
    for (int i = 0; i < 5; ++i)
        world.update(frame);
    check(Seen([&](auto& to) { world.draw(to, only); }).lines(contact) >= 4 * 4, "Four corners");
#if !defined(__EMSCRIPTEN__)
    world.watch(false, true);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < 2000; ++i)
                (void)world.ray({0, 2, 0}, {0, -4, 0});
        });
    for (int i = 0; i < 50; ++i)
        (void)Seen([&](auto& to) { world.draw(to, only); });
    for (auto& thread : threads)
        thread.join();
#endif
}

void things() {
    World world(rules());
    world.add(box({30, 1, 30}, Of::stone), {.at = {0, -.5f, 0}, .motion = Motion::still});
    Character hero(world, {.at = {5, 0, 0}});
    VehicleSettings s;
    s.axle({.at = {.8f, -.2f, 1.4f}, .steer = .6f}).axle({.at = {.8f, -.2f, -1.3f}, .drive = 1});
    Vehicle car(world, world.add(box({1.6f, .6f, 4}), {.at = {-5, 1, 0}, .mass = 1200}), s);
    Water lake(world, {.minimum = {-4, -2, -4}, .maximum = {4, 0, 4}, .flow = {1, 0, 0}});
    for (int i = 0; i < 60; ++i)
        world.update(frame);
    check(Seen([&](auto& to) { hero.draw(to); }).lines({.3f, 1, .4f}) > 60, "A character on the ground is green");
    hero.place({5, 8, 0});
    world.update(frame), world.update(frame);
    check(Seen([&](auto& to) { hero.draw(to); }).lines(yellow) > 60, "And yellow in the air");
    const Seen wheels([&](auto& to) { car.draw(to); });
    check(wheels.stats.triangles >= 4 * 60 && wheels.lines({.4f, .8f, 1}) >= 4, "Four wheels and what they carry");
    check(wheels.lines(vec3(1)) > 40, "And words");
    check(Seen([&](auto& to) { lake.draw(to); }).stats.lines >= 2 * 32 * 33 + 1, "The surface and its flow");
    for (const auto far : {vec3(0, 5000, 0), vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0)}) {
        check(Seen([&](auto& to) { hero.draw(to, {.eye = far}); car.draw(to, {.eye = far}); }).list.empty(), "Nothing from far away");
    }
    std::vector<Piece> bricks;
    for (int i = 0; i < 4; ++i)
        bricks.push_back({.shape = box({1, 1, 1}), .pose = {{float(i), .5f, 0}}, .held = i == 0});
    Breakables walls(world);
    (void)walls.add(Cracks(bricks), {}, {.at = {0, 0, -6}, .motion = Motion::still});
    world.update(frame);
    check(Seen([&](auto& to) { walls.draw(to); }).stats.lines == 3, "Three joints between four bricks");
}
} // namespace

int main() {
    for (const auto& [name, test] : {std::pair("bodies", bodies), std::pair("shapes", shapes), std::pair("joints", joints), std::pair("questions", questions), std::pair("things", things)}) {
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string(name) + " stopped with " + error.what());
        }
    }
    if (!failures)
        std::puts("Physics views: all checks passed");
    return failures ? 1 : 0;
}
