#include "fx-runtime.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
namespace fx = raysynapse::render::fx;

const std::array sources{
    fx::Source::segment({0, -1, 0}, {0, 1, 0}, .5f),
    fx::Source::point({2, 0, 3}),
};

const fx::Emitter emitter{
    .particle = {.velocityMin = {-1, -2, -3}, .velocityMax = {1, 2, 3}, .radius = .05f, .drag = 1.f},
    .particlesPerSecond = 12,
};

void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void reject(auto attempt, std::string_view diagnostic) {
    try {
        attempt();
    } catch (const std::invalid_argument& e) {
        check(std::string_view(e.what()).find(diagnostic) != std::string_view::npos, "Wrong diagnostic");
        return;
    }
    throw std::runtime_error("Expected validation failure");
}

void lifecycle() {
    fx::World world({.particles = 32, .emitters = 1});
    auto source = sources;
    const auto handle = world.play(emitter, {.source = source, .seed = 42});
    source[0].radius = 10;
    check(world.inspect(handle).source[0].radius == sources[0].radius, "Source ownership");
    check(world.inspect(handle).windUnit == "m/s", "Velocity units");
    reject([&] { (void)world.play(emitter, {.source = sources}); }, "limits.emitters");
    world.pause(true);
    world.advance();
    check(!world.tick() && world.paused(), "Global pause");
    for (int i = 0; i < 5; ++i)
        world.step();
    check(world.tick() == 5 && world.stats().live == 1, "Single step");
    const auto first = world.particles().front();
    check(first.owner == handle, "Particle owner");
    const auto axis = glm::normalize(sources[0].b - sources[0].a);
    const auto offset = first.position - sources[0].a;
    check(std::abs(glm::length(glm::cross(axis, offset)) - sources[0].radius) < 1e-6f, "Source radius");
    world.pause(false);
    world.pause(handle, true);
    world.advance();
    check(world.inspect(handle).tick == 5 && world.particles().front() == first, "Emitter pause");
    world.pause(handle, false);
    world.setWind(handle, glm::vec3{1.4f, 0, 0});
    world.setEnabled(handle, false);
    for (int i = 0; i < 30; ++i)
        world.advance();
    const auto out = world.inspect(handle);
    check(!out.enabled && world.stats().emitted == 1 && world.particles().front().age == .5f,
          "Disabled emitter must keep existing particles moving");
    world.setEnabled(handle, true);
    for (int i = 0; i < 5; ++i)
        world.advance();
    check(world.stats().emitted == 2, "Resume spawning");
    world.restart(handle);
    check(world.inspect(handle).tick == 0 && world.inspect(handle).wind == glm::vec3(0), "Reset controls");
    for (int i = 0; i < 5; ++i)
        world.step();
    const auto second = world.particles().front();
    check(first.position == second.position && first.velocity == second.velocity && first.id != second.id,
          "Restart the seed without reusing IDs");
    world.attach(handle, world.inspect(handle).source.subspan(1));
    check(world.particles().front() == second && world.inspect(handle).source.size() == 1, "Teleport");
    world.stop(handle, fx::Stop::Drain);
    reject([&] { world.setEnabled(handle, true); }, "restart");
    for (int i = 0; i < 59; ++i)
        world.step();
    check(world.alive(handle) && world.inspect(handle).draining, "Early retirement");
    world.step();
    check(!world.alive(handle) && !world.stats().active && world.particles().empty(), "Drain");
    const auto next = world.play(emitter, {.source = sources});
    check(next.slot == handle.slot && next.generation != handle.generation, "Slot generation");
    reject([&] { world.stop(handle, fx::Stop::Kill); }, "stale");
    reject([&] { (void)world.inspect({}); }, "stale");
    for (int i = 0; i < 6; ++i)
        world.step();
    world.emit(fx::ParticleSpec{}, {.position = sources[0].a, .count = 8});
    world.stop(next, fx::Stop::Kill);
    check(!world.alive(next) && world.stats().live == 8, "Kill must preserve independent bursts");

    const auto empty = world.play({.particlesPerSecond = 0}, {.source = sources});
    world.pause(empty, true);
    world.stop(empty, fx::Stop::Drain);
    world.advance();
    check(!world.alive(empty), "Drain releases an empty emitter on the next tick");
}

void shapes() {
    // One point and one line emit alternately, independent of any render geometry.
    const std::array pair{fx::Source::point({3, 5, 7}),
                          fx::Source::segment({-1, 5, 0}, {1, 5, 0})};
    fx::World world;
    const auto h = world.play({.particle = {.acceleration = {2, 0, 0}}, .particlesPerSecond = 120},
                              {.source = pair, .seed = 19, .enabled = false});
    world.advance();
    check(world.particles().empty(), "Initially disabled");
    world.setEnabled(h, true);
    world.advance();
    check(world.particles().size() == 2, "Two particles per tick");
    const auto stream = world.particles();
    check(stream[0].position == pair[0].a && stream[0].velocity == glm::vec3(0), "Exact point");
    const auto line = stream[1].position;
    check(line.y == 5 && line.z == 0 && std::abs(line.x) <= 1, "On line");
    world.attach(h, sources);
    world.advance();
    const auto moved = world.particles().front().position;
    check(moved.x > 3 && moved.y == 5 && moved.z == 7, "Arbitrary acceleration axis");
    check(world.particles()[3].position == sources[1].a, "Reattached point");
    world.restart(h);
    check(world.particles().empty() && !world.inspect(h).enabled, "Restart restored disabled state");

    // A hollow cylinder should span the full circumference, on either side of every axis.
    const std::array ring{fx::Source::segment({0, 0, -1}, {0, 0, 1}, 2)};
    world.attach(h, ring);
    world.setEnabled(h, true);
    unsigned quadrants = 0;
    for (int i = 0; i < 32; ++i) {
        world.advance();
        const auto p = world.particles().back().position;
        check(std::abs(p.x * p.x + p.y * p.y - 4) < 1e-5f && std::abs(p.z) <= 1, "Cylinder surface");
        quadrants |= 1u << (unsigned(p.x > 0) + 2 * unsigned(p.y > 0));
    }
    check(quadrants == 15, "Incomplete circumference");
}

