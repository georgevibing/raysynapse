// Destructible objects: attachment, collapse, momentum and save games.
#include "breakable.hpp"
#include "notes.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>

using namespace raysynapse::physics;

namespace {
int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        ++failures;
    }
}
constexpr float sixtieth = 1.f / 60;
template <class Work> bool refused(Work&& work, const std::string& part) {
    try {
        work();
    } catch (const std::invalid_argument& error) {
        return std::string(error.what()).contains(part);
    }
    return false;
}

// A wall of blocks, `across` by `up`, that stands on its origin.
std::vector<Piece> blocks(int across, int up, glm::vec3 size = {.4f, .4f, .2f}) {
    std::vector<Piece> out;
    for (int y = 0; y < up; ++y)
        for (int x = 0; x < across; ++x)
            out.push_back({box(size), {{(float(x) - .5f * float(across - 1)) * size.x, (float(y) + .5f) * size.y, 0}}});
    return out;
}
// Hulls that fill a box and meet at slanted faces, as a tool for modelling cuts them.
std::vector<Piece> shards() {
    std::vector<Piece> out;
    const glm::vec3 half{.15f, .2f, .15f}, inner{.03f, -.05f, .02f};
    for (int corner = 0; corner < 6; ++corner) { // One pyramid on each side of the box, all with their tip inside.
        const int axis = corner / 2;
        const float side = corner % 2 ? 1.f : -1.f;
        std::vector<glm::vec3> points{inner};
        for (int i = 0; i < 4; ++i) {
            glm::vec3 p;
            p[axis] = side * half[axis];
            p[(axis + 1) % 3] = (i & 1 ? 1.f : -1.f) * half[(axis + 1) % 3];
            p[(axis + 2) % 3] = (i & 2 ? 1.f : -1.f) * half[(axis + 2) % 3];
            points.push_back(p);
        }
        glm::vec3 middle{0};
        for (const auto& p : points)
            middle += p / 5.f;
        for (auto& p : points)
            p -= middle;
        out.push_back({hull(points), {middle + glm::vec3(0, half.y, 0)}});
    }
    return out;
}
World ground() {
    World world;
    world.add(box({60, 1, 60}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    return world;
}
struct Scene {
    World world = ground();
    Breakables things{world};
    std::vector<Broke> news;
    void play(int frames) {
        for (int i = 0; i < frames; ++i) {
            world.update(sixtieth);
            things.update(sixtieth);
            news.insert(news.end(), things.broke().begin(), things.broke().end());
        }
    }
    [[nodiscard]] int standing(Thing thing, std::size_t pieces) const {
        int count = 0;
        for (std::uint32_t i = 0; i < pieces; ++i)
            count += things.body(thing, i) && world.motion(things.body(thing, i)) == Motion::still;
        return count;
    }
};

void bonds() {
    const auto wall = blocks(6, 4);
    const auto found = bondsOf(wall);
    check(found.size() == 5 * 4 + 6 * 3, "Neighbours hold each other, and not those across a corner: " + std::to_string(found.size()));
    check(std::ranges::all_of(found, [](const Bond& bond) { return bond.strength > .8f && bond.strength < 1.2f; }), "Equal faces, equal joints");
    check(glm::distance(found[0].at, glm::vec3(-.8f, .2f, 0)) < .01f, "In the middle of the face");
    const auto cut = shards();
    check(bondsOf(cut).size() == 12, "Six pyramids share twelve faces: " + std::to_string(bondsOf(cut).size()));
    auto open = wall;
    for (auto& piece : open)
        piece.pose.at.x *= 1.1f; // 4 cm between the columns.
    check(bondsOf(open).size() == 6 * 3 && bondsOf(open, .05f).size() >= 38, "A gap parts them, unless it is allowed");
    const Cracks cracks(open);
    check(cracks.bonds().size() == 6 * 3 + 5, "What hangs on nothing hangs on the nearest");
    check(cracks.whole().volume() > .76f && cracks.whole().volume() < .78f, "All of it as one");

    check(refused([] { Cracks(std::vector<Piece>{}); }, "at least one piece"), "Nothing cannot break");
    check(refused([] { Cracks(std::vector<Piece>{{Shape{}}}); }, "Piece 0"), "A piece without a shape");
    check(refused([&] { Cracks(wall, std::vector<Bond>{{0, 99}}); }, "joint"), "A joint with nobody");
    World world = ground();
    Breakables things(world);
    check(refused([&] { things.add({}, {}, {}); }, "Cracks are empty"), "Without cracks");
    check(refused([&] { things.add(cracks, {.strength = 0}, {}); }, "strength"), "Without strength");
    check(refused([&] { things.add(cracks, {.tap = 2}, {}); }, "BreakSettings::tap is 2"), "A tap of more than the strength");
    check(refused([&] { things.add(cracks, {}, {.motion = Motion::driven}); }, "Motion::still or Motion::moving"), "A lift that breaks");
    check(world.stats().bodies == 1 && !things.remove({}) && !things.body({}), "Nothing came of it");
}
void walls() {
    const Cracks wall(blocks(6, 6));
    Scene s;
    const auto thing = s.things.add(wall, {.strength = 20}, {.motion = Motion::still, .mass = 54, .tag = 7});
    check(s.things.whole(thing) && s.world.stats().bodies == 2, "One body while it is whole");
    const auto ball_ = s.world.add(ball(.15f), {.at = {0, 1.4f, -2}, .mass = 5, .velocity = {0, 1, 2}});
    s.play(90);
    check(s.things.whole(thing) && s.news.empty(), "A weak throw breaks nothing");
    for (int i = 0; i < 40; ++i) { // Taps, each of a tenth of its strength.
        s.world.place(ball_, {{0, 1.4f, -.4f}});
        s.world.velocity(ball_, {0, 0, .45f});
        s.play(30);
    }
    check(s.things.whole(thing), "Nor do forty taps");

    s.world.place(ball_, {{0, 1.4f, -2}});
    s.world.velocity(ball_, {0, .8f, 14});
    s.play(30);
    check(!s.things.whole(thing) && !s.news.empty() && s.news[0].first && s.news[0].tag == 7 && std::abs(s.news[0].at.y - 1.4f) < .2f, "A hard one makes a hole");
    const int left = s.standing(thing, 36);
    check(left >= 24 && left < 36, "And the rest stands: " + std::to_string(left));
    check(s.world.velocity(ball_).z > 1 && s.world.velocity(ball_).z < 13 && s.world.exact(ball_).at.z > .3f, "The ball goes on, slower: " + std::to_string(s.world.velocity(ball_).z));
    std::printf("  A ball of 5 kg at 14 m/s takes %d of 36 blocks out and goes on with %.1f m/s\n", 36 - left, double(s.world.velocity(ball_).z));
    s.play(200);
    check(s.standing(thing, 36) == left, "Nothing more falls by itself");
    for (std::uint32_t i = 0; i < 36; ++i)
        if (s.world.motion(s.things.body(thing, i)) == Motion::moving)
            check(!s.world.awake(s.things.body(thing, i)) && s.things.where(thing, i).at.y > .05f, "What broke off lies still: " + std::to_string(s.things.where(thing, i).at.y));
    check(s.things.part(s.things.body(thing, 0)).thing == thing && s.things.part(ball_).pieces.empty(), "Whose body it is");

    // Without its foot, all of it falls.
    Scene foot;
    const auto tower = foot.things.add(Cracks(blocks(1, 5)), {.strength = 5}, {.motion = Motion::still, .mass = 15});
    check(foot.things.hit(foot.things.body(tower, 0), {0, 0, 60}, {0, .2f, -.1f}), "A bullet hits");
    foot.play(120);
    check(foot.standing(tower, 5) <= 1 && foot.things.where(tower, 4).at.y < 1.4f, "The top falls: " + std::to_string(foot.things.where(tower, 4).at.y));
    // A heavy striker passes through a fence.
    Scene fence;
    const auto rail = fence.things.add(Cracks(blocks(8, 3, {.3f, .3f, .05f})), {.strength = 100}, {.motion = Motion::still, .mass = 60});
    const auto car = fence.world.add(box({1.8f, 1, 4}), {.at = {0, .55f, -5}, .mass = 1400, .velocity = {0, 0, 15}, .drag = 0});
    fence.play(40);
    const float speed = fence.world.velocity(car).z;
    check(speed > 10 && !fence.things.whole(rail), "A car goes on through a fence: " + std::to_string(speed));
    check(fence.things.remove(rail) && fence.world.stats().bodies == 2 && !fence.things.alive(rail), "All pieces go with it");
}
void vases() {
    const Cracks vase(shards());
    Scene s;
    const auto low = s.things.add(vase, {.strength = 4, .shatters = true}, {.at = {0, .03f, 0}, .mass = 2});
    const auto high = s.things.add(vase, {.strength = 4, .shatters = true}, {.at = {2, 1.5f, 0}, .mass = 2});
    s.play(20);
    check(s.things.whole(low) && s.things.whole(high), "Whole in the air and after a small fall");
    s.play(240);
    check(s.things.whole(low) && !s.things.whole(high) && s.news.size() == 1 && s.news[0].thing == high, "A long fall breaks it");
    float weight = 0;
    std::vector<Body> parts;
    for (std::uint32_t i = 0; i < 6; ++i) {
        parts.push_back(s.things.body(high, i));
        weight += s.world.mass(parts.back());
        check(s.things.where(high, i).at.y < .4f && s.things.where(high, i).at.y > 0, "The pieces lie there: " + std::to_string(s.things.where(high, i).at.y));
    }
    std::ranges::sort(parts, {}, &Body::slot);
    check(std::ranges::adjacent_find(parts) == parts.end() && std::abs(weight - 2) < .01f, "All six on their own, with the weight of the whole: " + std::to_string(weight));

    // In the air, nothing but the blow changes how all of it moves.
    World sky({.gravity = {0, 0, 0}});
    Breakables things(sky);
    const auto spins = things.add(vase, {.strength = 1}, {.mass = 2, .velocity = {3, 0, 0}, .spin = {0, 4, 1}, .drag = 0, .spinDrag = 0});
    const auto middle = [&] {
        glm::vec3 at{0};
        for (std::uint32_t i = 0; i < 6; ++i)
            at += sky.centre(things.body(spins, i)) * vase.pieces()[i].shape.volume() / vase.whole().volume();
        return at;
    };
    sky.step();
    const auto from = middle();
    check(things.hit(things.body(spins), {0, 0, 8}, sky.centre(things.body(spins)) + glm::vec3(0, 0, -.15f)) && !things.whole(spins), "A bullet breaks it in flight");
    for (int i = 0; i < 60; ++i)
        sky.step(), things.update(sixtieth);
    const auto way = middle() - from;
    check(std::abs(way.x - 3) < .05f && std::abs(way.y) < .05f && way.z > 2 && way.z < 4, "The pieces fly on together: " + std::to_string(way.x) + " " + std::to_string(way.y) + " " + std::to_string(way.z));
}
void blows() {
    // Small blows add up when BreakSettings::tap is 0.
    for (const float tap : {0.f, .15f}) {
        Scene s;
        const auto thing = s.things.add(Cracks(blocks(6, 6)), {.strength = 20, .tap = tap}, {.motion = Motion::still, .mass = 54});
        const auto ball_ = s.world.add(ball(.15f), {.at = {0, 1.4f, -2}, .mass = 5});
        for (int i = 0; i < 40; ++i) {
            s.world.place(ball_, {{0, 1.4f, -.4f}});
            s.world.velocity(ball_, {0, 0, .45f});
            s.play(30);
        }
        check(s.things.whole(thing) == (tap > 0), "Forty small blows with a tap of " + std::to_string(tap));
    }
    // A blow is passed on in full, less what breaks the joints.
    World sky({.gravity = {0, 0, 0}});
    Breakables things(sky);
    const auto vase = things.add(Cracks(shards()), {.strength = 1}, {.mass = 2, .drag = 0});
    things.hit(things.body(vase), {0, 0, 400}, sky.centre(things.body(vase)));
    float given = 0;
    for (std::uint32_t i = 0; i < 6; ++i)
        if (std::uint32_t first = 0; things.body(vase, i)) {
            while (things.body(vase, first) != things.body(vase, i))
                ++first;
            given += first == i ? sky.mass(things.body(vase, i)) * sky.velocity(things.body(vase, i)).z : 0;
        }
    check(!things.whole(vase) && std::abs(given - 399) < 4, "The pieces get the whole blow: " + std::to_string(given));
}
void roofs() {
    // A bridge on two pillars. One goes.
    std::vector<Piece> bridge;
    for (int i = 0; i < 9; ++i)
        bridge.push_back({box({.5f, .3f, 1}), {{float(i - 4) * .5f, 2.15f, 0}}});
    for (const float x : {-2.f, 2.f})
        for (int i = 0; i < 4; ++i)
            bridge.push_back({box({.5f, .5f, 1}), {{x, .25f + .5f * float(i), 0}}});
    const Cracks cracks(bridge);
    for (const float carries : {0.f, 1500.f, 650.f}) {
        Scene s;
        const auto thing = s.things.add(cracks, {.strength = 30, .carries = carries}, {.motion = Motion::still, .mass = 1700});
        s.play(60);
        const auto name = " with " + std::to_string(int(carries));
        check(s.things.whole(thing), "It carries itself" + name);
        s.things.hit(s.things.body(thing), {0, 0, 200}, {2, .5f, -.5f});
        s.play(1);
        check(!s.things.whole(thing), "A pillar breaks" + name);
        s.play(240);
        const bool hangs = s.things.where(thing, 6).at.y > 2.1f;
        check(hangs == (carries != 650), "The end of the bridge" + name + (hangs ? " hangs" : " is down"));
    }
}
void blasts() {
    Scene s;
    const Cracks wall(blocks(8, 6));
    const auto near = s.things.add(wall, {.strength = 60}, {.at = {0, 0, 1}, .motion = Motion::still, .mass = 400});
    const auto far = s.things.add(wall, {.strength = 60}, {.at = {0, 0, 12}, .motion = Motion::still, .mass = 400});
    check(s.things.blast({0, 1, 0}, 5, 3000) > 0, "A bomb throws pieces");
    float fastest = 0;
    for (std::uint32_t i = 0; i < 48; ++i)
        fastest = std::max(fastest, glm::length(s.world.velocity(s.things.body(near, i))));
    check(fastest > 5 && fastest < 80, "Not faster than a bomb does: " + std::to_string(fastest));
    s.play(1);
    check(s.news.size() == 1 && !s.things.whole(near) && s.things.whole(far), "Only what is near");
    s.play(300);
    check(s.world.problems().empty(), "Without a problem");
}
void limits() {
    World world = ground();
    Breakables things(world, 20);
    const Cracks wall(blocks(8, 6, {.2f, .2f, .2f}));
    const auto first = things.add(wall, {.strength = 5, .shatters = true}, {.motion = Motion::still, .mass = 100});
    things.hit(things.body(first), {0, 0, 50}, {0, .5f, -.1f});
    check(things.loose() > 38, "Everything is loose");
    world.update(sixtieth), things.update(sixtieth);
    check(things.loose() == 20, "At most so many stay: " + std::to_string(things.loose()));
    int going = 0;
    for (std::uint32_t i = 0; i < 48; ++i)
        going += things.size(first, i) < 1 && things.size(first, i) > 0 && !things.body(first, i);
    check(going > 15, "The others get smaller");
    for (int i = 0; i < 40; ++i)
        world.update(sixtieth), things.update(sixtieth);
    int gone = 0;
    for (std::uint32_t i = 0; i < 48; ++i)
        gone += things.size(first, i) == 0;
    check(gone == going, "And go");
    const auto second = things.add(wall, {.strength = 5, .shatters = true, .life = .5f}, {.at = {5, 0, 0}, .motion = Motion::still, .mass = 100});
    things.hit(things.body(second), {0, 0, 50}, {5, .5f, -.1f});
    for (int i = 0; i < 80; ++i)
        world.update(sixtieth), things.update(sixtieth);
    check(things.size(second, 40) == 0, "Or after their time");
    // The caller removes a piece.
    for (std::uint32_t i = 0; i < 48; ++i)
        if (things.body(first, i) && world.motion(things.body(first, i)) == Motion::moving) {
            check(world.remove(things.body(first, i)), "A piece can be taken away");
            things.update(sixtieth);
            check(things.size(first, i) == 0 && !things.body(first, i), "And is gone");
            break;
        }

    // A splinter beside a block: the smallest mass is a milligram.
    Breakables dust(world);
    const auto crumb = dust.add(Cracks(std::vector<Piece>{{box({1, 1, 1})}, {box({.001f, .001f, .001f}), {{.5005f, 0, 0}}}}), {.strength = 1}, {.at = {0, 20, 0}, .mass = 1});
    dust.hit(dust.body(crumb), {0, 0, 50}, {.5f, 20, 0});
    check(dust.body(crumb, 1) && world.mass(dust.body(crumb, 1)) >= 1e-6f, "A splinter keeps a mass");

    // The capacity of the world is exhausted.
    World small({.bodies = 12});
    Breakables few(small);
    const auto thing = few.add(wall, {.strength = 5, .shatters = true}, {.motion = Motion::still, .mass = 100});
    few.hit(few.body(thing), {0, 0, 50}, {0, .5f, -.1f});
    for (int i = 0; i < 60; ++i)
        small.update(sixtieth), few.update(sixtieth);
    check(!small.problems().empty() && small.stats().bodies <= 12, "A full world loses pieces and says so");
}

std::vector<float> look(const Breakables& things, std::span<const Thing> all, std::uint32_t pieces) {
    std::vector<float> out;
    for (const auto thing : all)
        for (std::uint32_t i = 0; i < pieces; ++i) {
            const auto at = things.where(thing, i);
            for (const float value : {at.at.x, at.at.y, at.at.z, at.turn.x, at.turn.y, at.turn.z, things.size(thing, i)})
                out.push_back(value);
        }
    return out;
}
struct Site {
    World world = ground();
    Breakables things{world, 30};
    Cracks wall{blocks(6, 5)}, vase{shards()};
    std::vector<Thing> walls;
    std::vector<Body> balls;
    void build() {
        for (int i = 0; i < 3; ++i)
            walls.push_back(things.add(wall, {.strength = 15, .carries = 300}, {.at = {0, 0, float(i) * 2}, .motion = Motion::still, .mass = 250}));
        things.add(vase, {.strength = 3, .shatters = true}, {.at = {0, 2, 2}, .mass = 2});
        balls.push_back(world.add(ball(.2f), {.at = {.3f, 1.2f, -3}, .mass = 20, .velocity = {0, 1, 15}, .tag = 5}));
    }
    void play(int from, int count) {
        for (int i = from; i < from + count; ++i) {
            if (i == 90)
                things.blast({1, .5f, 5}, 3, 2000);
            world.update(sixtieth);
            things.update(sixtieth);
        }
    }
};
void shifts() {
    // A wall with a hole, while the loose blocks lie, shrink and go.
    Scene s;
    s.things = Breakables(s.world, 4);
    const auto thing = s.things.add(Cracks(blocks(5, 5)), {.strength = 20}, {.motion = Motion::still, .mass = 54});
    s.things.blast({0, 1, -.5f}, 2, 400);
    s.play(5);
    std::vector<Pose> before;
    for (std::uint32_t i = 0; i < 25; ++i)
        before.push_back(s.things.where(thing, i));
    const glm::vec3 by{2048, -16, 512};
    s.world.shift(by);
    float apart = 0;
    for (std::uint32_t i = 0; i < 25; ++i)
        apart = std::max(apart, glm::distance(s.things.where(thing, i).at, before[i].at + by));
    check(!s.things.whole(thing) && apart < .001f, "All pieces move with the world: " + std::to_string(apart));
}
void goesBack() {
    for (const int moment : {5, 14, 40, 95}) {
        const auto when = " at " + std::to_string(moment);
        Site s;
        s.build();
        s.play(0, moment);
        const auto save = s.world.save();
        const auto own = s.things.save();
        const auto then = look(s.things, s.walls, 30);
        s.play(moment, 150);
        const auto end = look(s.things, s.walls, 30);
        check(s.things.load(save, own) && look(s.things, s.walls, 30) == then, "It goes back" + when);
        s.play(moment, 150);
        check(look(s.things, s.walls, 30) == end, "And breaks the same way" + when);

        // From files, in a new session.
        Site next;
        next.things.know(next.wall), next.things.know(next.vase);
        const auto shape = [&](std::uint64_t tag) { return tag == 5 ? ball(.2f) : Shape{}; };
        check(next.things.load(Save(save.bytes()), own, shape) && look(next.things, s.walls, 30) == then, "Also from a file" + when);
        next.play(moment, 150);
        check(look(next.things, s.walls, 30) == end, "And goes on" + when);

        auto wrong = own;
        wrong[wrong.size() / 2] ^= std::byte(1);
        Site other;
        other.things.know(other.vase), other.things.know(other.wall);
        check(!s.things.load(save, wrong) && !s.things.load(save, {}) && !other.things.load(Save(save.bytes()), own, shape) && look(s.things, s.walls, 30) == end, "Damaged ones and other cracks change nothing" + when);
    }
}
// The data of Breakables::save() in format 1, which has no BreakSettings::tap.
std::vector<std::byte> older(std::vector<std::byte> bytes, float tap) {
    bytes.resize(bytes.size() - sizeof(std::uint64_t)); // The checksum.
    bytes[4] = std::byte(1);
    const auto found = std::ranges::search(bytes, std::bit_cast<std::array<std::byte, sizeof(float)>>(tap));
    check(!found.empty(), "The save has the tap");
    bytes.erase(found.begin(), found.end());
    detail::Notes out;
    for (auto byte : bytes)
        out(byte);
    return out.sealed();
}
void loadsOlder() {
    Scene s;
    const auto thing = s.things.add(Cracks(blocks(5, 5)), {.strength = 20, .tap = .3456f}, {.motion = Motion::still, .mass = 54});
    s.things.blast({0, 1, -.5f}, 2, 400);
    s.play(5);
    const auto world = s.world.save();
    const auto own = s.things.save();
    const auto then = look(s.things, std::span(&thing, 1), 25);
    s.play(30);
    check(s.things.load(world, older(own, .3456f)) && look(s.things, std::span(&thing, 1), 25) == then, "A save of format 1 loads");
}
void sameness() {
    Site s;
    s.build();
    s.play(0, 300);
    std::uint64_t sum = 14695981039346656037u;
    for (const float value : look(s.things, s.walls, 30))
        sum = (sum ^ std::bit_cast<std::uint32_t>(value)) * 1099511628211u;
    constexpr std::uint64_t everywhere = 12378212748978959543u;
    check(sum == everywhere, "The result is " + std::to_string(sum) + ". Every platform has " + std::to_string(everywhere));
}
void times() {
    const auto ms = [](auto&& work) {
        const auto start = std::chrono::steady_clock::now();
        work();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    for (const int side : {10, 22, 32}) {
        const auto pieces = blocks(side, side, {.2f, .2f, .2f});
        Cracks wall;
        const double cut = ms([&] { wall = Cracks(pieces); });
        World world({.threads = 0});
        world.add(box({200, 1, 200}), {.at = {0, -.5f, 0}, .motion = Motion::still});
        Breakables things(world, 2000);
        Thing thing;
        const double add = ms([&] { thing = things.add(wall, {.strength = 20, .carries = 1e6f}, {.motion = Motion::still}); });
        world.update(sixtieth), things.update(sixtieth);
        const double idle = ms([&] { things.update(sixtieth); });
        const double hit = ms([&] { things.hit(things.body(thing), {0, 0, 400}, {0, float(side) * .1f, -.1f}); });
        const double weigh = ms([&] { things.update(sixtieth); });
        const auto loose = things.loose();
        const double all = ms([&] { things.blast({0, 0, -1}, 50, 20000); });
        std::printf("%d pieces: cracks %.2f ms, add %.2f ms, a frame at rest %.4f ms, a hit with %u loose pieces %.2f ms, weight %.2f ms, all of it at once %.2f ms\n", side * side, cut, add, idle, loose, hit, weigh, all);
    }
}
} // namespace

int main(int count, char** arguments) {
    if (count > 1 && std::string(arguments[1]) == "--time")
        return times(), 0;
    for (const auto test : {bonds, walls, vases, blows, roofs, blasts, limits, shifts, goesBack, loadsOlder, sameness})
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string("Stopped with ") + error.what());
        }
    if (!failures)
        std::puts("Breaks: all checks passed");
    return failures ? 1 : 0;
}
