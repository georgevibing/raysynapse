// Saves: a world that goes back goes on as it did, to the last digit, and a damaged save changes nothing.
#include "character.hpp"
#include "vehicle.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <random>

using namespace engine::physics;

namespace {
int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "FAILED: " << label << '\n';
        ++failures;
    }
}
constexpr float sixtieth = 1.f / 60;

// Everything at once: piles, joints of all kinds, a door with a motor, a lift, a trigger, someone who walks and a car.
struct Yard {
    enum Tag : std::uint64_t { floor = 1, crate, stone, plank, ring, lamp, panel, lift, zone, body, late };
    static Shape shape(std::uint64_t tag) {
        switch (tag) {
        case floor:
            return box({200, 1, 200});
        case crate:
            return box({.5f, .5f, .5f});
        case stone: {
            const glm::vec3 corners[] = {{-.3f, 0, -.2f}, {.3f, .1f, -.2f}, {0, .5f, 0}, {.1f, 0, .4f}, {-.2f, .3f, .2f}, {.2f, .4f, .1f}};
            return hull(corners);
        }
        case plank:
            return compound({{box({2, .1f, .3f}), {}}, {box({.1f, .4f, .3f}), {.at = {.8f, -.2f, 0}}}, {box({.1f, .4f, .3f}), {.at = {-.8f, -.2f, 0}}}});
        case ring:
            return ball(.25f);
        case lamp:
            return cylinder(.3f, .2f);
        case panel:
            return box({1, 2, .1f});
        case lift:
            return box({2, .2f, 2});
        case zone:
            return box({3, 3, 3});
        case body:
            return box({1.8f, .6f, 4});
        default:
            return capsule(1, .25f);
        }
    }
    World world;
    std::vector<Body> crates, chain;
    std::vector<Joint> ropes;
    Body up, door, car;
    Joint hinge, piston;
    std::optional<Character> hero;
    std::optional<Vehicle> vehicle;