void validation() {
    const auto inf = std::numeric_limits<float>::infinity();
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    reject([] { (void)fx::World::requiredBytes({.particles = UINT32_MAX}); }, "limits.particles");
    reject([] { (void)fx::World::requiredBytes({.emitters = UINT32_MAX}); }, "limits.emitters");
    fx::World w;
    reject([&] { (void)w.play({}, {}); }, "source");
    auto invalid = sources;
    invalid[1].radius = nan;
    reject([&] { (void)w.play({}, {.source = invalid}); }, "radius");
    reject([&] { (void)w.play({.particlesPerSecond = 65537}, {.source = sources}); }, "particlesPerSecond");
    std::array<fx::Source, fx::maxSources + 1> tooMany{};
    reject([&] { (void)w.play({}, {.source = tooMany}); }, "source");
    reject([&] { (void)w.play({.particle = {.acceleration = {nan, 0, 0}}}, {.source = sources}); },
           "acceleration");
    reject([&] { w.emit({.acceleration = {0, 0, -1001}}, fx::Burst{}); }, "acceleration");
    check(w.stats().active == 0, "Invalid requests consumed a slot");
    const auto h = w.play({}, {.source = sources});
    invalid[1] = {sources[1].a, sources[1].a, .1f};
    reject([&] { w.attach(h, invalid); }, "endpoints");
    reject([&] { w.setWind(h, {inf, 0, 0}); }, "wind");
    check(w.inspect(h).source[1].b == sources[1].b && w.inspect(h).wind == glm::vec3(0), "Failed edit");
    const std::array<fx::Burst, 2> malformed{{{.count = 12}, {.position = {0, 0, inf}}}};
    reject([&] { w.emit({}, malformed); }, "position");
    reject([&] { w.emit({.drag = nan}, fx::Burst{}); }, "drag");
    reject([&] { w.emit({.maxLifetime = .01f}, fx::Burst{}); }, "Lifetime");
    check(w.stats().events == 0 && w.particles().empty(), "Partial batch or phantom event");
}

void batches() {
    constexpr fx::Limits limits{.particles = 5, .emitters = 0};
    fx::World w(limits), serial(limits);
    const std::array<fx::Burst, 3> bursts{{
        {.count = 0}, {.position = {0, 1, 0}, .count = 2}, {.count = 4, .seed = 22},
    }};
    check(w.emit(emitter.particle, bursts) == 5, "Burst clipping");
    for (const auto& b : bursts)
        serial.emit(emitter.particle, b);
    check(w.particles()[0].velocity != w.particles()[2].velocity, "Independent burst seeds");
    const auto stats = w.stats();
    check(stats.dropped == 1 && stats.emitted == 5 && stats.events == 2, "Overflow counters");
    check(stats.reservedBytes >= fx::World::requiredBytes(limits), "Payload estimate");
    check(w.particles()[2].event == 2 && w.particles()[2].id == 3, "Stable event IDs");
    for (int i = 0; i < 72; ++i) {
        check(std::ranges::equal(serial.particles(), w.particles()), "Batch changed state");
        w.step();
        serial.step();
    }
    check(w.particles().empty(), "Particle recycling");
    w.emit({}, fx::Burst{});
    check(w.particles().front().id == 7, "Dropped requests consume IDs");
    fx::World disabled({0, 0});
    check(disabled.emit({}, {.count = UINT32_MAX}) == 0 && disabled.stats().dropped == UINT32_MAX &&
          disabled.stats().reservedBytes == 0, "Disabled allocation and bounded overflow");
}

void overflow() {
    // At 180/s three requests arrive each tick. The pool can retain only the first.
    fx::World world({.particles = 1, .emitters = 1});
    const fx::Emitter fast{
        .particle = {.minLifetime = .01f, .maxLifetime = .01f},
        .particlesPerSecond = 180,
    };
    const auto h = world.play(fast, {.source = sources});
    world.step();
    check(world.stats().live == 1 && world.stats().dropped == 2, "Bounded continuous emission");
    world.step();
    check(world.particles().front().id == 4 && world.particles().front().position == sources[1].a,
          "Overflow must advance source selection as well as IDs");
    world.stop(h, fx::Stop::Drain);
    world.step();
    check(!world.alive(h) && !world.stats().live && world.stats().dropped == 4, "Drain after overflow");
}

void ballistics() {
    for (const float drag : {0.f, 1e-8f, 1.6f}) {
        fx::ParticleSpec recipe;
        recipe.velocityMin = recipe.velocityMax = {1, 3, 0};
        recipe.minLifetime = recipe.maxLifetime = 2;
        recipe.acceleration = {0, -4, 2};
        recipe.drag = drag;
        fx::World w;
        w.emit(recipe, {.position = {0, 1, 0}, .wind = {-1, 0, 0}});
        for (int i = 0; i < 60; ++i)
            w.advance();
        const auto& p = w.particles().front();
        const double k = drag < 1e-7 ? 1. : -std::expm1(-double(drag)) / drag;
        const double q = drag < 1e-7 ? .5 : (1 - k) / drag;
        const double x = 2 * k - 1, y = 1 + 3 * k - 4 * q;
        if (!(std::abs(p.position.x - x) < 1e-5 && std::abs(p.position.y - y) < 1e-5 &&
              std::abs(p.position.z - 2 * q) < 1e-5)) {
            std::cerr << "drag=" << drag << " x=" << p.position.x << " y=" << p.position.y
                      << " expected x=" << x << " y=" << y << '\n';
            throw std::runtime_error("Ballistics in moving air");
        }
        check(p.age == 1 && p.interpolate(0) == p.previous && p.interpolate(1) == p.position, "Interpolation");
        reject([&] { (void)p.interpolate(2); }, "alpha");
    }
}

struct Cue {
    std::uint64_t tick;
    float wind;
    bool enabled;
};
constexpr std::array<Cue, 4> cues{{{0, .1f, true}, {45, 1.4f, true}, {72, -.6f, true}, {96, 0, false}}};

fx::Handle replay(fx::World& world, std::uint64_t tick) {
    auto handle = world.play(emitter, {.source = sources, .seed = 42});
    world.replayTo(tick, cues, [&](fx::World& w, const Cue& cue) {
        w.setWind(handle, {cue.wind, 0, 0});
        w.setEnabled(handle, cue.enabled);
    });
    return handle;
}

void replayChecks() {
    fx::World w;
    auto malformed = cues;
    malformed.back().tick = 1;
    reject([&] { w.replayTo(72, malformed, [](auto&, auto&) {}); }, "ordered");
    check(!w.tick(), "Invalid timeline advanced");
    const auto first = replay(w, 72);
    check(w.inspect(first).wind.x == -.6f, "Apply on target tick");
    const auto before = w.stats();
    std::vector<fx::Particle> saved(w.particles().begin(), w.particles().end());
    check(!saved.empty(), "Replay produced no particles");
    w.stop(first, fx::Stop::Kill);
    check(w.particles().empty() && !w.stats().active, "Return to disabled state");
    fx::World restored;
    const auto second = replay(restored, 72);
    check(std::ranges::equal(saved, restored.particles()) && before.emitted == restored.stats().emitted &&
          restored.inspect(second).tick == 72, "Exact replay from zero");
    reject([&] { restored.replayTo(20, cues, [](auto&, auto&) {}); }, "fresh world");

    for (unsigned rate : {30u, 60u, 120u}) {
        fx::World live;
        const auto handle = live.play(emitter, {.source = sources, .seed = 42});
        for (unsigned frame = 1; frame <= 72 * rate / fx::ticksPerSecond; ++frame) {
            const auto target = frame * fx::ticksPerSecond / rate;
            while (live.tick() < target) {
                for (const auto& cue : cues) {
                    if (cue.tick != live.tick())
                        continue;
                    live.setWind(handle, {cue.wind, 0, 0});
                    live.setEnabled(handle, cue.enabled);
                }
                live.advance();
            }
            for (float alpha : {0.f, .5f, 1.f})
                for (const auto& p : live.particles())
                    check(std::isfinite(p.interpolate(alpha).y), "Nonfinite presentation");
        }
        check(live.tick() == 72 && std::ranges::equal(saved, live.particles()), "View rate affected simulation");
    }
}

