// SPDX-License-Identifier: MIT
// Toy Town: two hundred people with something to do. They walk around each other, over a bridge and up the stairs, and
// find another way when you put a crate in front of them. town.hpp has the measures and the models, and the window,
// keyboard and web page are the starter's (host/). Who walks where is RaySynapse::navigation: docs/navigation.md.
#include "host/game.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "raster.hpp"
#include "town.hpp"

#include <raysynapse/device/debug.hpp>
#include <raysynapse/navigation/crowd.hpp>
#include <raysynapse/navigation/flock.hpp>
#include <raysynapse/navigation/scene.hpp>
#include <raysynapse/render/camera-director.hpp>
#include <raysynapse/text/hud.hpp>

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>

using namespace raysynapse;
using namespace town;

namespace {
constexpr unsigned people = 200, birds = 18, mostCrates = 24;
constexpr float walkSpeed = 3.2f, runSpeed = 5.6f;
constexpr std::uint8_t lawn = 1; // A kind of ground. The other one is 0, the paving.
inline vec3 sunward() { return glm::normalize(vec3(.58f, .60f, .55f)); }

// Path costs: a lawn costs more than paving, so people walk around it, and a jump costs little.
navigation::Who townsfolk() {
    navigation::Who who;
    who.price[lawn] = 2.5f, who.jumping = .3f;
    return who;
}
struct Person {
    stage::Object object;
    float size = 1, phase = 0, rest = 0; // The rest is in seconds, before the next errand.
};
struct Bird {
    stage::Object body, left, right;
    navigation::Member who;
    std::size_t perch = 0;
    float rest = 0, sits = 0, beat = 0, turn = 0; // `sits` goes from 0 in the air to 1 on its feet.
};
struct Crate {
    stage::Object object;
    vec3 at{0};
    float turn = 0, high = 0, speed = 0; // Metres above the ground, while it falls.
    navigation::Obstacle obstacle;
};
// Jump height for crossing the river on the stones, added to the straight line of the crowd.
float hop(vec3 at) {
    constexpr std::array z{-3.5f, -1.5f, 0.f, 1.5f, 3.5f};
    for (std::size_t i = 0; i + 1 < z.size(); ++i)
        if (const float part = (at.z - z[i]) / (z[i + 1] - z[i]); part >= 0 && part <= 1)
            return 1.8f * part * (1 - part);
    return 0;
}
} // namespace

class ToyTown final : public host::Game {
    // The picture.
    stage::Stage stage;
    const materials::Panorama above = morning(sunward());
    const materials::Environment sky = materials::bakeEnvironment(above.width, above.height, above.pixels, 64, 128);
    const materials::SkyPicture backdrop = materials::makeSkyPicture(above);
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Config config;
    host::OutputSwitch output;
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    camera::Director cameras;
    camera::Subject subject;
    camera::Orbit follow{.distance = 13, .settle = .25f, .highest = -.12f, .pitch = -.56f, .lens = {.frame = .62f}};
    camera::Fly fly{.lens = {.frame = .62f}};
    bool flying = false, ways = false;

    // Navigation map and crowd. The map is declared first, because the crowd uses it.
    navigation::Map map{{.body = {.radius = .28f, .height = 1.7f, .step = .3f, .jumpDown = 1.8f}}}; // It finds where people can jump down.
    navigation::Crowd crowd{map, {.near = 80}};
    // Navigation volume for the birds, from the same walls, roofs and crates. A bird is a sphere with a diameter of
    // 60 centimetres there.
    navigation::Volume air{map, {.radius = .3f, .rooms = {{.low = {-half, 0, -half}, .high = {half, 9, half}}}}};
    navigation::Flock flock{air};
    const std::vector<vec3> perch = perches();
    std::vector<Bird> flyers;
    navigation::Door bridgeWay, gateWay;
    navigation::Platform raftGround;
    std::array<navigation::Link, 2> raftWays{}; // On the south bank, where z is above 0, and on the north bank.
    std::vector<vec3> errands;
    std::vector<Person> folk;
    std::vector<navigation::Member> members; // The same people as members of the crowd.
    std::vector<Crate> crates;
    stage::Model box{};
    stage::Object bridgeDeck{}, gateLeaf{}, raftDeck{}, raftRod{};
    bool bridgeDown = true, gateOpen = true;
    float bridgeUp = 0, gateTurn = 1; // From 0 to 1.
    float raftZ = raftEnd, raftStill = 0; // Where it is, and seconds since somebody got on or off.
    std::size_t raftGoes = 0;             // To which bank.
    unsigned rides = 0, jumps = 0;
    Chance chance{20261225};

