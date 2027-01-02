// A car, a bike, a tank and a trailer on a flat road, on a hill and over bumps.
#include "vehicle.hpp"
#include "water.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>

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
constexpr float frame = 1.f / 60;
constexpr std::uint64_t everywhere = 11676531927611166389u; // Changes with the version or the settings of Jolt, and then on all platforms.
enum class Mat : std::uint8_t { road, ice, count };

struct Road {
    World world;
    explicit Road(int threads = -1) : world({.materials = {{.id = Mat::ice, .name = "ice", .friction = .05f}}, .bodies = 1000, .threads = threads}) {
        world.add(box({4000, 1, 4000}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    }
};
VehicleSettings four() {
    VehicleSettings s;
    s.axle({.at = {.8f, .34f, 1.35f}, .radius = .34f, .steer = .6f}).axle({.at = {.8f, .34f, -1.35f}, .radius = .34f, .drive = 1, .hold = 1});
    return s;
}
Body chassis(World& world, vec3 at, float mass = 1400) {
    return world.add(box({1.7f, .7f, 4.2f}).moved({.at = {0, .75f, 0}}), {.at = at, .mass = mass});
}
VehicleSettings two() {
    VehicleSettings s{.type = VehicleSettings::Type::bike};
    s.wheels = {{.at = {0, .31f, .75f}, .radius = .31f, .width = .08f, .steer = .5f, .travel = .15f, .spring = 2, .rake = .45f},
                {.at = {0, .31f, -.75f}, .radius = .31f, .width = .12f, .drive = 1, .travel = .15f, .spring = 2.2f}};
    return s;
}
Body frameOf(World& world, vec3 at) { return world.add(box({.35f, .6f, 1.3f}).moved({.at = {0, .7f, 0}}), {.at = at, .mass = 240}); }
VehicleSettings tank() {
    VehicleSettings s{.type = VehicleSettings::Type::tracks};
    for (int i = 0; i < 6; ++i)
        s.axle({.at = {1.3f, .35f, 2 - .8f * float(i)}, .radius = .35f, .width = .4f});
    return s;
}
float up(const World& world, Body body) { return (world.exact(body).turn * vec3(0, 1, 0)).y; }

void run(World& world, float seconds) {
    for (int i = 0; i < int(seconds * 60 + .5f); ++i)
        world.update(frame);
}

void stands() {
    Road road;
    auto& world = road.world;
    for (const auto& [name, settings, body] : {std::tuple{"A car", four(), chassis(world, {0, .05f, 0})}, {"A bike", two(), frameOf(world, {10, .05f, 0})},
                                               {"A tank", tank(), world.add(box({3, 1, 5}).moved({.at = {0, .9f, 0}}), {.at = {20, .05f, 0}, .mass = 9000})}}) {
        Vehicle vehicle(world, body, settings);
        run(world, 4);
        const auto at = world.exact(body);
        check(std::abs(at.at.y) < .05f, std::string(name) + " stands on its wheels: " + std::to_string(at.at.y));
        check(up(world, body) > .998f, std::string(name) + " stands upright: " + std::to_string(up(world, body)));
        const auto place = vec3(at.at.x, 0, at.at.z);
        run(world, 6);
        check(glm::distance(place, vec3(world.exact(body).at.x, 0, world.exact(body).at.z)) < .02f, std::string(name) + " does not creep");
        check(vehicle.grounded(), std::string(name) + " touches the road");
        float load = 0;
        for (unsigned i = 0; i < vehicle.wheels(); ++i) {
            const auto wheel = vehicle.wheel(i);
            load += wheel.load;
            check(glm::distance(wheel.pose.at, at * settings.wheels[i].at) < .06f, std::string(name) + " has its wheel " + std::to_string(i) + " where it was made: " + std::to_string(glm::distance(wheel.pose.at, at * settings.wheels[i].at)));
        }
        if (world.awake(body))
            check(std::abs(load / (world.mass(body) * 9.81f) - 1) < .1f, std::string(name) + " rests on its wheels: " + std::to_string(load / (world.mass(body) * 9.81f)));
    }
}
void drives() {
    Road road;
    auto& world = road.world;
    const auto body = chassis(world, {0, .05f, 0});
    Vehicle car(world, body, four());
    run(world, 1);
    car.drive(1, 0);
    float hundred = 0;
    int highest = 0;
    float slip = 0;
    for (int i = 0; i < 60 * 40; ++i) {
        world.update(frame);
        highest = std::max(highest, car.gear());
        slip = std::max(slip, car.wheel(2).slip);
        if (!hundred && car.speed() > 100 / 3.6f)
            hundred = float(i) / 60;
    }
    const float top = car.speed();
    check(hundred > 5 && hundred < 12, "From 0 to 100 km/h in " + std::to_string(hundred) + " seconds");
    check(top > 40 && top < 75, "Top speed " + std::to_string(top));
    check(highest == 5, "Through all gears: " + std::to_string(highest));
    check(std::abs(world.exact(body).at.x) < 15, "Straight on: " + std::to_string(world.exact(body).at.x));
    check(car.wheel(0).pose.at.y > .2f && std::abs(car.wheel(0).spin * .34f - top) < 2, "Its wheels turn with the road");
    // Brakes from 100 km/h.
    for (int i = 0; i < 2000 && car.speed() > 100 / 3.6f; ++i)
        car.drive(0, 0, 1), world.update(frame);
    const auto from = world.exact(body).at;
    for (int i = 0; i < 600 && car.speed() > .1f; ++i)
        world.update(frame);
    const float way = glm::distance(from, world.exact(body).at);
    check(way > 28 && way < 60, "It stops from 100 km/h within " + std::to_string(way) + " metres");
    // Back: it brakes first, and then reverses.
    car.drive(-1, 0);
    run(world, 4);
    check(car.speed() < -3 && car.gear() == -1, "It reverses: " + std::to_string(car.speed()));
    car.drive(1, 0);
    run(world, 4);
    check(car.speed() > 3 && car.gear() > 0, "And drives on: " + std::to_string(car.speed()));
    std::printf("  0 to 100 km/h in %.1f s, top %.0f km/h, stops within %.0f m, worst slip %.2f\n", double(hundred), double(top) * 3.6, double(way), double(slip));
}
void turns() {
    for (const bool help : {true, false}) {
        Road road;
        auto& world = road.world;
        const auto body = chassis(world, {0, .05f, 0});
        auto s = four();
        s.help = help;
        Vehicle car(world, body, s);
        // A slow circle to the right, which is -x when it looks along +z.
        for (int i = 0; i < 60 * 6; ++i)
            car.drive(car.speed() < 6 ? .4f : 0, 1), world.update(frame);
        check(world.exact(body).at.x < -1, "Right is right");
        float lowest = 1;
        // Full throttle, then the wheel to one side and to the other.
        car.drive(1, 0);
        run(world, 9);
        const float fast = car.speed();
        float sideways = 0;
        const auto before = world.exact(body).turn;
        for (int i = 0; i < 60 * 6; ++i) {
            car.drive(.5f, i / 60 % 2 ? 1.f : -1.f);
            world.update(frame);
            lowest = std::min(lowest, up(world, body));
            const auto v = world.velocity(body);
            if (glm::length(v) > 5)
                sideways = std::max(sideways, std::acos(std::clamp(glm::dot(glm::normalize(v), world.exact(body).turn * vec3(0, 0, 1)), -1.f, 1.f)));
        }
        (void)before;
        if (help) {
            check(lowest > .85f, "It does not roll over at " + std::to_string(fast * 3.6f) + " km/h: " + std::to_string(lowest));
            check(sideways < .6f, "And does not spin: " + std::to_string(sideways));
        }
        std::printf("  Swerves at %.0f km/h %s help: leans to %.2f, slides by %.2f\n", double(fast) * 3.6, help ? "with" : "without", double(lowest), double(sideways));
    }
    // The handbrake turns it around.
    Road road;
    const auto body = chassis(road.world, {0, .05f, 0});
    Vehicle car(road.world, body, four());
    car.drive(1, 0);
    run(road.world, 5);
    float most = 0;
    for (int i = 0; i < 150; ++i) {
        car.drive(0, 1, 0, 1);
        road.world.update(frame);
        most = std::max(most, std::abs(car.wheel(2).slide));
    }
    check(most > .35f, "The handbrake makes it slide: " + std::to_string(most));
}
void ground() {
    Road road;
    auto& world = road.world;
    // A hill of 20 degrees: it stands on it with the handbrake and drives up.
    const quat tilt = glm::angleAxis(-.35f, vec3(1, 0, 0));
    world.add(box({20, 1, 200}), {.at = {50, 20, 0}, .turn = tilt, .motion = Motion::still});
    const auto body = world.add(box({1.7f, .7f, 4.2f}).moved({.at = {0, .75f, 0}}), {.at = vec3(50, 20, 0) + tilt * vec3(0, .55f, -40), .turn = tilt, .mass = 1400});
    Vehicle car(world, body, four());
    car.drive(0, 0, 1, 1);
    run(world, 2);
    const auto parked = world.exact(body).at;
    run(world, 5);
    check(glm::distance(parked, world.exact(body).at) < .1f, "It stands on a hill: " + std::to_string(glm::distance(parked, world.exact(body).at)));
    car.drive(1, 0);
    run(world, 5);
    check(world.exact(body).at.y > parked.y + 3, "And drives up: " + std::to_string(world.exact(body).at.y - parked.y));
    // Bumps, a curb and rubble.
    for (int i = 0; i < 40; ++i)
        world.add(box({4, .16f, .5f}), {.at = {-50, .0f, 15 + 3.f * float(i)}, .motion = Motion::still});
    for (int i = 0; i < 60; ++i)
        world.add(ball(.08f), {.at = {-50 + .1f * float(i % 13) - .6f, .1f, 140 + .4f * float(i)}, .mass = 1.5f});
    const auto rough = chassis(world, {-50, .05f, 0});
    Vehicle buggy(world, rough, four());
    float lowest = 1, highest = 0;
    for (int i = 0; i < 60 * 14; ++i) {
        buggy.drive(buggy.speed() < 14 ? .8f : 0, 0);
        world.update(frame);
        lowest = std::min(lowest, up(world, rough)), highest = std::max(highest, world.exact(rough).at.y);
    }
    check(world.exact(rough).at.z > 160, "It drives over bumps and rubble: " + std::to_string(world.exact(rough).at.z));
    check(lowest > .93f && highest < .8f, "And stays on its wheels: " + std::to_string(lowest) + ", " + std::to_string(highest));
    // Ice.
    world.add(box({40, 1, 400}), {.at = {-150, -.48f, 0}, .motion = Motion::still, .material = Mat::ice});
    const auto skater = chassis(world, {-150, .07f, -150});
    Vehicle slow(world, skater, four());
    slow.drive(1, 0);
    run(world, 5);
    check(slow.speed() < 8 && slow.wheel(2).material == Id(Mat::ice), "Ice does not hold: " + std::to_string(slow.speed()));
}
// The friction of the ground decides how soon a car stops and how far it steers at speed.
void grips() {
    const auto place = [](float friction) { return World({.materials = {{.id = Mat::ice, .name = "ground", .friction = friction}}}); };
    const auto start = [](World& world, Body body) {
        world.add(box({1000, 1, 1000}), {.at = {0, -.5f, 0}, .motion = Motion::still, .material = Mat::ice});
        run(world, 1);
        world.velocity(body, {0, 0, 20});
    };
    float way[2]{}, angle[2]{};
    for (const int i : {0, 1}) {
        {
            auto world = place(i ? 2.4f : 1.2f);
            const auto body = chassis(world, {0, .05f, 0});
            auto s = four();
            for (auto& wheel : s.wheels)
                wheel.grip = .5f, wheel.brake = 4;
            Vehicle car(world, body, s);
            start(world, body);
            const auto from = world.exact(body).at;
            car.drive(0, 0, 1);
            for (int step = 0; step < 600 && world.velocity(body).z > .5f; ++step)
                world.update(frame);
            way[i] = glm::distance(from, world.exact(body).at);
        }
        auto world = place(i ? .6f : .05f);
        const auto body = chassis(world, {0, .05f, 0});
        Vehicle car(world, body, four());
        start(world, body);
        car.drive(0, 1);
        run(world, .5f);
        angle[i] = std::acos(std::clamp(glm::dot(car.wheel(0).pose.turn * vec3(1, 0, 0), world.where(body).turn * vec3(1, 0, 0)), -1.f, 1.f));
    }
    check(way[1] < .7f * way[0], "Twice the friction stops a car much sooner: " + std::to_string(way[0]) + " m and " + std::to_string(way[1]) + " m");
    check(angle[0] < .75f * angle[1], "On ice the aid steers less: " + std::to_string(angle[0]) + " and " + std::to_string(angle[1]));
}
// The drag of a car that floats is the same whether the water or the vehicle was created first.
void floats() {
    const auto go = [](bool first) {
        World world;
        const auto body = chassis(world, {0, -.7f, 0});
        auto s = four();
        s.drag = 40;
        std::optional<Water> lake;
        if (first)
            lake.emplace(world);
        const Vehicle car(world, body, s);
        if (!first)
            lake.emplace(world);
        world.velocity(body, {0, 0, 15});
        run(world, 1);
        return world.exact(body);
    };
    const auto early = go(true), late = go(false);
    check(early == late, "A floating car goes as far in either order: " + std::to_string(early.at.z) + " m and " + std::to_string(late.at.z) + " m");
}
// A body lies on the road. Wheels do not climb it when its layer is not in `roads`.
void people() {
    enum class On : std::uint8_t { all, people, count };
    float highest[2]{};
    for (const bool over : {true, false}) {
        World world({.layers = {{.id = On::people, .name = "people"}}});
        world.add(box({400, 1, 400}), {.at = {0, -.5f, 0}, .motion = Motion::still});
        for (int i = 0; i < 3; ++i)
            world.add(capsule(1.7f, .15f), {.at = {0, .16f, 20 + 3.f * float(i)}, .turn = glm::angleAxis(1.5708f, vec3(0, 0, 1)), .layer = On::people, .mass = 70});
        auto s = four();
        if (!over)
            s.roads = {On::all};
        const auto body = chassis(world, {0, .05f, 0});
        Vehicle car(world, body, s);
        run(world, 1);
        const float rest = world.exact(body).at.y;
        for (int i = 0; i < 60 * 5; ++i) {
            car.drive(car.speed() < 10 ? .7f : 0, 0);
            world.update(frame);
            highest[over] = std::max(highest[over], world.exact(body).at.y - rest);
        }
        check(world.exact(body).at.z > 25, "The car passes: " + std::to_string(world.exact(body).at.z));
    }
    std::printf("  Over people it climbs %.2f m, and %.2f m where they are no road\n", double(highest[1]), double(highest[0]));
    check(highest[1] > .06f && highest[0] < .5f * highest[1], "Wheels climb only what is a road: " + std::to_string(highest[1]) + ", " + std::to_string(highest[0]));
}
void bike() {
    Road road;
    auto& world = road.world;
    const auto body = frameOf(world, {0, .05f, 0});
    Vehicle ride(world, body, two());
    ride.drive(1, 0);
    run(world, 5);
    const float fast = ride.speed();
    check(fast > 12, "A bike drives: " + std::to_string(fast));
    check(up(world, body) > .97f, "Upright: " + std::to_string(up(world, body)));
    float lean = 0, lowest = 1;
    for (int i = 0; i < 240; ++i) {
        ride.drive(.4f, 1);
        world.update(frame);
        const auto across = world.exact(body).turn * vec3(1, 0, 0); // Its left side goes up when it leans to the right.
        lean = std::max(lean, std::asin(std::clamp(across.y, -1.f, 1.f)));
        lowest = std::min(lowest, up(world, body));
    }
    check(lean > .3f && lean < 1.1f, "It leans into the curve: " + std::to_string(lean));
    check(lowest > .4f, "And does not fall: " + std::to_string(lowest));
    ride.drive(0, 0, 1);
    run(world, 5);
    check(std::abs(ride.speed()) < .5f && up(world, body) > .95f, "It stops and stands: " + std::to_string(ride.speed()) + ", " + std::to_string(up(world, body)));
    std::printf("  A bike reaches %.0f km/h in 5 s and leans by %.2f\n", double(fast) * 3.6, double(lean));
}
void tracks() {
    Road road;
    auto& world = road.world;
    const auto body = world.add(box({3, 1, 5}).moved({.at = {0, .9f, 0}}), {.at = {0, .05f, 0}, .mass = 9000});
    Vehicle panzer(world, body, tank());
    panzer.drive(1, 0);
    run(world, 6);
    check(panzer.speed() > 4, "A tank drives: " + std::to_string(panzer.speed()));
    panzer.drive(0, 0, 1);
    run(world, 4);
    check(std::abs(panzer.speed()) < .2f, "And stops: " + std::to_string(panzer.speed()));
    const auto at = world.exact(body).at;
    float turned = 0;
    for (int i = 0; i < 180; ++i) {
        panzer.drive(0, 1);
        world.update(frame);
        turned += world.spin(body).y * frame;
    }
    check(turned < -.5f, "It turns on the spot, to the right: " + std::to_string(turned));
    check(glm::distance(at, world.exact(body).at) < 1.5f, "And stays there: " + std::to_string(glm::distance(at, world.exact(body).at)));
    std::printf("  A tank turns by %.1f in three seconds\n", double(turned));
}
void trailer() {
    Road road;
    auto& world = road.world;
    const auto body = chassis(world, {0, .05f, 0});
    const auto cart = world.add(box({1.6f, .6f, 2.4f}).moved({.at = {0, .7f, 0}}), {.at = {0, .05f, -4.4f}, .mass = 500});
    const auto hook = world.join(body, cart, Pin{{0, .45f, -2.6f}}); // Before the wheels, which move the centre of the weight.
    Vehicle car(world, body, four());
    VehicleSettings wheels;
    wheels.axle({.at = {.75f, .3f, -.1f}, .radius = .3f});
    Vehicle behind(world, cart, wheels);
    for (int i = 0; i < 60 * 12; ++i)
        car.drive(car.speed() < 15 ? .6f : 0, i / 120 % 2 ? .3f : -.3f), world.update(frame);
    const auto front = world.exact(body), back = world.exact(cart);
    check(world.alive(hook) && glm::distance(front * vec3(0, .45f, -2.6f), back * vec3(0, .45f, 1.8f)) < .06f, "A trailer follows: " + std::to_string(glm::distance(front * vec3(0, .45f, -2.6f), back * vec3(0, .45f, 1.8f))));
    check(up(world, cart) > .95f && car.speed() > 8, "On its wheels: " + std::to_string(up(world, cart)));
}
void topples() {
    Road road;
    auto& world = road.world;
    const auto body = world.add(box({1.7f, .7f, 4.2f}).moved({.at = {0, .75f, 0}}), {.at = {0, 1.8f, 0}, .turn = glm::angleAxis(3.1f, vec3(0, 0, 1)), .mass = 1400});
    Vehicle car(world, body, four());
    run(world, 4);
    check(car.toppled(), "It lies on its roof");
    car.right();
    run(world, 3);
    check(!car.toppled() && up(world, body) > .99f && car.grounded(), "And is put back on its wheels");
    // Invalid settings.
    const auto refused = [&](const std::string& what, const std::function<void()>& make) {
        try {
            make();
            check(false, what + " is refused");
        } catch (const std::invalid_argument& error) {
            check(std::string(error.what()).starts_with("Physics: "), what + ": " + error.what());
        }
    };
    refused("No wheels", [&] { Vehicle bad(world, body, {}); });
    refused("No body", [&] { Vehicle bad(world, {}, four()); });
    refused("A wheel without a size", [&] { auto s = four(); s.wheels[1].radius = 0; Vehicle bad(world, body, s); });
    refused("Tracks on one side", [&] { auto s = tank(); for (auto& w : s.wheels) w.at.x = 1; Vehicle bad(world, chassis(world, {30, 3, 0}), s); });
    refused("Other wheels", [&] { car.settings(tank()); });
    auto softer = four();
    softer.wheels[0].spring = softer.wheels[1].spring = 1.2f;
    car.settings(softer);
    run(world, 2);
    check(car.grounded() && std::abs(world.mass(body) - 1400) < 1, "New settings, same weight");
    // Its body goes first.
    world.remove(body);
    car.drive(1, 1);
    run(world, .2f);
    check(car.speed() == 0 && !car.grounded() && !car.wheel(0).touches, "A vehicle without a body does nothing");
    // The world goes first.
    auto other = std::make_unique<Road>();
    Vehicle left(other->world, chassis(other->world, {0, .1f, 0}), four());
    other.reset();
    left.drive(1, 0), left.right();
    check(!left.grounded(), "And one without a world neither");
}
void same() {
    const auto go = [](int threads) {
        Road road(threads);
        const auto a = chassis(road.world, {0, .05f, 0}), b = frameOf(road.world, {5, .05f, 0});
        Vehicle car(road.world, a, four()), ride(road.world, b, two());
        for (int i = 0; i < 400; ++i)
            car.drive(1, i / 90 % 2 ? .6f : -.6f), ride.drive(.8f, i / 70 % 2 ? .5f : -.4f), road.world.update(frame);
        return std::pair{road.world.exact(a), road.world.exact(b)};
    };
    check(go(0) == go(3), "The same drive twice, with and without threads");
    // The same on every computer and in a browser.
    std::uint64_t sum = 14695981039346656037u;
    const auto [car, ride] = go(0);
    for (const float value : {car.at.x, car.at.y, car.at.z, car.turn.w, car.turn.x, car.turn.y, car.turn.z, ride.at.x, ride.at.y, ride.at.z, ride.turn.w, ride.turn.x, ride.turn.y, ride.turn.z})
        sum = (sum ^ std::bit_cast<std::uint32_t>(value)) * 1099511628211u;
    check(sum == everywhere, "The same drive on every computer: " + std::to_string(sum));
}
void times() {
    for (const int count : {1, 20}) {
        Road road(0);
        std::vector<Vehicle> cars;
        for (int i = 0; i < count; ++i)
            cars.emplace_back(road.world, chassis(road.world, {float(i) * 4, .05f, 0}), four());
        for (auto& car : cars)
            car.drive(1, .2f);
        std::vector<double> each;
        for (int i = 0; i < 200; ++i) {
            const auto start = std::chrono::steady_clock::now();
            road.world.step();
            each.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::ranges::sort(each);
        std::printf("%d cars: %.3f ms a step\n", count, each[100]);
    }
}
} // namespace

int main(int count, char** arguments) {
    if (count > 1 && std::string(arguments[1]) == "--time")
        return times(), 0;
    for (const auto test : {stands, drives, turns, ground, grips, floats, bike, tracks, trailer, topples, people, same})
        try {
            test();
        } catch (const std::exception& error) {
            check(false, std::string("Stopped with ") + error.what());
        }
    if (!failures)
        std::puts("Vehicles: all checks passed");
    return failures ? 1 : 0;
}