void sweptContacts() {
    fx::World w({.particles = 4, .events = 8, .triangles = 1});
    const std::array faces{fx::Triangle{{0, 0, 0}, {2, 0, 0}, {0, 0, 2}}};
    w.setCollider(faces, {.restitution = .5f, .friction = .25f});
    auto drop = [&](glm::vec3 start) {
        const glm::vec3 velocity{6, -960, 0};
        w.emit({.velocityMin = velocity, .velocityMax = velocity, .radius = .125f}, {.position = start});
    };
    drop({.5f, 8, 1});
    drop({1, 8, -.075f});
    drop({-.125f, 8, -.05f});
    drop({-.5f, 8, -.5f});
    w.step();
    check(w.events().size() == 3 && w.stats().impacts == 3, "Missed face, edge or corner");
    const auto& p = w.particles()[0];
    check(p.velocity == glm::vec3(4.5f, 480, 0) && std::abs(p.position.y - 4.1875f) < 1e-5f,
          "Reflect remainder");
    check(w.events()[0].id == p.id && w.events()[0].position.y == 0.f &&
              w.events()[0].normal == glm::vec3(0, 1, 0),
          "Face event");
    check(w.events()[1].normal.z < -.5f && w.events()[1].position.z == 0.f, "Cylinder contact");
    check(w.events()[2].position == glm::vec3(0), "Vertex contact");
    check(w.particles()[3].position.y < 0.f, "False hit outside finite triangle");
}

void contactsAgainstReference() {
    // At closest approach to the plane, a vertical segment hits exactly when
    // the horizontal point is within one radius of the 2D triangle.
    constexpr int side = 40;
    fx::World w({.particles = side * side, .emitters = 0, .events = side * side, .triangles = 64});
    std::array<fx::Triangle, 64> mesh{};
    for (unsigned i = 0; i < mesh.size(); ++i) {
        const float y = -float(i) * .1f;
        mesh[i] = {{0, y, 0}, {0, y, 2}, {2, y, 0}};
    }
    mesh.back() = mesh.front();
    w.setCollider(mesh);
    mesh.front().a = {0, 0, 2};
    reject([&] { w.setCollider(mesh); }, "degenerate");
    mesh.back().a.x = std::numeric_limits<float>::quiet_NaN();
    reject([&] { w.setCollider(std::span(mesh).last(1)); }, "components");
    std::array<fx::Triangle, 65> tooMany{};
    reject([&] { w.setCollider(tooMany); }, "limits.triangles");
    reject([&] { w.setCollider({}, {.friction = -.1f}); }, "friction");
    reject([&] { w.setCollider({}, {.restitution = 1.1f}); }, "restitution");
    std::vector<std::uint64_t> expected;
    constexpr float r = .153f;
    const auto dist = [](glm::dvec2 p, glm::dvec2 a, glm::dvec2 b) {
        const auto d = b - a;
        const double t = std::clamp(glm::dot(p - a, d) / glm::dot(d, d), 0., 1.);
        return glm::length(p - a - d * t);
    };
    for (int i = 0; i < side * side; ++i) {
        const auto x = .07f * (i % side) - .312f, z = .07f * (i / side) - .233f;
        const glm::dvec2 pt{x, z};
        const bool inside = x >= 0 && z >= 0 && x + z <= 2;
        if (inside ||
            std::min({dist(pt, {0, 0}, {0, 2}), dist(pt, {0, 2}, {2, 0}), dist(pt, {2, 0}, {0, 0})}) < r)
            expected.push_back(i + 1);
        w.emit({.velocityMin = {0, -960, 0}, .velocityMax = {0, -960, 0}, .radius = r},
               {.position = {x, 8, z}});
    }
    w.step();
    check(w.events().size() == expected.size(), "Sweep disagrees with planar distances");
    for (std::size_t i = 0; i < expected.size(); ++i)
        check(w.events()[i].id == expected[i] && w.events()[i].triangle == 0,
              "Triangle tie or reference mismatch");
    w.setCollider({});
    w.step();
    check(w.events().empty(), "Cleared mesh still active");
}

void repeatedContacts() {
    fx::World w({.particles = 1, .events = 2, .triangles = 2});
    const std::array walls{fx::Triangle{{-1, 0, -1}, {1, 0, -1}, {0, 0, 1}},
                           fx::Triangle{{-1, 1, -1}, {1, 1, -1}, {0, 1, 1}}};
    w.setCollider(walls, {.restitution = 1});
    w.emit({.velocityMin = {0, 600, 0}, .velocityMax = {0, 600, 0}, .radius = .1f},
           {.position = {0, .5f, 0}});
    w.step();
    check(w.stats().contactClamps == 1 && w.stats().impacts == 4 && w.stats().droppedEvents == 2 &&
              w.events().size() == 2,
          "Unbounded contacts or event queue");
    check(w.events()[0].triangle == 1 && w.events()[0].normal.y == -1 && w.events()[1].triangle == 0 &&
              w.events()[1].normal.y == 1,
          "Back face or hit order");
    const auto& p = w.particles()[0];
    check(p.position.y >= .1f && p.position.y <= .9f && p.velocity == glm::vec3(0),
          "Unresolved travel tunneled");
    w.step();
    check(w.events().empty() && w.stats().contactClamps == 1, "Spurious resting contact");

    fx::World hidden({.particles = 1, .triangles = 2});
    hidden.setCollider(walls);
    hidden.emit({.velocityMin = {0, -6, 0}, .velocityMax = {0, -6, 0}, .radius = .1f},
                {.position = {0, .05f, 0}});
    hidden.step();
    check(hidden.particles()[0].position.y >= .1f && hidden.stats().impacts == 1 && hidden.events().empty() &&
              !hidden.stats().droppedEvents,
          "Initial overlap with event output off");

    fx::World parallel({.particles = 1, .triangles = 2});
    parallel.setCollider(walls);
    parallel.emit({.velocityMin = {0, 0, 120}, .velocityMax = {0, 0, 120}, .radius = .1f},
                  {.position = {0, .05f, -2}});
    parallel.step();
    check(parallel.stats().impacts == 1 && parallel.particles()[0].velocity.y > 0,
          "Parallel motion into the finite edge");
}

