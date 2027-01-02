#include <raysynapse/render/camera-director.hpp>

#include <functional>
#include <iostream>
#include <random>
#include <span>

using namespace raysynapse;
namespace cam = raysynapse::camera;
using glm::vec2, glm::vec3;

namespace {
void check(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
void close(float a, float b, float error, const std::string& what) {
    if (!(std::abs(a - b) <= error))
        throw std::runtime_error(what + ": " + std::to_string(a) + ", not " + std::to_string(b));
}
void close(vec3 a, vec3 b, float error, const std::string& what) {
    if (!(glm::distance(a, b) <= error))
        throw std::runtime_error(what + ": " + std::to_string(glm::distance(a, b)) + " m apart");
}
void rejects(const std::function<void()>& call, const std::string& word) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        check(std::string(error.what()).find(word) != std::string::npos, std::string("The error names the mistake: ") + error.what());
        return;
    }
    throw std::runtime_error("No error about " + word);
}

// The lengths of the frames of `seconds` seconds.
std::vector<float> clock(float seconds, float rate, bool uneven = false) {
    std::vector<float> steps;
    float left = seconds;
    for (int i = 0; left > 1e-5f; ++i) {
        const float want = uneven ? (i % 7 == 3 ? 4 : i % 3 == 1 ? .4f : 1) / rate : 1 / rate;
        steps.push_back(std::min(want, left));
        left -= steps.back();
    }
    return steps;
}
const std::vector<std::pair<const char*, std::vector<float>>> clocks(float seconds) {
    return {{"30", clock(seconds, 30)}, {"60", clock(seconds, 60)}, {"144", clock(seconds, 144)},
            {"uneven", clock(seconds, 60, true)}};
}

void checkSmooth() {
    cam::Smooth<float> s;
    s.snap(0);
    s.update(0, .5f, 1); // A constant goal, followed by a step.
    s.goal = 1;
    float most = 0;
    for (int i = 0; i < 60; ++i)
        most = std::max(most, s.update(1, .5f, .5f / 60));
    close(s.value, .99f, 1e-3f, "99% of a gap closes in `settle` seconds");
    for (int i = 0; i < 600; ++i)
        most = std::max(most, s.update(1, .5f, 1 / 60.f));
    check(most <= 1 + 1e-5f, "It does not overshoot from rest");
    // A goal at a steady speed.
    for (const auto& [name, steps] : clocks(3)) {
        cam::Smooth<float> f;
        f.snap(0);
        float t = 0;
        for (const float dt : steps)
            t += dt, f.update(10 * t, .5f, dt);
        close(10 * t - f.value, 10 * .3013f * .5f, 5e-3f, std::string("The same lag at every rate, ") + name);
        close(f.speed, 10, 1e-2f, "It moves at the speed of its goal");
    }
    const auto was = s.value;
    s.update(50, .5f, 0);
    check(s.value == was, "Nothing moves without time");
    s.update(50, .5f, 1e6f);
    check(std::isfinite(s.value) && std::abs(s.value - 50) < 1e-3f, "A very long frame arrives");
    s.update(80, 0, .01f);
    check(s.value == 80, "Zero is rigid");
}

void checkStates() {
    // Photographic reference: 50 mm on full frame has a vertical field of view of 26.99 degrees.
    close(cam::Lens{.focal = 50}.fov() * 180 / std::numbers::pi_v<float>, 26.99f, .01f, "The angle of a 50 mm lens");
    close(cam::Lens{}.fov(), .75f, 1e-4f, "The angle of the default lens");
    close(cam::Lens{}.fov(1.1f).fov(), 1.1f, 1e-6f, "An angle becomes a focal length and back");
    // A wide shot keeps its width in a tall window, and its height in a wider one.
    auto shot = cam::look({0, 0, 5}, {0, 0, 0}, {.focal = 35, .frame = 2});
    const float width = shot.view(2).halfExtent().x;
    close(shot.view(.5f).halfExtent().x, width, 1e-5f, "A tall window shows the full width");
    close(shot.view(3).fovY, shot.lens.fov(), 1e-6f, "A wide window keeps the height");

    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(-1, 1);
    for (int i = 0; i < 4000; ++i) {
        vec3 f(any(random), any(random), any(random)), u(any(random), any(random), any(random));
        if (glm::length(f) < .1f)
            continue;
        f = i % 50 == 0 ? vec3(0, i % 100 ? 1 : -1, 0) : glm::normalize(f); // Straight up and down too.
        u = glm::cross(glm::cross(f, u), f);
        if (glm::length(u) < .1f)
            continue;
        const render::Perspective own{{3, 4, 5}, f, .9f, 1.5f, .1f, 50, glm::normalize(u)};
        const auto back = cam::from(own).view(1.5f, .1f, 50);
        check(back.valid(), "A camera from outside stays valid");
        close(back.forward, own.forward, 1e-3f, "It looks the same way");
        close(back.up, own.up, 2e-3f, "It leans the same way");
        close(back.fovY, own.fovY, 1e-5f, "It sees the same angle");
    }
    render::Perspective map{{0, 30, 0}, {0, -1, 0}, .8f, 1, .1f, 100, {0, 0, -1}, 24};
    close(cam::from(map).view(1).orthoHeight, 24, 0, "A parallel camera stays parallel");
    map.fovY = -1;
    map.orthoHeight = 0;
    rejects([&] { (void)cam::from(map); }, "Perspective");
    rejects([] { (void)cam::look({1, 1, 1}, {1, 1, 1}); }, "target");
    check(cam::look({0, 5, 0}, {0, 0, 0}).view(1).valid(), "A look straight down is a view");
}