    // The player.
    navigation::Member me;
    stage::Object hero{};
    vec3 at{-7, 0, 9.5f}, velocity{0}, step{0}; // The step is what is left of one onto the raft.
    bool aboard = false;
    float heading = glm::pi<float>(), phase = 0, time = 0, milliseconds = 0;

    void build() {
        const auto floor = stage.load(ground(), "Ground"), rest = stage.load(things(), "Things"), deck = stage.load(bridge(), "Bridge");
        for (const auto model : {floor, rest, stage.load(water(), "Water")})
            (void)stage.spawn(model);
        const navigation::Pose over{.at = bridgeAt - vec3(0, 0, bridgeSize.z / 2)};
        bridgeDeck = stage.spawn(deck, glm::translate(mat4(1), over.at));
        gateLeaf = stage.spawn(stage.load(gate(), "Gate"));
        box = stage.load(crate(), "Crate");

        // The map reads the same models that are drawn.
        (void)map.add(navigation::meshOf(stage, floor));
        (void)map.add(navigation::meshOf(stage, deck), over);
        (void)map.add(navigation::meshOf(stage, rest).as(0, false)); // Obstacles only: nobody walks on a roof.
        for (const auto& h : houses) // The houses are hollow, so exclude their inside from the targets.
            (void)map.block(navigation::box(h.size), {.at = h.at + vec3(0, h.size.y / 2, 0), .turn = glm::angleAxis(h.turn * glm::half_pi<float>(), vec3(0, 1, 0))});
        for (const auto& l : lawns)
            (void)map.mark(navigation::box({l.high.x - l.low.x, 1, l.high.y - l.low.y}), {.at = {(l.low.x + l.high.x) / 2, 0, (l.low.y + l.high.y) / 2}}, lawn);
        bridgeWay = map.door(navigation::box({bridgeSize.x, 3, 2 * bank - .4f}), {.at = bridgeAt});
        gateWay = map.door(navigation::box({.5f, 2, gateWide}), {.at = gateAt + vec3(0, 1, 0)});
        map.open(bridgeWay, bridgeDown), map.open(gateWay, gateOpen);
        (void)map.link({.from = {stonesAt, 0, 3.5f}, .to = {stonesAt, 0, -3.5f}, .seconds = 2.4f, .room = 2});
        // The raft is ground that moves. Two links lead onto it, and people wait until it is there: see moveRaft().
        const auto planks = stage.load(raft(), "Raft");
        raftDeck = stage.spawn(planks), raftRod = stage.spawn(stage.load(raftHand(), "Hand of the raft"));
        raftGround = map.platform({.at = {raftAt, 0, raftZ}});
        (void)map.add(navigation::meshOf(stage, planks), {}, 1, raftGround);
        for (const int i : {0, 1}) {
            const float side = i ? -1.f : 1.f;
            raftWays[std::size_t(i)] = map.link({.from = {raftAt, 0, side * (bank + .4f)}, .to = {0, 0, side * .7f}, .seconds = .5f, .toOn = raftGround, .gap = 1.3f, .wait = 2});
        }
        map.finish();

        // In front of every door, around the fountain, at the stalls and benches, and in the garden.
        for (const auto& h : houses)
            errands.push_back(h.step());
        for (int i = 0; i < 8; ++i)
            errands.push_back(fountain + 3.2f * vec3(std::sin(float(i) * .785f), 0, std::cos(float(i) * .785f)));
        for (const auto& s : stalls)
            errands.push_back(s + vec3(0, 0, 1.6f)), errands.push_back(s + vec3(0, 0, 3.4f));
        for (const auto& b : benches)
            errands.push_back(b + vec3(0, 0, 1));
        errands.insert(errands.end(), {{14.5f, 0, 10}, {18.4f, 0, 13}, {22.5f, 0, 16.5f}, {10.6f, 0, 13.5f}});
        std::vector<stage::Model> bodies;
        for (const auto coat : coats)
            bodies.push_back(stage.load(person(coat), "Person"));
        const auto who = townsfolk();
        for (unsigned i = 0; i < people; ++i) {
            const auto spot = map.random([&] { return chance(); }, at, 60, who).value_or(navigation::Spot{at}); // Anywhere with a way to the player.
            const float size = i % 6 ? chance.between(.92f, 1.08f) : chance.between(.6f, .72f); // Every sixth is a child.
            folk.push_back({.object = stage.spawn(bodies[i % bodies.size()], glm::translate(mat4(1), spot.at)), .size = size, .phase = chance() * 6, .rest = chance() * 2});
            members.push_back(crowd.add({.at = spot.at, .radius = .28f * std::min(size, 1.f), .speed = chance.between(1.3f, 2.3f), .acceleration = 6, .turning = 7, .weight = size, .who = who, .tag = i}));
        }
        const auto left = stage.load(wing(Look::sky), "Wing");
        for (unsigned i = 0; i < birds; ++i) {
            Bird one{.body = stage.spawn(stage.load(bird(i % 3 ? Look::sky : Look::yellow), "Bird")), .left = stage.spawn(left), .right = stage.spawn(left), .who = {}, .perch = i * perch.size() / birds, .rest = chance.between(1, 12), .turn = chance.between(0, 6)};
            one.who = flock.add({.at = overIt(perch[one.perch]), .speed = chance.between(4, 6), .acceleration = 9, .tag = i});
            flyers.push_back(one);
        }
        // The player is one of the crowd, so that all make way. The game moves this one itself.
        hero = stage.spawn(stage.load(person(Look::red, true), "Player"));
        me = crowd.add({.at = at, .speed = runSpeed, .weight = 1000, .driven = true, .tag = people});
    }