void lifetimeKeys() {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    std::array keys{fx::LifetimeKey{.25f, 2, {2, 0, 0, 0}}, fx::LifetimeKey{.75f, 0, {0, 1, 0, 1}}};
    fx::LifetimeCurve curve;
    curve.set(keys);
    const auto mid = curve.sample(.5f, .5f);
    check(mid.radius == .5f && mid.color == glm::vec4(1, .5f, 0, .5f), "Interpolate keys");
    check(curve.sample(0).radius == 2 && curve.sample(1).radius == 0, "Hold outside end keys");
    std::array<fx::LifetimeKey, 17> tooMany{};
    reject([&] { curve.set(tooMany); }, "16 keys");
    reject([&] { (void)curve.sample(nan); }, "age fraction");
    fx::World w;
    const auto h = w.play({.particlesPerSecond = 0}, {.source = sources});
    w.setCurve(h, keys);
    w.burst(h, 1);
    const auto& p = w.particles().front();
    auto invalid = keys;
    invalid[1].time = invalid[0].time;
    reject([&] { w.setCurve(h, invalid); }, "time");
    invalid[1].time = nan;
    reject([&] { w.setCurve(h, invalid); }, "time");
    invalid = keys;
    invalid[1].scale = -1;
    reject([&] { w.setCurve(h, invalid); }, "scale");
    invalid = keys;
    invalid[1].color.a = nan;
    reject([&] { w.setCurve(h, invalid); }, "color");
    check(w.appearance(p).radius == 1.f, "Rejected edit changed appearance");
    for (unsigned i = 0; i < 30; ++i)
        w.step();
    check(w.appearance(p).color == mid.color, "Wrong normalized age");
    keys[0].scale = 4.f;
    w.setCurve(h, std::span(keys).first(1));
    check(w.appearance(p).radius == 2.f && p.radius == .5f, "Live edit changed physical radius");
    w.setCurve(h, {});
    check(w.appearance(p).radius == .5f && w.appearance(p).color == glm::vec4(1), "Clear keys");
    w.stop(h, fx::Stop::Kill);
    reject([&] { w.setCurve(h, keys); }, "stale");
}

void eventChains() {
    constexpr fx::Limits limits{.particles = 16, .emitters = 1, .events = 8, .triangles = 1};
    const std::array faces{fx::Triangle{{-1, 0, -1}, {1, 0, -1}, {0, 0, 1}}};
    const std::array src{fx::Source::point({0, 1, 0})};
    const fx::Emitter root{
        .particle = {.velocityMin = {0, -120, 0}, .velocityMax = {0, -120, 0}, .radius = .1f},
        .particlesPerSecond = 0};
    const std::array rules{
        fx::Child{.trigger = fx::Trigger::impact,
                  .particle = {.velocityMin = {-1, 2, -1},
                               .velocityMax = {1, 3, 1},
                               .minLifetime = .01f,
                               .maxLifetime = .01f,
                               .radius = .02f},
                  .count = 2,
                  .seed = 33},
        fx::Child{.trigger = fx::Trigger::death,
                  .particle = {.velocityMin = {-1, 2, -1}, .velocityMax = {1, 3, 1}, .radius = .01f},
                  .count = 1,
                  .seed = 99}};
    const auto setup = [&](fx::World& w) {
        const auto h = w.play(root, {.source = src, .seed = 42});
        w.setCollider(faces, {.restitution = .5f});
        w.setChain(h, rules);
        check(w.burst(h, 1) == 1, "Owned burst");
        return h;
    };
    fx::World w(limits);
    const auto bytes = w.stats().reservedBytes;
    const auto h = setup(w);
    auto invalid = rules;
    invalid[1].particle.radius = 0;
    reject([&] { w.setChain(h, invalid); }, "radius");
    invalid[1].trigger = static_cast<fx::Trigger>(42);
    reject([&] { w.setChain(h, invalid); }, "trigger");
    invalid[1].trigger = fx::Trigger::death;
    invalid[1].count = UINT32_MAX;
    reject([&] { w.setChain(h, invalid); }, "count");
    invalid = rules;
    invalid[0].minImpactSpeed = -1;
    reject([&] { w.setChain(h, invalid); }, "minImpactSpeed");
    std::array<fx::Child, fx::maxChildDepth + 1> deep{};
    reject([&] { w.setChain(h, deep); }, "depth");
    w.step();
    check(w.stats().live == 3 && w.events().size() == 1 && w.events()[0].trigger == fx::Trigger::impact &&
              w.events()[0].owner == h && w.events()[0].depth == 0 && w.events()[0].velocity.y == -120,
          "Missing root impact");
    const auto first = w.particles()[1];
    check(first.depth == 1 && first.owner == h && first.age == 0 &&
              std::abs(first.position.y - .02f) < 1e-6f && first.velocity != w.particles()[2].velocity,
          "Child placement, seed or same-tick recursion");
    w.step();
    check(w.events().size() == 2 && w.events()[0].trigger == fx::Trigger::death &&
              w.events()[0].id == first.id && w.events()[0].depth == 1 &&
              w.events()[0].position == first.position && w.events()[0].triangle == UINT32_MAX,
          "Death snapshot");
    check(w.stats().live == 3 && w.stats().deaths == 2 && w.particles()[1].depth == 2 &&
              w.particles()[1].velocity != w.particles()[2].velocity && w.stats().reservedBytes == bytes &&
              bytes >= fx::World::requiredBytes(limits),
          "Grandchildren");
    fx::World replay(limits);
    setup(replay);
    replay.replayTo(2, std::array<Cue, 0>{}, [](auto&, auto&) {});
    check(std::ranges::equal(w.events(), replay.events()) &&
              std::ranges::equal(w.particles(), replay.particles()),
          "Chain replay");
    w.restart(h);
    w.burst(h, 1);
    w.step();
    check(w.particles()[1].velocity == first.velocity && w.particles()[1].id != first.id,
          "Restart changed child seed or reused IDs");
    w.pause(h, true);
    w.step();
    check(w.events().empty() && w.particles()[1].age == 0, "Paused child");
    w.pause(h, false);
    w.setChain(h, {});
    w.step();
    check(w.events().size() == 2 && w.stats().live == 1,
          "Rule replacement lost events or spawned old children");
    w.restart(h);
    auto filtered = rules;
    filtered[0].minImpactSpeed = 121;
    w.setChain(h, filtered);
    w.burst(h, 1);
    w.step();
    check(w.events().size() == 1 && w.stats().live == 1, "Slow contact spawned children or lost its event");
    w.restart(h);
    w.setChain(h, rules);
    w.burst(h, 1);
    w.setEnabled(h, false);
    w.step();
    check(w.events().size() == 1 && w.stats().live == 1, "Disabled emitter spawned children");
    reject([&] { w.burst(h, 1); }, "enabled");
    w.stop(h, fx::Stop::Kill);
    check(w.particles().empty(), "Owned particles survived a kill");
    reject([&] { w.setChain(h, {}); }, "stale");
    reject([&] { w.burst(h, 0); }, "stale");
    const auto fresh = w.play(root, {.source = src});
    w.burst(fresh, 1);
    w.step();
    check(w.stats().live == 1 && w.events().size() == 1, "Recycled handle inherited a chain");
}