// A subject on a curve, 7 m/s.
vec3 runner(float t) { return {7 * t, .9f + .3f * std::sin(5 * t), 3 * std::sin(2 * t)}; }

void checkOrbit() {
    std::vector<std::pair<vec3, float>> ends;
    for (const auto& [name, steps] : clocks(2)) {
        cam::Subject hero;
        cam::Orbit follow;
        float t = 0;
        cam::State s;
        hero.move(runner(0));
        s = follow.update(hero, {}, 0);
        for (const float dt : steps) {
            t += dt;
            hero.move(runner(t));
            s = follow.update(hero, vec2(.8f, .1f) * dt, dt);
            check(s.view(1.6f).valid(), "A follow camera is always valid");
        }
        ends.emplace_back(s.eye, s.yaw);
        close(s.eye, ends.front().first, .03f, std::string("The same path at every rate, ") + name);
        close(s.yaw, ends.front().second, 1e-4f, "The same direction at every rate");
    }
    cam::Subject hero;
    cam::Orbit follow{.settle = 1, .slack = 1.5f};
    (void)follow.update(hero, {}, 0);
    check(follow.update(hero, {.3f, 0}, 1 / 60.f).yaw == .3f, "Looking around never waits");
    for (int i = 0; i < 300; ++i) {
        hero.position.z -= 60 / 60.f; // 60 m/s.
        const auto s = follow.update(hero, {}, 1 / 60.f);
        check(glm::distance(*s.pivot, hero.position) <= 1.5f + 1e-3f, "The camera never trails further than its slack");
    }
    const auto old = follow.update(hero, {}, 1 / 60.f).jumps;
    hero.teleport({100, 0, 0});
    const auto there = follow.update(hero, {}, 1 / 60.f);
    check(there.jumps == old + 1 && *there.pivot == hero.position, "A teleport takes the camera along at once");
    check(follow.update(hero, {}, 1 / 60.f).jumps == old + 1, "And only once");
    check(follow.update(hero, {0, 9}, 1 / 60.f).pitch == follow.highest &&
              follow.update(hero, {0, -9}, 1 / 60.f).pitch == follow.lowest,
          "The pitch keeps its limits");
    cam::Orbit head{.distance = 0, .settle = 0};
    close(head.update(hero, {}, 1 / 60.f).eye, hero.position, 1e-5f, "A distance of 0 is a first-person view");
    // A shoulder camera stays on the right for every view direction.
    cam::Orbit shoulder{.distance = 2, .shoulder = {.5f, 0, 0}, .settle = 0, .yaw = 2, .pitch = 0};
    const auto s = shoulder.update(hero, {}, 0);
    close(glm::dot(s.eye - hero.position, s.axes()[0]), .5f, 1e-5f, "The shoulder is to the right");
    // Flying starts from any view without a jump.
    cam::Fly fly;
    fly.begin(s);
    const auto f = fly.update({}, {}, 1 / 60.f);
    close(f.eye, s.eye, 0, "Flight starts where the view is");
    close(f.forward(), s.forward(), 1e-6f, "Flight starts the way the view looks");
    close(fly.update({0, 0, 1}, {}, 1).eye, s.eye + s.forward() * 5.f, 1e-4f, "Forward is into the picture");
}