    // ---- What happens ----
    void send(unsigned i) { // Gives an idle agent its next target.
        const vec3 goal = errands[std::size_t(chance() * float(errands.size())) % errands.size()];
        const auto spot = chance() < .25f ? map.random([&] { return chance(); }, crowd.state(members[i]).at, 15, townsfolk()) : map.nearest(goal + vec3(chance.between(-1.2f, 1.2f), 0, chance.between(-1.2f, 1.2f)));
        if (spot && !spot->on) // The raft is not a valid place to stay.
            crowd.go(members[i], spot->at, {.stop = .3f});
        folk[i].rest = chance.between(1, 7);
    }
    [[nodiscard]] vec3 overIt(vec3 place) const { return air.nearest(place + vec3(0, .4f, 0), 1.5f).value_or(place + vec3(0, 2, 0)); }
    // A bird sits for a while, or until the player comes near. Then it looks for a free perch.
    void moveBirds(float seconds) {
        for (auto& one : flyers) {
            const auto now = flock.state(one.who);
            const bool there = now.doing == navigation::Doing::arrived || now.doing == navigation::Doing::standing;
            one.sits = std::clamp(one.sits + (there ? 3.f : -5.f) * seconds, 0.f, 1.f);
            const float scare = glm::distance(at + vec3(0, 1, 0), perch[one.perch]);
            if ((there || now.doing == navigation::Doing::stopped) && ((one.rest -= seconds) <= 0 || scare < 2.6f)) {
                const auto next = std::size_t(chance() * float(perch.size())) % perch.size();
                if (std::ranges::none_of(flyers, [&](const Bird& other) { return other.perch == next; }) && glm::distance(at, perch[next]) > 4)
                    one.perch = next, one.rest = chance.between(4, 18), flock.go(one.who, overIt(perch[next]), {.stop = .1f});
            }
            const vec3 level(now.velocity.x, 0, now.velocity.z);
            if (glm::length(level) > .4f)
                one.turn += std::remainder(std::atan2(level.x, level.z) - one.turn, glm::two_pi<float>()) * std::min(1.f, 8 * seconds);
            // It glides on the way down, and beats its wings hard on the way up and before it lands.
            const float effort = std::clamp(.55f + .35f * now.velocity.y + .5f / (.5f + now.left), .12f, 1.f), s = glm::smoothstep(0.f, 1.f, one.sits);
            one.beat += (9 + 14 * effort) * seconds;
            const float lift = glm::mix(.15f + .8f * effort * std::sin(one.beat), -1.25f, s);
            const float nose = -.7f * (1 - s) * std::clamp(now.velocity.y / 6, -.8f, .8f);
            const mat4 body = glm::scale(glm::rotate(glm::rotate(glm::translate(mat4(1), glm::mix(now.at - vec3(0, .2f, 0), perch[one.perch], s)), one.turn, vec3(0, 1, 0)), nose, vec3(1, 0, 0)), vec3(1.7f));
            (void)stage.move(one.body, body);
            const vec3 folded(1 - .55f * s, 1, 1);
            (void)stage.move(one.right, glm::scale(glm::rotate(glm::translate(body, vec3(.07f, .17f, 0)), lift, vec3(0, 0, 1)), folded));
            (void)stage.move(one.left, glm::scale(glm::rotate(glm::translate(body, vec3(-.07f, .17f, 0)), glm::pi<float>() - lift, vec3(0, 0, 1)), folded));
        }
    }
    void walk(const host::Input& input, float seconds) {
        const vec2 stick = input.move();
        const float s = std::sin(follow.yaw), c = std::cos(follow.yaw); // Up on the stick is away from the camera.
        const vec3 wanted = vec3(stick.x * c + stick.y * s, 0, stick.x * s - stick.y * c) * (input.down(host::Key::shift) ? runSpeed : walkSpeed);
        velocity += (wanted - velocity) * std::min(1.f, 12 * seconds);
        const vec3 before = at;
        if (const auto here = map.nearest(at)) // Slides along walls and up the stairs, and never leaves the map.
        {
            auto next = map.slide(*here, here->at + velocity * seconds);
            const float pace = glm::length(velocity);
            if (pace > .5f && glm::distance(next.at, here->at) < .5f * pace * seconds) { // At the end of its ground. One long step leads onto the raft, or off it.
                if (const auto over = map.nearest(here->at + velocity / pace, {.side = .3f, .up = .3f, .down = .3f}); over && over->on != here->on)
                    step += here->at - over->at, next = *over;
                else if (const auto below = map.nearest(here->at + velocity / pace, {.side = .3f, .down = 1.8f}); below && below->at.y < here->at.y - .4f)
                    if (const auto way = map.path(here->at, below->at); way && way.length < 3 && std::ranges::any_of(way.corners, &navigation::Corner::jumps)) // Down from a ledge, where the crowd jumps too.
                        step += here->at - below->at, next = *below;
            }
            at = next.at, aboard = bool(next.on);
        }
        step *= std::exp(-9 * seconds);
        crowd.moved(me, at, velocity);
        if (glm::length(stick) > .05f)
            heading += std::remainder(std::atan2(wanted.x, wanted.z) - heading, glm::two_pi<float>()) * std::min(1.f, 11 * seconds);
    }
    void dropCrate() {
        const auto view = cameras.shown();
        const auto hit = stage.pick({view.eye, view.forward(), 60.f}, [&](stage::Object object) { return object != hero && std::ranges::none_of(folk, [&](const Person& one) { return one.object == object; }); });
        const auto spot = hit ? map.nearest(hit->position, {.side = 2, .up = .5f, .down = 3}) : std::nullopt;
        if (!spot || spot->on) // No crates on the raft.
            return;
        if (crates.size() == mostCrates)
            removeCrate(crates.begin());
        crates.push_back({.object = stage.spawn(box, glm::translate(mat4(1), spot->at + vec3(0, 4, 0))), .at = spot->at, .turn = chance.between(-.4f, .4f), .high = 4, .obstacle = {}});
    }
    // It crosses when somebody waits on the other bank or is on board. It first waits until nobody has boarded or left
    // for a while, or until it is full.
    void moveRaft(float seconds) {
        const auto place = [&](float z) { return z * (raftGoes ? -1.f : 1.f); };
        raftStill += seconds;
        for (const auto& one : crowd.crossings())
            if (jumps += one.jumps; one.link == raftWays[0] || one.link == raftWays[1])
                raftStill = 0, ++rides;
        const bool there = place(raftZ) >= raftEnd;
        const bool full = std::ranges::count_if(crowd.agents(), [](const auto& agent) { return agent.on && agent.doing != navigation::Doing::crossing; }) >= raftHolds;
        if (there && raftStill > (full ? .6f : raftStays) && (crowd.waiting(raftWays[1 - raftGoes]) || aboard))
            raftGoes = 1 - raftGoes;
        else if (!there)
            raftStill = 0;
        const float z = std::clamp(raftZ + place(raftSpeed) * seconds, -raftEnd, raftEnd);
        if (aboard) // It carries the player along. The crowd does that for all others.
            at.z += z - raftZ;
        raftZ = z;
        const navigation::Pose pose{.at = {raftAt, -.02f + .02f * std::sin(time * 1.9f), raftZ}, .turn = glm::angleAxis(.012f * std::sin(time * 1.3f), vec3(0, 0, 1)) * glm::angleAxis(.016f * std::sin(time * 1.6f + 1), vec3(1, 0, 0))};
        map.drive(raftGround, pose);
        const mat4 shown = glm::translate(mat4(1), pose.at) * glm::mat4_cast(pose.turn);
        (void)stage.move(raftDeck, shown), (void)stage.move(raftRod, glm::translate(shown, vec3(raftSize.x / 2 - .08f, 0, 0)));
    }
    std::vector<Crate>::iterator removeCrate(std::vector<Crate>::iterator one) {
        map.remove(one->obstacle);
        (void)stage.remove(one->object);
        return crates.erase(one);
    }
    void moveThings(float seconds) {
        for (auto& c : crates) {
            if (!c.obstacle) {
                c.speed += 20 * seconds, c.high = std::max(0.f, c.high - c.speed * seconds);
                if (c.high == 0) // The crate has landed. From the next update on it blocks the way.
                    c.obstacle = map.block(navigation::box(vec3(crateSize)), {.at = c.at + vec3(0, crateSize / 2, 0), .turn = glm::angleAxis(c.turn, vec3(0, 1, 0))});
            }
            (void)stage.move(c.object, glm::rotate(glm::translate(mat4(1), c.at + vec3(0, c.high, 0)), c.turn, vec3(0, 1, 0)));
        }
        // The way over the bridge shuts first. The bridge goes up when nobody is left on it.
        const auto on = [](vec3 p) { return std::abs(p.x - bridgeAt.x) < bridgeSize.x / 2 + .3f && std::abs(p.z) < bridgeSize.z / 2 + .2f; };
        const bool empty = !on(at) && std::ranges::none_of(crowd.agents(), [&](const auto& agent) { return on(agent.at); });
        if (!bridgeDown && empty && bridgeUp == 0) // Crates on it are gone.
            for (auto one = crates.begin(); one != crates.end();)
                one = on(one->at) ? removeCrate(one) : one + 1;
        if (bridgeDown || empty || bridgeUp > 0)
            bridgeUp = std::clamp(bridgeUp + (bridgeDown ? -.8f : .6f) * seconds, 0.f, 1.f);
        if (bridgeDown && bridgeUp == 0 && !map.isOpen(bridgeWay))
            map.open(bridgeWay, true);
        (void)stage.move(bridgeDeck, glm::rotate(glm::translate(mat4(1), bridgeAt - vec3(0, 0, bridgeSize.z / 2)), -1.15f * glm::smoothstep(0.f, 1.f, bridgeUp), vec3(1, 0, 0)));
        gateTurn = std::clamp(gateTurn + (gateOpen ? 3.f : -3.f) * seconds, 0.f, 1.f);
        (void)stage.move(gateLeaf, glm::rotate(glm::translate(mat4(1), gateAt - vec3(0, 0, gateWide / 2)), 1.75f * glm::smoothstep(0.f, 1.f, gateTurn), vec3(0, 1, 0)));
    }
    // The feet stay on the ground and the body rocks from side to side, like a wooden toy.
    [[nodiscard]] static mat4 standing(vec3 where, float turn, float phase, float moves, float size) {
        const float rock = std::sin(phase) * moves;
        return glm::scale(glm::rotate(glm::rotate(glm::translate(mat4(1), where + vec3(0, .05f * std::abs(rock), 0)), turn, vec3(0, 1, 0)), .13f * rock, vec3(0, 0, 1)), vec3(size));
    }
    // Distance along the ray to the nearest house, or the length of the ray when none is in the way.
    [[nodiscard]] static float freeWay(const render::Ray& ray) {
        float nearest = ray.distance;
        for (const auto& h : houses) {
            const vec3 size = int(h.turn) % 2 ? vec3(h.size.z, h.size.y, h.size.x) : h.size, low = h.at - vec3(size.x, 0, size.z) / 2.f, high = h.at + vec3(size.x / 2, size.y + 1, size.z / 2);
            const vec3 p = (low - ray.origin) / ray.direction, q = (high - ray.origin) / ray.direction;
            const vec3 a = glm::min(p, q), b = glm::max(p, q);
            const float from = std::max({a.x, a.y, a.z, 0.f}), to = std::min({b.x, b.y, b.z});
            if (from < to)
                nearest = std::min(nearest, from);
        }
        return nearest;
    }