void chainPressure() {
    reject([] { (void)fx::World::requiredBytes({.events = UINT32_MAX}); }, "limits.events");
    reject([] { (void)fx::World::requiredBytes({.triangles = UINT32_MAX}); }, "limits.triangles");
    fx::World disabled;
    const auto off = disabled.play({}, {.source = sources});
    const fx::ParticleSpec brief{.minLifetime = .01f, .maxLifetime = .01f};
    std::array<fx::Child, fx::maxChildDepth> chain{};
    for (auto& child : chain)
        child = {.trigger = fx::Trigger::death, .particle = brief, .count = 4};
    reject([&] { disabled.setChain(off, chain); }, "limits.events");
    fx::World w({.particles = 2, .emitters = 1, .events = 1});
    const auto h = w.play({.particle = brief, .particlesPerSecond = 0}, {.source = sources});
    const auto bytes = w.stats().reservedBytes;
    w.setChain(h, chain);
    w.burst(h, 2);
    for (unsigned i = 1; i <= chain.size(); ++i) {
        w.step();
        check(w.stats().live == 2 && w.particles()[0].depth == i && w.events().size() == 1 &&
                  w.events()[0].depth == i - 1 && w.stats().dropped == 2 * i &&
                  w.stats().droppedEvents == i && w.stats().reservedBytes == bytes,
              "Chain overflow was not bounded");
    }
    w.step();
    check(w.stats().live == 0 && w.stats().deaths == 18, "Chain failed to terminate");
    w.burst(h, 1);
    w.stop(h, fx::Stop::Drain);
    w.step();
    check(!w.alive(h) && w.events().size() == 1 && w.events()[0].owner == h && w.particles().empty(),
          "Draining spawned a child or hid the death");
    w.emit(brief, {.position = {0, 0, 0}});
    w.step();
    check(w.events().size() == 1 && w.events()[0].owner == fx::Handle{} && w.particles().empty(),
          "Unowned death");
}

void movingContacts() {
    fx::World w({.particles = 4, .events = 8, .triangles = 1});
    const std::array from{fx::Triangle{{-2, -1, -2}, {2, -1, -2}, {0, -1, 2}}};
    const std::array to{fx::Triangle{{-2, 1, -2}, {2, 1, -2}, {0, 1, 2}}};
    w.setMovingCollider(from, to, {.restitution = .5f, .friction = .5f});
    w.emit({.velocityMin = {2, 0, 0}, .velocityMax = {2, 0, 0}, .radius = .1f}, fx::Burst{});
    w.step();
    check(w.events().size() == 1 && w.events()[0].surfaceVelocity.y == 120.f &&
              std::abs(w.events()[0].tickFraction - .45f) < 1e-5f,
          "Translation missed or wrong contact time");
    check(w.particles()[0].velocity == glm::vec3(1, 180, 0) &&
              std::abs(w.particles()[0].position.y - 1.65f) < 1e-5f,
          "Moving surface impulse or remaining travel");
    w.step();
    check(w.events().empty(), "Stale trajectory replayed");

    fx::World deform({.particles = 1, .events = 8, .triangles = 1});
    const std::array bend{fx::Triangle{{-2, 1, -2}, {2, 1, -2}, {0, 3, 2}}};
    deform.setMovingCollider(from, bend, {.restitution = 1});
    deform.emit({.radius = .01f}, fx::Burst{});
    deform.step();
    check(!deform.events().empty() && deform.events()[0].surfaceVelocity.y > 170 &&
              deform.events()[0].surfaceVelocity.y < 190 && deform.events()[0].tickFraction < .334f &&
              deform.particles()[0].velocity.y > 300 && deform.particles()[0].velocity.z < 0,
          "Moving face missed barycentric velocity");
}

void movingFeatures() {
    // Translation would miss these if the collider used only the last pose.
    // The third vertex also moves sideways to force a deforming triangle.
    const std::array from{fx::Triangle{{0, -5, 0}, {2, -5, 0}, {0, -5, 2}}};
    const std::array to{fx::Triangle{{0, 5, 0}, {2, 5, 0}, {.4f, 5, 2}}};
    const auto run = [&](fx::World& w) {
        auto prev = from, next = to;
        w.setMovingCollider(prev, next, {.restitution = .5f});
        prev[0].a = prev[0].b;
        next[0].a.x = std::numeric_limits<float>::quiet_NaN();
        reject([&] { w.setMovingCollider(prev, to); }, "degenerate");
        reject([&] { w.setMovingCollider(from, next); }, "components");
        reject([&] { w.setMovingCollider(from, {}); }, "matching");
        reject([&] { w.setMovingCollider(from, to, {.friction = 2}); }, "friction");
        w.emit({.radius = .125f}, {.position = {1, 0, -.075f}});
        w.emit({.radius = .125f}, {.position = {-.06f, 0, -.08f}});
        w.emit({.radius = .125f}, {.position = {1, 0, -.126f}});
        w.pause(true);
        w.advance();
        check(!w.tick() && w.events().empty(), "Pause consumed the submitted interval");
        w.step();
        check(w.events().size() == 2, "Expected one moving edge and one corner hit");
        const auto& edge = w.events()[0];
        const auto& vertex = w.events()[1];
        check(std::abs(edge.tickFraction - .49f) < 1e-5f && edge.position.x == 1 && edge.position.z == 0 &&
                  edge.normal.z < -.5f && edge.surfaceVelocity.y == 600,
              "Deforming edge");
        check(std::abs(vertex.tickFraction - .4925f) < 1e-5f && vertex.position.x == 0 &&
                  vertex.position.z == 0 && vertex.normal.x < -.4f,
              "Deforming corner");
        check(w.particles()[2].velocity == glm::vec3(0), "Deforming narrow miss");
    };
    constexpr fx::Limits limits{.particles = 3, .events = 8, .triangles = 1};
    fx::World a(limits), b(limits);
    run(a);
    run(b);
    check(std::ranges::equal(a.events(), b.events()) && std::ranges::equal(a.particles(), b.particles()),
          "Moving sweep replay");
    fx::World empty;
    reject([&] { empty.setMovingCollider(from, to); }, "limits.triangles");
    empty.setMovingCollider({}, {});

    // Clearing or cutting motion must never replay it. Skipping a pose holds
    // the endpoint in place for subsequent ticks.
    fx::World cut(limits);
    cut.setMovingCollider(from, to);
    cut.setCollider(to);
    cut.emit({.velocityMin = {0, 180, 0}, .velocityMax = {0, 180, 0}, .radius = .25f}, fx::Burst{});
    cut.step();
    check(cut.events().empty(), "Cut swept a teleport");
    cut.setMovingCollider(to, to);
    cut.step();
    check(cut.events().size() == 1 && cut.events()[0].surfaceVelocity == glm::vec3(0), "Stationary end pose");
    cut.setMovingCollider(to, from);
    cut.setCollider({});
    cut.step();
    check(cut.events().empty(), "Cleared motion still active");
    fx::World hold(limits);
    hold.setMovingCollider(from, to);
    hold.step();
    hold.emit({.velocityMin = {0, 600, 0}, .velocityMax = {0, 600, 0}, .radius = .25f}, fx::Burst{});
    hold.step();
    check(hold.events().size() == 1 && hold.events()[0].surfaceVelocity.y == 0 &&
              hold.events()[0].position.y == 5,
          "Held pose replayed movement");
}