// Where a point is in the picture. 1 is the edge.
float edge(const cam::State& s, vec3 point, float aspect) {
    const auto v = s.view(aspect);
    const auto at = (point - s.eye) * s.axes();
    const float half = std::tan(v.fovY / 2);
    return at.z < 0 ? std::max(std::abs(at.x / (at.z * half * aspect)), std::abs(at.y / (at.z * half))) : 99;
}

void checkFraming() {
    // Additional bodies appear, disappear and move far away while the subject moves in circles.
    const auto company = [](float t) {
        std::vector<cam::Body> all;
        if (t > 1 && t < 6)
            all.push_back({{4 + t, 1, -6}});
        if (t > 2 && t < 4)
            all.push_back({{-9, 3, 5 - t}, .5f});
        if (t > 5 && t < 8)
            all.push_back({{0, 1, -70}, 2}); // Too far away to be framed.
        return all;
    };
    for (const auto [aspect, farthest] : {std::pair{16 / 9.f, 20.f}, {1.f, 20.f}, {.6f, 20.f}, {1.f, 60.f}, {.6f, 60.f}}) {
        std::vector<vec3> ends;
        for (const auto& [name, steps] : clocks(9)) {
            cam::Subject hero;
            cam::Orbit follow{.lens = {.frame = aspect < 1 ? aspect : 0}, .farthest = farthest};
            cam::Director d;
            float t = 0, together = 0, worst = 0, whole = 0;
            std::size_t before = 0;
            for (const float dt : steps) {
                t += dt;
                hero.move({6 * std::sin(t), 1, 6 * std::cos(t)}); // 6 m/s.
                const auto all = company(t);
                together = all.size() == before ? together + dt : 0;
                before = all.size();
                const auto s = follow.update(hero, vec2(.5f, 0) * dt, dt, all);
                d.offer(0, s);
                d.step(dt);
                check(d.changed() == cam::Change::none || t < .2f, "Company never cuts the picture: " + d.why());
                worst = std::max(worst, edge(s, hero.position, aspect));
                if (together > 1.2f && t < 5 && farthest > 20)
                    for (const auto& o : all)
                        whole = std::max(whole, edge(s, o.position, aspect));
                check(glm::distance(s.eye, *s.pivot) <= farthest + 1e-2f, "It moves no further back than `farthest`");
            }
            check(worst < 1, "The hero never leaves the picture, at " + std::to_string(worst));
            check(whole < 1 && (whole > .3f || farthest == 20), "Everybody who fits is in the picture, at " + std::to_string(whole));
            ends.push_back(follow.place.value + follow.aside.value);
            close(ends.back(), ends.front(), .003f * farthest, std::string("The same framing at every rate, ") + name);
        }
    }
    // Without others the result is bit-identical to the plain camera, and it returns to it afterwards.
    cam::Subject hero;
    cam::Orbit plain, fight;
    const cam::Body enemy[] = {{{3, 0, -8}}};
    for (int i = 0; i < 400; ++i) {
        hero.move(runner(i / 60.f));
        const auto a = plain.update(hero, {.01f, 0}, 1 / 60.f);
        const auto b = fight.update(hero, {.01f, 0}, 1 / 60.f, i > 60 && i < 120 ? std::span(enemy) : std::span<const cam::Body>());
        if (i <= 60)
            check(a.eye == b.eye && a.yaw == b.yaw, "Without company nothing changes");
        if (i > 120 + 2 * 72)
            close(a.eye, b.eye, .02f, "It comes back when the fight is over");
    }
    // A large subject needs more room beside the others.
    cam::Orbit person, truck;
    const cam::Body beside[] = {{{3, 1, 0}}};
    for (int i = 0; i < 600; ++i) {
        (void)person.update({.position = {0, 1, 0}}, {}, 1 / 60.f, beside);
        (void)truck.update({.position = {0, 1, 0}, .radius = 4}, {}, 1 / 60.f, beside);
    }
    check(truck.back.value > person.back.value + 2, "Subject::radius widens the framing by " + std::to_string(truck.back.value - person.back.value));

    // An obstacle that does not hide the subject is ignored. One that hides it is not.
    cam::Director d;
    std::vector<vec3> origins;
    d.walls = [&](const render::Ray& ray) { origins.push_back(ray.origin); return ray.distance; };
    fight.snap();
    const auto s = fight.update(hero, {}, 0, enemy);
    d.offer(0, s);
    d.step((1 / 60.f));
    check(!origins.empty() && origins.front() == *s.sight && *s.sight != *s.pivot, "Walls count from the hero, not from the middle");
    close(s.focusing(), glm::dot(*s.sight - s.eye, s.forward()), 1e-6f, "The hero is sharp, not the middle");

    // A fast turn is not a cut. A large displacement without teleport() is.
    cam::Orbit quick;
    cam::Director eyes;
    hero = {};
    for (int i = 0; i < 40; ++i) {
        eyes.offer(0, quick.update(hero, {i == 20 ? 2.5f : 0, 0}, 1 / 60.f));
        eyes.step(1 / 60.f);
        check(i == 0 || eyes.changed() == cam::Change::none, "A flick of the mouse does not cut: " + eyes.why());
    }
    hero.move({40, 0, 0});
    eyes.offer(0, quick.update(hero, {}, 1 / 60.f));
    eyes.step(1 / 60.f);
    check(eyes.changed() == cam::Change::guess, "A forgotten teleport still cuts");

    // Small steps inside `roam` do not move the camera.
    cam::Orbit calm{.roam = 1};
    hero = {};
    const auto rest = calm.update(hero, {}, (1 / 60.f));
    for (int i = 0; i < 240; ++i) {
        hero.move({.95f * std::sin(i * .1f), 0, 0});
        check(calm.update(hero, {}, (1 / 60.f)).eye == rest.eye, "Steps inside `roam` do not move the camera");
    }
    for (int i = 0; i < 240; ++i) {
        hero.move({i * .05f, 0, 0});
        const auto now = calm.update(hero, {}, (1 / 60.f));
        check(glm::distance(*now.pivot, hero.position) < 1 + 1.5f + 1e-3f, "Outside it the camera follows");
    }

    // Turns behind a moving subject, smoothly and independent of the frame rate.
    std::vector<float> yaws;
    for (const auto& [name, steps] : clocks(4)) {
        cam::Orbit lazy{.recentre = 1};
        cam::Subject walker;
        float last = 0, spin = 0, t = 0, step = 0;
        for (const float dt : steps) {
            t += dt;
            walker.position.x += 4 * dt; // To the right: the goal is a yaw of 90 degrees.
            const float now = lazy.update(walker, {}, dt).yaw;
            if (t < .99f)
                check(now == 0, "It waits before it turns");
            if (dt < 1e-3f)
                continue; // Too short to measure a speed.
            const float fast = (now - last) / dt;
            check(fast >= -1e-3f && fast < 1.6f, "It never spins");
            check(std::abs(fast - spin) <= 3.2f * (dt + step) / 2 + 2e-3f, "It sets off softly"); // 3 rad/s2.
            spin = fast, last = now, step = dt;
        }
        yaws.push_back(last);
        close(yaws.back(), yaws.front(), 2e-3f, std::string("The same turn at every rate, ") + name);
    }
    check(yaws.front() > 1.2f && yaws.front() < 1.571f, "It ends up behind the hero");
    cam::Orbit busy{.recentre = 1}, still{.recentre = 1}, towards{.recentre = 1};
    cam::Subject walker, waiter, comer;
    for (int i = 0; i < 180; ++i) {
        walker.position.x += .07f, comer.position.z += .07f;
        check(std::abs(busy.update(walker, {i % 40 ? 0 : 1e-6f, 0}, (1 / 60.f)).yaw) < 1e-4f, "Looking around stops it");
        check(still.update(waiter, {}, (1 / 60.f)).yaw == 0, "A hero that stands does not turn it");
        check(std::abs(towards.update(comer, {}, (1 / 60.f)).yaw) < .1f, "A hero that walks towards it does not turn it");
    }
}

