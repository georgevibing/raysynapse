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
namespace fx = engine::render::fx;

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
        stress();
        std::cout << "FX CPU controls, bounded batches, motion and exact replay passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