    [[nodiscard]] std::array<unsigned, 7> count() const { // How many do what.
        std::array<unsigned, 7> all{};
        for (const auto& agent : crowd.agents())
            if (agent.tag < people)
                ++all[std::size_t(agent.doing)];
        return all;
    }
    void write(const camera::Frame& shot, unsigned width, unsigned height) {
        hud.clear();
        (void)fonts.beginFrame();
        const float unit = std::min(float(height) / 720, float(width) / 760);
        if (ways) {
            render::DebugLines lines;
            map.draw(lines, {.eye = at, .distance = 16});
            crowd.draw(lines, at, 16), flock.draw(lines, at, 60);
            (void)gpu::drawDebug(hud, lines, shot.camera, {0, 0, width, height}, {.maxQuads = 12000});
        }
        const auto line = [&](std::string_view words, vec2 place, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - place.x * unit};
            if (style.size < 4 || style.width <= 0)
                return;
            text::draw(hud, fonts, font, words, (place + vec2(0, 2)) * unit, style, {0, 0, 0, .55f});
            text::draw(hud, fonts, font, words, place * unit, style, colour);
        };
        const float low = float(height) / unit;
        line("Toy Town", {32, 22}, 36);
        line(hint(), {34, 74}, 18);
        line("W A S D walk   Shift run   1 crate   2 clear   3 call everyone   E bridge   Q garden gate   4 ways", {34, low - 42}, 18);
        if (ways) {
            const auto doing = count();
            char words[160];
            std::snprintf(words, sizeof words, "%u people: %u walk, %u wait for a stone or the raft, %u hop. All of it takes %.2f ms a frame", people, doing[1], doing[2], doing[3], double(milliseconds));
            line(words, {34, 104}, 18, {.7f, 1, .75f, 1});
        }
        if (!problem.empty())
            line(problem, {34, low - 72}, 18, {1, .82f, .3f, 1});
        if (!flying && !host::quiet) // Where a crate goes.
            for (const auto& [size, colour] : {std::pair(9 * unit, vec4(0, 0, 0, .45f)), std::pair(5 * unit, vec4(1))})
                hud.rect({(float(width) - size) / 2, (float(height) - size) / 2, size, size}, colour);
    }
    [[nodiscard]] const char* hint() const {
        if (!bridgeDown)
            return bridgeUp > 0 ? "Everybody takes the stones now, two at a time. Press E to let the bridge down." : "The bridge goes up when the last one is off it.";
        if (glm::distance(at, bridgeAt) < 6)
            return "Press E to pull up the bridge.";
        if (aboard)
            return "The raft goes when nobody else gets on.";
        if (glm::distance(at, vec3(raftAt, 0, 0)) < 5.5f)
            return "The raft comes when somebody waits for it. Walk onto it when it is here.";
        if (at.x > terraceLow.x - 1 && at.z < terraceHigh.z + 7 && at.z > terraceLow.z)
            return at.y > 1 ? "There is a gap in the rail. Walk off the edge there, and you jump down." : "Some take the stairs, and some jump down where the rail has a gap.";
        if (glm::distance(at, gateAt) < 6)
            return gateOpen ? "Press Q to shut the garden. There is another way in at the back." : "The gate is shut, so they walk around. Press Q to open it.";
        if (!crates.empty())
            return "They find a way around it. Can you close a street? Press 2 to clear them all.";
        return "Press 1 to put a crate in their way, and 4 to see the ways they take.";
    }
    void restart() {
        pipeline.reset();
        auto q = raster::quality(sky, stage.scene());
        if (backdrop.levels)
            q.sky = &backdrop;
        q.diffuseGrid = raster::bounces();
        q.screenReflections = raster::level().reflections;
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, q);
        raster::shadows(*pipeline);
    }

  public:
    ToyTown(const gpu::Config& c, const std::filesystem::path& content) : config(c), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {
        build();
        restart();
        cameras.farClip = 160;
        cameras.walls = freeWay;
        subject.move(at + vec3(0, 1.2f, 0));
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }
    void state(host::StateWriter& out) const override {
        const auto doing = count();
        const auto ground = map.stats();
        const auto number = [](const char* name, auto value) { return "\"" + std::string(name) + "\":" + std::to_string(value); };
        out.json("town", "{" + number("people", people) + "," + number("walking", doing[1]) + "," + number("waiting", doing[2]) + "," + number("crossing", doing[3]) + "," + number("arrived", doing[4]) + "," + number("stopped", doing[5]) + "," +
                             number("polygons", ground.polygons) + "," + number("bytes", ground.bytes) + "," + number("crates", crates.size()) + "," + number("bridge", bridgeUp) + "," + number("raft", raftZ) + "," + number("rides", rides) + "," + number("jumps", jumps) + "," + number("flying", std::ranges::count(flock.flyers(), navigation::Doing::going, &navigation::Flyer::doing)) + "," + "\"aboard\":" + (aboard ? "true" : "false") + "," + number("milliseconds", milliseconds) + "," +
                             "\"at\":[" + std::to_string(at.x) + "," + std::to_string(at.y) + "," + std::to_string(at.z) + "]," + number("problems", map.problems().size()) + "}");
    }
    void inspect(host::StateSnapshot& out) const override {
        out.hasCamera = observed.hasCamera, out.camera = observed.camera, out.lighting = observed.lighting;
        out.stats = observed.stats, out.localLights = observed.localLights, out.cascades = observed.cascades;
    }
    // Drop a crate, raise the bridge, call everybody and lower the bridge. Deterministic, for a test.
    host::Input script(unsigned frame) override {
        const auto bit = [](host::Key key) { return 1u << unsigned(key); };
        host::Input input;
        const unsigned when = frame % 1500;
        if (when < 90)
            input.held |= bit(host::Key::w);
        if (when == 100)
            input.edges |= bit(host::Key::digit1);
        if (when == 200 || when == 900)
            input.edges |= bit(host::Key::e);
        if (when == 240 || when == 1000)
            input.edges |= bit(host::Key::q);
        if (when == 700)
            input.edges |= bit(host::Key::digit3);
        if (when == 1200)
            input.edges |= bit(host::Key::digit2);
        return input;
    }

    void update(const host::Input& input, float seconds) override {
        time += seconds;
        if (input.pressed(host::Key::backtick))
            flying = !flying, fly.begin(cameras.shown());
        if (input.pressed(host::Key::digit1))
            dropCrate();
        if (input.pressed(host::Key::digit2))
            while (!crates.empty())
                removeCrate(crates.end() - 1);
        if (input.pressed(host::Key::digit3)) { // Together: each gets a place of its own around the player.
            crowd.go(members, aboard ? vec3(raftAt, 0, raftZ > 0 ? 5.f : -4.5f) : at); // All of them do not fit on the raft.
            for (auto& one : folk)
                one.rest = 8;
        }
        if (input.pressed(host::Key::digit4))
            ways = !ways;
        if (!flying && input.pressed(host::Key::e))
            if (bridgeDown = !bridgeDown; !bridgeDown)
                map.open(bridgeWay, false); // It opens again when the bridge is down: see moveThings().
        if (!flying && input.pressed(host::Key::q))
            map.open(gateWay, gateOpen = !gateOpen);
        walk(flying ? host::Input{} : input, seconds);
        moveThings(seconds);
        moveRaft(seconds);

        const auto begun = std::chrono::steady_clock::now();
        map.update();
        crowd.look(at);
        crowd.update(seconds);
        flock.update(seconds);
        const float took = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begun).count();
        milliseconds += (took - milliseconds) * .05f;

        moveBirds(seconds);
        // Copies the places of the agents to their models.
        for (const auto& agent : crowd.agents()) {
            const float pace = glm::length(vec2(agent.velocity.x, agent.velocity.z));
            if (agent.member == me) {
                phase += pace * 3.4f * seconds;
                (void)stage.move(hero, standing(at + step, heading, phase, std::min(1.f, pace), 1));
                continue;
            }
            auto& one = folk[agent.tag];
            const bool off = agent.doing == navigation::Doing::crossing, hops = off && std::abs(agent.at.x - stonesAt) < 1 && std::abs(agent.at.z) < 4; // A jump already has its own curve.
            one.phase += pace * 4.2f / one.size * seconds;
            const vec3 where = agent.at + vec3(0, hops ? hop(agent.at) : 0, 0);
            (void)stage.move(one.object, standing(where, std::atan2(agent.facing.x, agent.facing.z), one.phase, off ? 0 : std::min(1.f, pace), one.size));
            const bool idle = agent.doing == navigation::Doing::arrived || agent.doing == navigation::Doing::standing || agent.doing == navigation::Doing::stopped;
            if (idle && (one.rest -= seconds) <= 0)
                send(unsigned(agent.tag));
        }

        subject.move(at + step + vec3(0, 1.2f, 0));
        cameras.offer(0, follow.update(subject, flying ? vec2(0) : input.look, seconds), {.name = "follow"});
        if (flying) {
            const auto stick = input.move();
            fly.speed = input.down(host::Key::shift) ? 15.f : 5.f;
            cameras.offer(1, fly.update({stick.x, float(input.down(host::Key::e)) - float(input.down(host::Key::q)), stick.y}, input.look, seconds), {.priority = 1, .leave = .4f, .name = "free flight"});
        }
        cameras.step(seconds);
        if (const auto report = stage.update(seconds); !report)
            problem = report.message();
        else if (!map.problems().empty())
            problem = map.problems().back();
    }

    void draw(unsigned width, unsigned height) override {
        const auto shot = cameras.frame(width, height);
        gpu::Lighting light;
        light.clear = vec4(.75f, .80f, .84f, 1);
        light.direction = sunward();
        light.radiance = vec3(3.5f, 2.9f, 2.2f);
        light.exposure *= 1.3f; // For Low. The other levels use automatic exposure.
        const vec3 ahead = shot.camera.forward;
        auto effects = raster::frame(at + vec3(ahead.x, 0, ahead.z) * 5.f, false, output, *pipeline);
        effects.extent = 20; // Metres that the one sun map of Low covers to each side.
        pipeline->setLights({});
        write(shot, width, height);
        pipeline->resize(width, height);
        (void)stage.sync(*pipeline);
        pipeline->setHud(hud);
        const render::ViewInput view{.camera = shot.camera, .width = width, .height = height, .time = time, .sampling = render::Sampling::temporal, .shot = shot.number};
        observed.draw(*pipeline, view, light, effects, stage.policy(), raster::level().cascades);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<ToyTown>(config, content);
}