enum class View : unsigned { play, aim, gate, map, mine };
constexpr float tick = 1 / 60.f;

void checkChoice() {
    cam::Director d;
    const auto a = cam::look({0, 1, 5}, {0, 1, 0}), b = cam::look({9, 1, 5}, {9, 1, 0}), c = cam::look({-9, 1, 5}, {-9, 1, 0});
    d.step(tick);
    check(d.why() == "No camera yet", "Nothing was offered yet");
    check(d.frame(640, 360).camera.valid(), "There is a valid view before the first camera");
    d.offer(View::play, a);
    d.offer(View::gate, b, {.priority = 10, .name = "gate"});
    d.step(tick);
    const auto first = d.frame(640, 360);
    check(d.live(View::gate) && first.number != 0 && d.changed() == cam::Change::first, "The highest priority wins");
    const auto run = [&](auto... offers) {
        (offers(), ...);
        d.step(tick);
        return d.frame(640, 360);
    };
    const auto play = [&] { d.offer(View::play, a); };
    const auto gate = [&] { d.offer(View::gate, b, {.priority = 10, .name = "gate"}); };
    const auto aim = [&] { d.offer(View::aim, c); };
    check(run(play, gate).number == first.number && d.changed() == cam::Change::none, "The same camera goes on without a cut");
    const auto back = run(play);
    check(d.live(View::play) && back.number != first.number && d.changed() == cam::Change::cut, "A camera ends when it is not offered");
    check(d.why().find("Cut from gate") != std::string::npos, "The report names the camera before: " + d.why());
    (void)run(aim, play);
    check(d.live(View::aim), "Among equals the one that started last wins");
    (void)run(play, aim);
    check(d.live(View::aim), "Whatever the order of the offers");
    const auto held = run();
    check(d.live(View::aim) && held.camera.eye == c.eye && d.why().find("No camera was offered") != std::string::npos,
          "Without an offer the last view stays");
    auto broken = b;
    broken.eye.x = NAN;
    d.offer(View::gate, broken, {.priority = 10});
    d.step(tick);
    check(d.frame(640, 360).camera.eye == c.eye && d.why().find("no valid view") != std::string::npos,
          "A broken camera never reaches the picture");
    (void)run(play);
    check(d.live(View::play), "The next good camera is drawn");
    d.offer(View::gate, b, {.name = "gate"});
    rejects([&] { d.offer(View::gate, b, {.name = "gate"}); }, "gate");
    rejects([&] { d.offer(View::map, b, {.enter = -1}); }, "seconds");
    rejects([&] { d.step(-1); }, "seconds");
    cam::Director other;
    other.offer(View::play, a);
    other.step(tick);
    check(other.frame(1, 1).number != d.frame(1, 1).number, "Two directors never share a shot number");
    check(d.frame(0, 0).camera.valid(), "A window without a size has a valid view");
}