    explicit Yard(int threads = 0) : world({.bodies = 1000, .threads = threads}) {
        world.add(shape(floor), {.at = {0, -.5f, 0}, .motion = Motion::still, .tag = floor});
        for (int i = 0; i < 120; ++i) {
            const auto kind = i % 3 == 0 ? stone : i % 7 == 0 ? plank : crate;
            crates.push_back(world.add(shape(kind), {.at = {float(i % 5) * .45f, .4f + .55f * float(i / 5), .1f * float(i % 4)}, .tag = kind}));
        }
        Body above;
        for (int i = 0; i < 8; ++i) {
            const auto one = world.add(shape(ring), {.at = {6, 6 - .6f * float(i), 0}, .mass = 3, .tag = ring});
            if (above)
                ropes.push_back(i % 2 ? world.join(above, one, Pin{.at = {6, 6.3f - .6f * float(i), 0}})
                                      : world.join(above, one, Limb{.at = {6, 6.3f - .6f * float(i), 0}, .swing = .5f, .friction = .2f}, {.rounds = 20}));
            else
                world.join(one, {}, Weld{});
            chain.push_back(above = one);
        }
        const auto light = world.add(shape(lamp), {.at = {8, 3, 0}, .mass = 5, .tag = lamp});
        ropes.push_back(world.join(light, chain[2], Rope{.a = {8, 3, 0}, .b = {6, 4.8f, 0}}, {.force = 900}));
        door = world.add(shape(panel), {.at = {-4, 1, 0}, .mass = 25, .tag = panel});
        hinge = world.join(door, {}, Hinge{.at = {-4.5f, 1, 0}, .lowest = -1.5f, .highest = 1.5f, .friction = .1f});
        world.motor(hinge, 1, 40);
        const auto head = world.add(shape(crate), {.at = {-7, 1, 0}, .mass = 10, .tag = crate});
        piston = world.join(head, {}, Slider{.axis = {0, 1, 0}, .lowest = -.5f, .highest = 1});
        world.aim(piston, .8f, 500);
        up = world.add(shape(lift), {.at = {0, .2f, 8}, .motion = Motion::driven, .tag = lift});
        world.add(shape(zone), {.at = {0, 1, 8}, .motion = Motion::still, .trigger = true, .tag = zone});
        hero.emplace(world, CharacterSettings{.at = {0, .5f, 8}});
        car = world.add(shape(body), {.at = {20, .8f, -20}, .mass = 1400, .tag = body});
        VehicleSettings s;
        s.axle({.at = {.8f, -.35f, 1.4f}, .steer = .6f});
        s.axle({.at = {.8f, -.35f, -1.3f}, .drive = 1, .hold = 1});
        vehicle.emplace(world, car, s);
    }
    // What a game does. It depends on nothing but the time.
    void play(int from, int count) {
        for (int i = from; i < from + count; ++i) {
            const float time = float(i) * sixtieth;
            const float wave = float(i % 240) / 240;
            world.drive(up, {{0, .2f + 2 * (wave < .5f ? wave : 1 - wave), 8}});
            if (hero) {
                hero->move(i % 200 < 100 ? glm::vec3(1.5f, 0, .5f) : glm::vec3(-1.5f, 0, -.5f));
                hero->crouch(i % 170 > 120);
                if (i % 90 == 0)
                    hero->jump();
            }
            if (vehicle)
                vehicle->drive(i % 400 < 300 ? 1.f : -1.f, time > 4 ? .6f : -.3f);
            if (i % 60 == 30) {
                world.push(crates[std::size_t(i) % crates.size()], {20, 200, 5});
                const auto more = world.add(shape(late), {.at = {.5f, 15, .2f}, .spin = {1, 2, 3}, .tag = late});
                world.push(more, {0, -50, 0});
            }
            if (i % 100 == 50)
                world.remove(crates[std::size_t(i / 10)]);
            if (i == 200)
                world.remove(ropes[4]);
            if (i % 120 == 60)
                world.motor(hinge, i % 240 == 60 ? -1.f : 1.f, 40);
            if (i == 260)
                world.belt(crates[1], {1, 0, 0}), world.gravity(crates[2], .5f), world.shape(crates[4], shape(ring));
            world.update(sixtieth);
        }
    }
    // All places and speeds, bit by bit.
    [[nodiscard]] std::uint64_t sum() const {
        std::uint64_t out = 14695981039346656037u;
        const auto add = [&](float value) { out = (out ^ std::bit_cast<std::uint32_t>(value)) * 1099511628211u; };
        for (const auto one : world.bodies()) {
            const auto pose = world.exact(one);
            const auto speed = world.velocity(one), spin = world.spin(one);
            for (int i = 0; i < 3; ++i)
                add(pose.at[i]), add(speed[i]), add(spin[i]);
            add(pose.turn.w), add(pose.turn.x), add(pose.turn.y), add(pose.turn.z), add(float(world.tag(one)));
        }
        if (hero)
            add(hero->exact().x), add(hero->exact().y), add(hero->where().y);
        if (vehicle)
            add(vehicle->turns()), add(vehicle->wheel(2).spin);
        add(world.value(hinge)), add(world.value(piston));
        return out;
    }
};