void relativeBounces() {
    // In the moving frame this is a stationary one-metre corridor.
    const std::array before{fx::Triangle{{-1, 0, -1}, {1, 0, -1}, {0, 0, 1}},
                            fx::Triangle{{-1, 1, -1}, {1, 1, -1}, {0, 1, 1}}};
    auto next = before;
    for (auto& t : next) {
        t.a.y += 1;
        t.b.y += 1;
        t.c.y += 1;
    }
    fx::World w({.particles = 1, .events = 4, .triangles = 2});
    w.setMovingCollider(before, next, {.restitution = 1});
    w.emit({.velocityMin = {0, 156, 0}, .velocityMax = {0, 156, 0}, .radius = .1f},
           {.position = {0, .5f, 0}});
    w.step();
    check(w.events().size() == 2 && std::abs(w.events()[0].tickFraction - .25f) < 1e-5f &&
              std::abs(w.events()[1].tickFraction - .75f) < 1e-5f &&
              std::abs(w.events()[1].position.y - .75f) < 1e-5f &&
              std::abs(w.particles()[0].position.y - 1.5f) < 1e-5f && w.particles()[0].velocity.y == 156,
          "Second moving hit used the wrong local time");
}

void movingReference() {
    // The projected centre stays strictly inside this stretching triangle.
    // The surface normal stays vertical, so the first impact time follows
    // directly from the signed height, independently of the polynomial solver.
    fx::World w({.particles = 256, .emitters = 0, .events = 256, .triangles = 1});
    const std::array a{fx::Triangle{{-4, -6, -3}, {4, -6, -3}, {0, -6, 4}}};
    const std::array b{fx::Triangle{{-2, 7, -4}, {5, 7, -2}, {-.5f, 7, 5}}};
    w.setMovingCollider(a, b, {.restitution = .75f});
    std::array<double, 256> expected{};
    for (unsigned i = 0; i < 256; ++i) {
        const float y = (float(i) - 128.f) / 128.f;
        const float r = i % 4 == 0 ? 1e-6f : .0001f + float(i % 8) * .005f;
        w.emit({.radius = r}, {.position = {.5f, y, -.4f}});
        expected[i] = (double(y) + 6. - r) / 13.;
    }
    w.step();
    check(w.events().size() == 256, "Fast moving reference count");
    for (unsigned i = 0; i < 256; ++i)
        check(std::abs(w.events()[i].tickFraction - expected[i]) < 1e-6 &&
                  std::abs(w.events()[i].normal.y - 1) < 1e-6 &&
                  std::abs(w.events()[i].surfaceVelocity.y - 780) < 1e-4,
              "Fast moving reference time");
}

void movingNarrowEdge() {
    // At 13 m/tick a sub-micrometre radial offset disappears if the
    // discriminant is formed by subtracting the squared travel twice.
    const std::array from{fx::Triangle{{0, -6, 0}, {2, -6, 0}, {0, -6, 2}}};
    const std::array to{fx::Triangle{{0, 7, 0}, {2, 7, 0}, {0, 7, 2}}};
    fx::World w({.particles = 16, .events = 16, .triangles = 1});
    w.setMovingCollider(from, to, {.restitution = .5f});
    for (unsigned i = 0; i < 16; ++i)
        w.emit({.radius = 1e-7f}, {.position = {.5f, float(i) / 32, -.75e-7f}});
    w.step();
    check(w.events().size() == 16, "Thin translated edge missed a hit");
    for (const auto& hit : w.events())
        check(std::abs(hit.normal.z + .75f) < 1e-5f && hit.normal.y > 0, "Translated edge contact normal");
}

void shearingSweep() {
    // Construct known face contacts across a changing 3D normal. Both edges
    // turn and change length. Approach along the intended contact normal.
    const std::array from{fx::Triangle{{-2, -1, -2}, {2, -1, -2}, {0, -1, 2}}};
    const std::array to{fx::Triangle{{-1, 0, -1.5f}, {2.5f, 1, -1}, {.2f, .25f, 3}}};
    const auto a = from[0], b = to[0];
    const auto delta = (b.a - a.a) * .25f + (b.b - a.b) * .375f + (b.c - a.c) * .375f;
    fx::World world({.particles = 128, .events = 128, .triangles = 1});
    world.setMovingCollider(from, to, {.restitution = 1});
    constexpr float radius = .001f;
    for (unsigned i = 1; i <= 128; ++i) {
        const float u = float(i) / 129.f;
        const auto v0 = glm::mix(a.a, b.a, u), v1 = glm::mix(a.b, b.b, u), v2 = glm::mix(a.c, b.c, u);
        const auto point = v0 * .25f + v1 * .375f + v2 * .375f;
        const auto normal = glm::normalize(glm::cross(v2 - v0, v1 - v0));
        const auto direction = delta - 5.f * normal;
        const auto speed = direction * float(fx::ticksPerSecond);
        world.emit({.velocityMin = speed, .velocityMax = speed, .radius = radius},
                   {.position = point + normal * radius - u * direction});
    }
    world.step();
    check(world.events().size() == 128, "Turning face missed a hit");
    for (const auto& hit : world.events()) {
        check(std::abs(hit.tickFraction - float(hit.id) / 129.f) < 1e-6f &&
                  glm::length(hit.surfaceVelocity - delta * float(fx::ticksPerSecond)) < 1e-4f,
              "Turning face time or surface velocity");
    }
}