void checkJumps() {
    cam::Director d;
    cam::Subject hero;
    cam::Orbit follow;
    const auto play = [&](vec3 by) {
        hero.position += by;
        d.offer(View::play, follow.update(hero, {}, tick));
        d.step(tick);
        return d.frame(16, 9).number;
    };
    auto shot = play({});
    for (int i = 0; i < 200; ++i)
        check(play({std::min(i * .01f, 1.f), 0, 0}) == shot, "Speed is no jump");
    hero.teleport({0, 0, 500});
    check(play({}) != shot && d.changed() == cam::Change::jump, "A teleport cuts");
    shot = d.frame(16, 9).number;
    check(play({}) == shot, "It cuts once");
    // A custom camera that jumps without changing State::jumps.
    auto own = cam::look({0, 0, 0}, {0, 0, -1});
    const auto mine = [&] {
        d.offer(View::mine, own, {.priority = 1});
        d.step(tick);
        return d.frame(16, 9).number;
    };
    (void)mine();
    shot = mine();
    own.eye.x += 3;
    check(mine() != shot && d.changed() == cam::Change::guess, "A leap without a word is a cut on a guess");
    check(d.why().find("3.0 m") != std::string::npos, "The report says how far: " + d.why());
    shot = mine();
    own.yaw = 3;
    check(mine() == shot, "Looking around never cuts");
}

// Samples blends in small steps. `script` offers the cameras at a given time. Returns the largest change of
// velocity within a step, in m/s for the position and radians/s for the direction.
std::pair<float, float> jolt(cam::Director& d, const std::function<void(float, float)>& script, float seconds, float dt) {
    vec3 eye{}, way{}, speed{}, turn{};
    float place = 0, direction = 0;
    for (int i = 0; float(i) * dt < seconds; ++i) {
        script(float(i) * dt, dt);
        d.step(dt);
        const auto c = d.frame(16, 9).camera;
        check(c.valid(), "Every picture of a blend is valid");
        if (i > 0) {
            const auto v = (c.eye - eye) / dt, w = (c.forward - way) / dt;
            if (i > 1)
                place = std::max(place, glm::distance(v, speed)), direction = std::max(direction, glm::distance(w, turn));
            speed = v, turn = w;
        }
        eye = c.eye, way = c.forward;
    }
    return {place, direction};
}