void goesBack() {
    for (const int threads : {0, 3}) {
        Yard yard(threads);
        yard.play(0, 150);
        const auto save = yard.world.save();
        const auto then = yard.sum();
        const auto bodies = yard.world.bodies();
        yard.play(150, 300);
        const auto end = yard.sum();
        check(end != then, "It moves");
        const auto made = yard.world.add(ball(.2f), {.at = {0, 30, 0}, .tag = Yard::late});
        check(yard.world.load(save), "A world goes back");
        check(yard.sum() == then, "All is where it was");
        check(yard.world.bodies() == bodies, "Under the same handles");
        check(!yard.world.alive(made) && yard.world.alive(yard.crates[20]) && yard.world.alive(yard.ropes[4]), "What was made since is gone, and what went is back");
        yard.play(150, 300);
        check(yard.sum() == end, "And it goes on as it did");
        check(yard.world.load(save) && yard.world.load(save), "Twice");
        yard.play(150, 300);
        check(yard.sum() == end, "And once more");
        for (const auto& problem : yard.world.problems())
            check(false, problem);
        if (threads)
            continue;
        // From a file, in a game that has just begun.
        const auto bytes = save.bytes();
        Yard other;
        check(other.world.load(Save(bytes), Yard::shape), "A new world takes it from a file");
        check(other.sum() == then, "All is where it was in the other one");
        check(other.world.save().bytes() == bytes, "And it saves the same bytes");
        other.play(150, 300);
        check(other.sum() == end, "And goes on as the other one did");
        const auto late = save.bytes();
        Yard third;
        third.play(0, 77);
        check(third.world.load(Save(late), Yard::shape) && third.sum() == then, "Also in the middle of another game");
        third.play(150, 300);
        check(third.sum() == end, "Which then goes the same way");
        // On every computer and in a browser.
        std::uint64_t sum = 14695981039346656037u;
        for (const auto byte : other.world.save().bytes())
            sum = (sum ^ std::uint64_t(byte)) * 1099511628211u;
        constexpr std::uint64_t everywhere = 10564260036990588999u;
        check(sum == everywhere, "The save has the sum " + std::to_string(sum) + ". Every platform has " + std::to_string(everywhere));
    }
}
void between() {
    // Between two steps, where() stays the same, and what was wanted still happens.
    World world;
    world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    const auto one = world.add(ball(.3f), {.at = {0, 4, 0}});
    const auto door = world.add(box({1, 1, 1}), {.at = {5, 1, 0}, .motion = Motion::driven});
    world.update(.107f);
    world.drive(door, {{5, 2, 0}});
    const auto place = world.where(one);
    const auto save = world.save();
    const auto steps = world.steps();
    world.update(.5f);
    const auto wall = world.add(box({1, 9, 9}), {.at = {9, 0, 0}, .motion = Motion::still});
    check(world.load(save) && world.where(one) == place && world.steps() == steps, "A moment between two steps comes back");
    check(!world.alive(wall) && !world.ray({7, 1, 0}, {5, 0, 0}), "A wall that was built since is gone");
    for (int i = 0; i < 2; ++i) {
        check(world.moved().size() == 3 && world.moved()[0].placed && world.moved()[1].pose == place, i ? "And after the next update" : "moved() names everything after a load");
        world.update(0);
    }
    world.update(sixtieth * 2);
    check(world.exact(door).at.y > 1.5f, "A lift goes on to where it was sent");
    check(!world.load(Save{}), "An empty save changes nothing");

    // News of what was does not come back, and what touches still touches.
    for (int i = 0; i < 300; ++i)
        world.update(sixtieth);
    const auto lies = world.save();
    world.update(sixtieth);
    world.place(one, {{0, 9, 0}});
    world.update(sixtieth);
    check(world.load(lies) && world.contacts().empty() && world.touching(one).size() == 1, "It touches the floor again");
    world.update(sixtieth);
    check(world.contacts().empty(), "Without news of it");
    check(world.remove(world.touching(one)[0]) && !world.awake(door), "The floor can go");
    world.update(sixtieth);
    check(world.contacts().size() == 1 && world.contacts()[0].type == Contact::Type::ended, "Then it ends");

    // From inside a step.
    unsigned refused = 0;
    world.update(sixtieth, [&](float) { refused += !world.load(lies), refused += !world.save(); });
    check(refused == 2, "Not in the middle of an update");
}
void leavers() {
    Yard yard;
    yard.play(0, 60);
    const auto save = yard.world.save();
    yard.hero.reset();
    yard.vehicle.reset();
    yard.play(60, 30);
    check(yard.world.load(save), "It goes back without the character and the vehicle that are gone");
    check(yard.world.alive(yard.car), "The car body is there without its wheels");
    yard.play(60, 60);
    yard.hero.emplace(yard.world, CharacterSettings{.at = {3, 0, 8}});
    check(!yard.world.load(save), "A new character has to go first");
    yard.hero.reset();
    check(yard.world.load(save), "Then it works");
    yard.play(60, 60);

    // The body of a car that was made since goes, and the car with it.
    Yard more;
    const auto before = more.world.save();
    const auto body = more.world.add(Yard::shape(Yard::body), {.at = {30, .8f, 0}, .mass = 1000});
    VehicleSettings s;
    s.axle({.at = {.8f, -.35f, 1.4f}, .steer = .6f});
    s.axle({.at = {.8f, -.35f, -1.3f}, .drive = 1});
    Vehicle car(more.world, body, s);
    more.play(0, 20);
    check(more.world.load(before) && !more.world.alive(body), "A car that was made since goes");
    car.drive(1, 0);
    more.play(0, 20);
    check(car.speed() == 0, "Its vehicle does nothing any more");
}
bool says(const World& world, const std::string& part) {
    return std::ranges::any_of(world.problems(), [&](const std::string& problem) { return problem.contains(part); });
}
void damaged() {
    Yard yard;
    yard.play(0, 100);
    const auto bytes = yard.world.save().bytes();
    yard.play(100, 20);
    const auto now = yard.sum();
    std::mt19937 random(7);
    unsigned taken = 0;
    for (int i = 0; i < 400; ++i) {
        auto wrong = bytes;
        const auto at = i < 64 ? std::size_t(i) : random() % wrong.size();
        if (i % 4 == 3)
            wrong.resize(at);
        else
            wrong[at] ^= std::byte(1u << random() % 8);
        taken += yard.world.load(Save(wrong), Yard::shape);
    }
    check(taken == 0, "No damaged save is taken, but " + std::to_string(taken) + " were");
    check(!yard.world.load(Save(std::span<const std::byte>{})), "Nor one without bytes");
    auto other = bytes;
    other[4] ^= std::byte(1);
    check(!yard.world.load(Save(other)) && says(yard.world, "another version"), "One of another version says so");
    check(yard.sum() == now, "And the world is as it was");

    World empty({.bodies = 1000});
    check(!empty.load(Save(bytes)) && says(empty, "give load() the shape"), "Without the shapes it says what to do");
    check(!empty.load(Save(bytes), [](std::uint64_t) { return ball(1); }) && says(empty, "not the one"), "A wrong shape too");
    check(empty.bodies().empty(), "And nothing was made");
    check(empty.load(Save(bytes), Yard::shape), "With them, an empty world takes it");
    World small({.bodies = 50});
    check(!small.load(Save(bytes), Yard::shape) && says(small, "Raise Settings::bodies"), "A small world says that it is too small");
}
void times() {
    for (const int count : {100, 1000, 5000}) {
        World world;
        world.add(box({200, 1, 200}), {.at = {0, -.5f, 0}, .motion = Motion::still});
        for (int i = 0; i < count; ++i)
            world.add(box({.5f, .5f, .5f}), {.at = {float(i % 25) * .6f, .4f + .6f * float(i / 625), float(i / 25 % 25) * .6f}, .canSleep = false});
        for (int i = 0; i < 120; ++i)
            world.step();
        const auto time = [](auto&& work) {
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 20; ++i)
                work();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20;
        };
        Save save;
        const double first = time([&] { world.gravity(world.bodies()[1], 1), save = world.save(); });
        const double next = time([&] { save = world.save(); });
        const double load = time([&] { world.load(save); });
        std::printf("%d bodies: save %.3f ms, the next one %.3f ms, load %.3f ms, %.0f kB in a file\n", count, first, next, load, double(save.bytes().size()) / 1000);
    }
}
} // namespace

int main(int count, char** words) {
    if (count > 1 && std::string_view(words[1]) == "--time") {
        times();
        return 0;
    }
    goesBack();
    between();
    leavers();
    damaged();
    if (failures)
        return 1;
    std::cout << "Saves: all checks passed\n";
}