void movingChildThreshold() {
    // Both parent particles are stationary. Only the surface supplies the
    // normal motion. Changing the event capacity must not affect response.
    const std::array from{fx::Triangle{{-2, -1, -2}, {2, -1, -2}, {0, -1, 2}}};
    const std::array to{fx::Triangle{{-2, 1, -2}, {2, 1, -2}, {0, 1, 2}}};
    fx::World active({.particles = 4, .emitters = 2, .events = 2, .triangles = 1});
    fx::World disabled({.particles = 1, .events = 0, .triangles = 1});
    for (float limit : {119.f, 121.f}) {
        const std::array points{fx::Source::point({0, 0, 0})};
        const auto h =
            active.play({.particle = {.radius = .1f}, .particlesPerSecond = 0}, {.source = points});
        const std::array chain{fx::Child{.trigger = fx::Trigger::impact, .minImpactSpeed = limit}};
        active.setChain(h, chain);
        active.burst(h, 1);
    }
    disabled.emit({.radius = .1f}, fx::Burst{});
    for (auto* world : {&active, &disabled}) {
        world->setMovingCollider(from, to);
        const auto bytes = world->stats().reservedBytes;
        world->step();
        check(world->stats().reservedBytes == bytes, "Motion changed the storage budget");
    }
    check(active.events().size() == 2 && active.stats().live == 3 && active.particles().back().depth == 1 &&
              active.particles().back().owner == active.particles()[0].owner,
          "Relative speed ignored for child");
    check(std::abs(active.particles().back().position.y - 1.5f) < 1e-5f,
          "Child born behind a moving surface");
    check(disabled.events().empty() && disabled.stats().impacts == 1 &&
              active.particles()[0].position == disabled.particles()[0].position &&
              active.particles()[0].velocity == disabled.particles()[0].velocity,
          "Event-free motion mismatch");
}

fx::Triangle floorAt(float height) {
    return {{-2, height, -2}, {2, height, -2}, {0, height, 2}};
}

void sampledContacts() {
    const std::array from{floorAt(-1)}, middle{floorAt(1)};
    constexpr fx::Limits limits{.particles = 2, .events = 4, .triangles = 1, .motionSegments = 2};
    fx::World direct({.particles = 2, .events = 4, .triangles = 1});
    const auto extra = sizeof(fx::Triangle) + 4 * sizeof(glm::vec3);
    check(fx::World::requiredBytes(limits) == fx::World::requiredBytes(direct.stats().limits) + extra,
          "Unexpected midpoint storage");
    reject([&] { direct.setSampledCollider(from, middle, from); }, "limits.motionSegments");
    direct.setCollider({});
    direct.setMovingCollider(from, from);
    direct.emit({.radius = .125f}, fx::Burst{});
    direct.step();
    check(direct.events().empty(), "Endpoint chord acquired midpoint motion");

    const auto drop = [&](fx::World& w) {
        auto mid = middle;
        const auto bytes = w.stats().reservedBytes;
        w.setSampledCollider(from, mid, from, {.restitution = .5f});
        mid[0].a = mid[0].b;
        reject([&] { w.setSampledCollider(from, mid, from); }, "degenerate");
        mid[0].b.z = std::numeric_limits<float>::infinity();
        reject([&] { w.setSampledCollider(from, mid, from); }, "components");
        reject([&] { w.setSampledCollider(from, {}, from); }, "matching");
        reject([&] { w.setSampledCollider({}, middle, from); }, "matching");
        reject([&] { w.setSampledCollider(from, middle, from, {.restitution = -1}); }, "restitution");
        const std::array many{from[0], from[0]};
        reject([&] { w.setSampledCollider(many, many, many); }, "limits.triangles");
        w.emit({.radius = .125f}, fx::Burst{});
        w.pause(true);
        w.advance();
        check(!w.tick(), "Pause consumed a midpoint pose");
        w.step();
        check(w.stats().impacts == 1 && w.stats().reservedBytes == bytes &&
                  w.particles()[0].velocity.y == 360.f && w.particles()[0].age == 1.f / fx::ticksPerSecond,
              "Sampled collision changed integration or allocation");
    };
    fx::World a(limits), replay(limits);
    fx::World off({.particles = 2, .events = 0, .triangles = 1, .motionSegments = 2});
    for (auto* w : {&a, &replay, &off})
        drop(*w);
    check(a.events().size() == 1 && a.events()[0].surfaceVelocity.y == 240 &&
              a.events()[0].tickFraction == .21875f && std::ranges::equal(a.events(), replay.events()) &&
              std::ranges::equal(a.particles(), replay.particles()) && off.events().empty() &&
              std::ranges::equal(a.particles(), off.particles()),
          "Midpoint tick time, speed, replay or event-free response");
    for (unsigned action = 0; action < 4; ++action) {
        fx::World w(limits);
        w.setSampledCollider(from, middle, from);
        if (action == 0)
            w.step();
        if (action == 1)
            w.setCollider(from);
        if (action == 2)
            w.setMovingCollider(from, from);
        if (action == 3)
            w.setSampledCollider({}, {}, {});
        w.emit({.velocityMin = {0, -120, 0}, .velocityMax = {0, -120, 0}, .radius = .125f}, fx::Burst{});
        w.step();
        check(action == 3 ? w.events().empty()
                          : w.events().size() == 1 && w.events()[0].surfaceVelocity.y == 0 &&
                                w.events()[0].position.y == -1.f,
              "Replaced or consumed midpoint motion survived");
    }

    // Both endpoints are at rest and clear. The surface just reaches the sphere
    // at the seam, then turns back. Resolve the incoming velocity exactly once.
    fx::World seam(limits);
    const std::array touch{floorAt(-.125f)};
    seam.setSampledCollider(from, touch, from);
    seam.emit({.radius = .125f}, fx::Burst{});
    seam.step();
    check(seam.events().size() == 1 && seam.events()[0].tickFraction == .5f &&
              seam.events()[0].surfaceVelocity.y == 105,
          "Contact at the midpoint must use incoming motion");
}

void sampledCorridor() {
    const std::array start{floorAt(0), floorAt(1)}, middle{floorAt(.5f), floorAt(1.5f)},
        end{floorAt(.75f), floorAt(1.75f)};
    fx::World w({.particles = 1, .events = 8, .triangles = 2, .motionSegments = 2});
    w.setSampledCollider(start, middle, end, {.restitution = 1});
    w.emit({.velocityMin = {0, 156, 0}, .velocityMax = {0, 156, 0}, .radius = .1f},
           {.position = {0, .5f, 0}});
    w.step();
    // At halfway the particle moves down at 36 m/s. The lower plate
    // approaches at 30 m/s and the remaining relative gap is 0.4 m.
    check(w.events().size() == 2 && w.events()[0].triangle == 1 && w.events()[1].triangle == 0 &&
              w.events()[0].surfaceVelocity.y == 60.f && w.events()[1].surfaceVelocity.y == 30.f &&
              std::abs(w.events()[0].tickFraction - .25f) < 1e-5f &&
              std::abs(w.events()[1].tickFraction - (.5f + .4f * 60 / 66)) < 1e-5f &&
              std::abs(w.particles()[0].position.y - 1.f) < 1e-5f && w.particles()[0].velocity.y == 96.f,
          "Remaining travel or surface velocity across a change of segment");
}