void checkBlends() {
    const auto smooth = [](const char* what, const std::function<void(cam::Director&, float, float)>& script, float seconds) {
        // Halving the step halves the change caused by acceleration, but not a discontinuity.
        std::array<std::pair<float, float>, 2> found;
        for (int i = 0; i < 2; ++i) {
            cam::Director d;
            const float step = i ? 1 / 2000.f : 1 / 1000.f;
            found[i] = jolt(d, [&](float t, float dt) { script(d, t, dt); }, seconds, step);
        }
        const auto [coarse, fine] = found;
        if (fine.first > .7f * coarse.first + .03f || fine.second > .7f * coarse.second + .03f)
            throw std::runtime_error(std::string(what) + ": the speed jumps by " + std::to_string(fine.first) + " m/s and " +
                                     std::to_string(fine.second) + " rad/s");
    };
    const auto still = [](vec3 eye, vec3 target) { return cam::look(eye, target); };
    // The first camera moves at 3 m/s when the blend starts.
    const auto ride = [&](float t) { return still({3 * t, 2, 6}, {3 * t, 1, 0}); };
    const auto gate = still({6, 3, -9}, {40, 1, 3});
    smooth("A blend", [&](cam::Director& d, float t, float) {
        d.offer(View::play, ride(t));
        if (t > .5f)
            d.offer(View::gate, gate, {.priority = 1, .enter = .8f});
    }, 2);
    smooth("A blend from a camera that ends", [&](cam::Director& d, float t, float) {
        if (t <= .5f)
            d.offer(View::play, ride(t), {.leave = .7f});
        d.offer(View::gate, gate, {.priority = -1});
    }, 2);
    smooth("A blend that turns back halfway", [&](cam::Director& d, float t, float) {
        d.offer(View::play, ride(t));
        if (t > .5f && t < .8f)
            d.offer(View::gate, gate, {.priority = 1, .enter = .8f, .leave = .6f});
    }, 2);
    smooth("A third camera in the middle of a blend", [&](cam::Director& d, float t, float) {
        d.offer(View::play, ride(t));
        if (t > .5f)
            d.offer(View::gate, gate, {.priority = 1, .enter = .8f});
        if (t > .7f)
            d.offer(View::map, still({0, 20, .1f}, {0, 0, 0}), {.priority = 2, .enter = 1});
    }, 2.5f);
    // Follow and shoulder cameras of one runner, with quick changes.
    cam::Subject hero;
    cam::Orbit follow, shoulder;
    smooth("Aim and back", [&](cam::Director& d, float t, float dt) {
        if (t == 0)
            follow = {}, shoulder = {.distance = 1.8f, .shoulder = {.5f, .2f, 0}, .settle = .2f, .pitch = 0};
        hero.move(runner(t));
        d.offer(View::play, follow.update(hero, {.4f * dt, 0}, dt));
        const auto s = shoulder.update(hero, {-.9f * dt, 0}, dt);
        if (std::fmod(t, .5f) > .2f)
            d.offer(View::aim, s, {.priority = 1, .enter = .25f, .leave = .35f});
    }, 2);

    // Halfway around one subject the camera keeps its distance.
    cam::Director d;
    const vec3 middle(0, 1, 0);
    const auto front = still({0, 1, 5}, middle), behind = still({.1f, 1, -5}, middle);
    d.offer(View::play, front);
    d.step(tick);
    float least = 9, most = 0;
    for (int i = 0; i < 90; ++i) {
        d.offer(View::play, front);
        d.offer(View::gate, behind, {.priority = 1, .enter = 1});
        d.step(tick);
        const auto s = d.shown();
        const float far = glm::distance(s.eye, middle);
        least = std::min(least, far), most = std::max(most, far);
        close(s.roll, 0, 1e-5f, "The horizon stays level");
        close(glm::dot(s.forward(), glm::normalize(middle - s.eye)), 1, 1e-4f, "The subject stays in the middle");
    }
    check(least > 4.95f && most < 5.05f, "A blend around one subject curves around it");
    check(d.progress() == 1 && d.shown().eye == behind.eye && d.shown().yaw == behind.yaw, "A blend ends exactly on its camera");
    check(d.why().find("Blended from") != std::string::npos, d.why());

    // The same picture at the same time, whatever the frame rate.
    std::vector<vec3> eyes;
    for (const auto& [name, steps] : clocks(1.5f)) {
        cam::Director e;
        float t = 0;
        e.offer(View::play, ride(0));
        e.step(0);
        for (const float dt : steps) {
            t += dt;
            e.offer(View::play, ride(t));
            if (t > 1)
                e.offer(View::gate, gate, {.priority = 1, .enter = .8f});
            e.step(dt);
        }
        eyes.push_back(e.shown().eye);
        close(eyes.back(), eyes[eyes.size() > 2 ? 1 : 0], .8f, std::string("About the same blend at every rate, ") + name);
    }
    // A teleport in the middle of a blend ends it with a cut.
    cam::Subject jumper;
    cam::Orbit orbit;
    const auto shot = d.frame(16, 9).number;
    d.offer(View::play, orbit.update(jumper, {}, tick), {.priority = 2, .enter = 1});
    d.offer(View::gate, behind, {.priority = 1});
    d.step(tick);
    check(d.frame(16, 9).number == shot && d.progress() < 1, "A blend is no cut");
    jumper.teleport({50, 0, 0});
    const auto s = orbit.update(jumper, {}, tick);
    d.offer(View::play, s, {.priority = 2, .enter = 1});
    d.step(tick);
    check(d.frame(16, 9).number != shot && d.progress() == 1 && d.shown().eye == s.eye, "A teleport ends a blend");
    // A map without perspective cannot blend.
    auto map = still({0, 30, 0}, {0, 0, 0});
    map.orthoHeight = 20;
    d.offer(View::map, map, {.priority = 3, .enter = 1});
    d.step(tick);
    check(d.changed() == cam::Change::cut && d.why().find("perspective") != std::string::npos, "It cuts and says why");
    // A blend from a fast camera does not overshoot.
    cam::Director fast;
    float far = 0;
    for (int i = 0; i < 240; ++i) {
        const float x = 40 * float(i) * tick;
        if (i < 60)
            fast.offer(View::play, still({x, 2, 6}, {x, 1, 0}), {.leave = 2});
        else
            fast.offer(View::gate, still({40, 2, 8}, {40, 1, 0}));
        if (i < 60)
            fast.offer(View::gate, still({40, 2, 8}, {40, 1, 0}), {.priority = -1});
        fast.step(tick);
        if (i >= 60)
            far = std::max(far, fast.shown().eye.x - 40);
    }
    check(far < 5, "A blend out of 40 m/s goes " + std::to_string(far) + " m too far");
}
// Boxes with a ray query, in place of a physics engine.
struct Box {
    vec3 least, most;
};
float reach(const render::Ray& ray, std::span<const Box> boxes) {
    float nearest = ray.distance;
    for (const auto& b : boxes) {
        const auto a = (b.least - ray.origin) / ray.direction, c = (b.most - ray.origin) / ray.direction;
        const auto in = glm::min(a, c), out = glm::max(a, c);
        const float enter = std::max({in.x, in.y, in.z}), leave = std::min({out.x, out.y, out.z});
        if (enter <= leave && leave > 0)
            nearest = std::min(nearest, std::max(enter, 0.f));
    }
    return nearest;
}
bool inside(vec3 p, std::span<const Box> boxes, float margin) {
    for (const auto& b : boxes)
        if (glm::all(glm::greaterThan(p, b.least - margin)) && glm::all(glm::lessThan(p, b.most + margin)))
            return true;
    return false;
}