void sampledChildren() {
    // In the first half the contact point has weights (1/4, 1/4, 1/2).
    // Only the last vertex moves sideways during the return.
    const std::array from{floorAt(-1)}, middle{floorAt(1)};
    auto to = from;
    to[0].c.x += 2.f;
    fx::World world({.particles = 4, .events = 2, .triangles = 1, .motionSegments = 2});
    const std::array points{fx::Source::point({0, 0, 0})};
    const auto h = world.play({.particle = {.radius = .125f}, .particlesPerSecond = 0}, {.source = points});
    const std::array chain{
        fx::Child{.trigger = fx::Trigger::impact, .particle = {.radius = .05f}, .minImpactSpeed = 200}};
    world.setChain(h, chain);
    world.emit({.minLifetime = .01f, .maxLifetime = .01f}, fx::Burst{});
    world.burst(h, 2);
    world.setSampledCollider(from, middle, to);
    world.step();
    check(world.events().size() == 2 && world.events()[0].trigger == fx::Trigger::death &&
              world.events()[1].position.y == -.125f && world.stats().droppedEvents == 1 &&
              world.particles().size() == 3 && world.particles()[2].depth == 1 &&
              glm::length(world.particles()[2].position - glm::vec3(1, -.95f, 0)) < 1e-5f,
          "Sampled child must follow the material point after reversal and deformation");
}

void sampledSequence() {
    reject([] { (void)fx::World::requiredBytes({.motionSegments = 0}); }, "limits.motionSegments");
    reject([] { (void)fx::World::requiredBytes({.motionSegments = 33}); }, "limits.motionSegments");
    using FaceList = std::span<const fx::Triangle>;
    constexpr fx::Limits limits{
        .particles = 32, .emitters = 0, .events = 32, .triangles = 2, .motionSegments = 32};
    fx::World w(limits);
    std::array<std::array<fx::Triangle, 2>, 33> mesh;
    std::array<FaceList, 33> poses;
    for (unsigned j = 0; j < mesh.size(); ++j) {
        // Make a duplicate face on each pose. Every impact must keep the
        // earlier input triangle, even after the median partition.
        auto t = floorAt(float(j) * .125f - 2.f);
        t.c.x += float(j) / 32.f;
        mesh[j] = {t, t};
        poses[j] = mesh[j];
    }
    const auto bytes = w.stats().reservedBytes;
    w.setSampledCollider(poses, {.restitution = 1});
    reject([&] { w.setSampledCollider(std::span(poses).first(1)); }, "limits.motionSegments");
    std::array<FaceList, 34> tooMany{};
    reject([&] { w.setSampledCollider(tooMany); }, "limits.motionSegments");
    mesh[31][1].c = mesh[31][1].a;
    reject([&] { w.setSampledCollider(poses); }, "degenerate");
    poses[31] = poses[31].first(1);
    reject([&] { w.setSampledCollider(poses); }, "matching");
    // Every segment has one known face hit. A lateral stretch changes
    // material velocity along the plane without changing the impact time.
    for (unsigned j = 0; j < 32; ++j)
        w.emit({.radius = .03125f}, {.position = {0, float(j) * .125f - 1.90625f, 0}});
    w.step();
    check(w.stats().reservedBytes == bytes && w.events().size() == 32, "Sampled storage or hit count");
    for (const auto& h : w.events())
        check(h.triangle == 0 && std::abs(h.tickFraction - (float(h.id) - .5f) / 32.f) < 1.e-6f &&
                  glm::length(h.surfaceVelocity - glm::vec3(30, 240, 0)) < 1.e-5f,
              "Per-segment material speed, absolute tick or stable tie");

    // Unevenly changing speed over three equal intervals, followed by a
    // replacement with fewer samples. Buffer space must be reusable.
    const std::array a{floorAt(-2)}, b{floorAt(-1)}, c{floorAt(-.5f)}, d{floorAt(.25f)};
    const std::array<FaceList, 4> curve{a, b, c, d};
    fx::World three(limits);
    three.setSampledCollider(curve);
    three.emit({.radius = .125f}, fx::Burst{});
    three.step();
    check(three.events().size() == 1 && std::abs(three.events()[0].tickFraction - 5.f / 6) < 1.e-6f &&
              three.events()[0].surfaceVelocity.y == 135,
          "Three segment sweep");
    three.setSampledCollider(std::span(curve).first(2));
    three.step();
    check(three.events().empty() && three.stats().reservedBytes == bytes,
          "Trajectory replacement reused old samples");
}

void stress() {
    for (const auto count : {0u, 1u, 1024u, 65536u}) {
        fx::World w({.particles = count, .emitters = 0});
        const auto bytes = w.stats().reservedBytes;
        check(w.emit({}, {.count = count}) == count, "Exact capacity");
        w.step();
        check(w.particles().size() == count && w.stats().reservedBytes == bytes, "Bounded update");
    }
}

void inspect(std::uint64_t target) {
    fx::World w;
    const auto handle = replay(w, target);
    const auto view = w.inspect(handle);
    const auto stats = w.stats();
    std::cout << std::boolalpha
              << "{\"schema\":" << fx::runtimeVersion
              << ",\"implementation\":\"cpu\",\"gpuMs\":null,\"ticksPerSecond\":" << fx::ticksPerSecond
              << ",\"tick\":" << w.tick() << ",\"seed\":" << view.seed
              << ",\"sourceCount\":" << view.source.size() << ",\"windUnit\":\"" << view.windUnit
              << "\",\"wind\":[" << view.wind.x << ',' << view.wind.y << ',' << view.wind.z << ']'
              << ",\"enabled\":" << view.enabled
              << ",\"active\":" << stats.active << ",\"events\":" << stats.events
              << ",\"capacity\":" << stats.limits.particles << ",\"live\":" << stats.live
              << ",\"emitted\":" << stats.emitted << ",\"dropped\":" << stats.dropped
              << ",\"reservedBytes\":" << stats.reservedBytes << "}\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1) {
            std::uint64_t target = 60;
            bool valid = argc <= 3 && std::string_view(argv[1]) == "--inspect";
            if (argc == 3) {
                const std::string_view arg(argv[2]);
                const auto parsed = std::from_chars(arg.data(), arg.data() + arg.size(), target);
                valid &= parsed.ec == std::errc{} && parsed.ptr == arg.data() + arg.size() && target <= 3600;
            }
            if (!valid) {
                std::cerr << "Usage: fx-runtime-tests [--inspect [0..3600]]\n";
                return 2;
            }
            inspect(target);
            return 0;
        }
        lifecycle();
        shapes();
        validation();
        batches();
        overflow();
        ballistics();
        replayChecks();
        sweptContacts();
        contactsAgainstReference();
        repeatedContacts();
        lifetimeKeys();
        eventChains();
        chainPressure();
        movingContacts();
        movingFeatures();
        relativeBounces();
        movingReference();
        shearingSweep();
        movingNarrowEdge();
        movingChildThreshold();
        sampledContacts();
        sampledCorridor();
        sampledChildren();
        sampledSequence();
        stress();
        std::cout << "FX CPU controls, bounded batches, motion and exact replay passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