void checkWalls() {
    struct Scene {
        const char* name;
        std::vector<Box> boxes;
        std::function<vec3(float)> walk;
        std::function<float(float)> turn; // Yaw.
        int most;                         // Allowed number of changes between moving in and moving out.
    };
    const auto still = [](vec3 p) { return [p](float) { return p; }; };
    const std::vector<Scene> scenes{
        {"a wall behind", {{{-9, -1, 2}, {9, 9, 3}}}, still({0, 1, 0}), [](float) { return 0.f; }, 1},
        {"a corridor", {{{-1.2f, -1, -99}, {-1, 9, 99}}, {{1, -1, -99}, {1.2f, 9, 99}}}, [](float t) { return vec3(0, 1, -3 * t); },
         [](float t) { return 1.4f * std::sin(t); }, 9},
        {"a corner", {{{1, -1, -9}, {2, 9, 9}}, {{-9, -1, 2}, {9, 9, 3}}}, still({0, 1, 0}), [](float t) { return -.8f * t; }, 5},
        {"a low ceiling", {{{-9, 1.6f, -9}, {9, 2, 9}}, {{-9, -1, -9}, {9, 0, 9}}}, still({0, .9f, 0}), [](float t) { return t; }, 1},
        {"a row of posts", {{{-5, 0, 2}, {-4.8f, 9, 2.2f}}, {{-3, 0, 2}, {-2.8f, 9, 2.2f}}, {{-1, 0, 2}, {-.8f, 9, 2.2f}}, {{1, 0, 2}, {1.2f, 9, 2.2f}}},
         [](float t) { return vec3(-8 + 6 * t, 1, 0); }, [](float) { return 0.f; }, 2},
        {"a doorway", {{{-9, -1, 0}, {-.5f, 9, .2f}}, {{.5f, -1, 0}, {9, 9, .2f}}, {{-9, 2.1f, 0}, {9, 9, .2f}}},
         [](float t) { return vec3(.1f, 1, 3 - 3 * t); }, [](float) { return .15f; }, 5},
    };
    for (const auto& scene : scenes)
        for (const float rate : {30.f, 144.f}) {
            cam::Director d;
            d.walls = [&](const render::Ray& ray) { return reach(ray, scene.boxes); };
            cam::Subject hero;
            cam::Orbit follow{.settle = 0};
            int changes = 0;
            float before = 0, way = 0, longest = 0;
            for (float t = 0; t < 3; t += 1 / rate) {
                hero.move(scene.walk(t));
                follow.yaw = scene.turn(t);
                d.offer(View::play, follow.update(hero, {}, 1 / rate));
                d.step(1 / rate);
                const auto s = d.shown();
                check(!inside(s.eye, scene.boxes, .049f), std::string("The near plane stays out of ") + scene.name);
                const auto to = s.eye - *s.pivot;
                check(reach({*s.pivot, glm::normalize(to), glm::length(to)}, scene.boxes) >= glm::length(to) - 1e-4f,
                      std::string("The subject stays in sight in ") + scene.name);
                const float now = d.pulled();
                if (std::abs(now - before) > .02f) {
                    changes += way * (now - before) < 0;
                    way = now - before;
                    before = now;
                }
                longest = std::max(longest, now);
            }
            check(longest > .3f, std::string("The camera comes closer in ") + scene.name);
            if (changes > scene.most)
                throw std::runtime_error(std::string("The camera pumps ") + std::to_string(changes) + " times in " + scene.name);
        }

    // When the obstruction disappears, the camera waits and then returns to the full distance.
    std::vector<Box> door{{{-9, -1, 2}, {9, 9, 3}}};
    cam::Director d;
    d.walls = [&](const render::Ray& ray) { return reach(ray, door); };
    cam::Subject hero;
    cam::Orbit follow;
    const auto run = [&](float seconds) {
        for (float t = 0; t < seconds; t += tick) {
            d.offer(View::play, follow.update(hero, {}, tick));
            d.step(tick);
        }
        return d.pulled();
    };
    const float in = run(.1f);
    check(in > 2 && d.why().find("wall") != std::string::npos, "The report names the wall: " + d.why());
    door.clear();
    check(run(.3f) == in, "It waits before it goes back");
    check(run(2) < .03f, "It goes back out");
    // A cinematic camera behind a wall is not moved, and the blend back to the follow camera is smooth.
    door = {{{-9, -1, 2}, {9, 9, 3}}};
    const auto film = cam::look({0, 2, 7}, {0, 0, 0});
    d.offer(View::gate, film, {.priority = 1, .leave = 1});
    d.offer(View::play, follow.update(hero, {}, tick));
    d.step(tick);
    check(d.shown().eye == film.eye, "An authored camera is never moved");
    vec3 eye = d.shown().eye;
    float furthest = 0;
    for (int i = 0; i < 90; ++i) {
        d.offer(View::play, follow.update(hero, {}, tick));
        d.step(tick);
        furthest = std::max(furthest, glm::distance(eye, d.shown().eye));
        eye = d.shown().eye;
    }
    check(furthest < .35f, "The way back takes no leap, but moved " + std::to_string(furthest) + " m in a frame");
    check(d.pulled() > 2, "And ends in front of the wall");
}
} // namespace

int main() {
    try {
        checkSmooth();
        checkStates();
        checkOrbit();
        checkFraming();
        checkChoice();
        checkJumps();
        checkBlends();
        checkWalls();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "camera director: smoothing, lenses, rigs, choice, jumps, blends and walls passed\n";
}
