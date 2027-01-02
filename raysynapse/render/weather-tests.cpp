#include "gameplay.hpp"
#include "weather.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace raysynapse::render;
namespace weather = raysynapse::render::weather;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <typename F> void reject(F attempt, const char* message) {
    try {
        attempt();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

template <typename F> void rejectLogic(F attempt, const char* message) {
    try {
        attempt();
    } catch (const std::logic_error& e) {
        if (!dynamic_cast<const std::invalid_argument*>(&e))
            return;
    }
    throw std::runtime_error(message);
}

bool same(const weather::Sprite& a, const weather::Sprite& b) {
    return a.position == b.position && a.velocity == b.velocity && a.size == b.size &&
           a.rotation == b.rotation && a.color == b.color && a.uv == b.uv && a.facing == b.facing &&
           a.heat == b.heat;
}

bool same(const std::vector<weather::Sprite>& a, const std::vector<weather::Sprite>& b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!same(a[i], b[i]))
            return false;
    return true;
}

bool sameVertices(const std::vector<Vertex>& a, const std::vector<Vertex>& b) {
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Vertex)) == 0);
}

std::vector<Vertex> range(const Scene& scene, std::uint32_t first, std::uint32_t quads) {
    return {scene.vertices.begin() + first, scene.vertices.begin() + first + std::size_t(quads) * 4};
}

// Synthetic fixtures for this test only.
weather::Field rainField() {
    weather::Field f;
    f.count = 4096;
    f.halfExtent = {5, 4, 5};
    f.velocity = {0, -8, 0};
    f.velocityJitter = {.2f, 1, .2f};
    f.wind = {1, 0, 0};
    f.minLifetime = .5f;
    f.maxLifetime = 1.5f;
    f.size = {.01f, .3f};
    f.facing = weather::Facing::streak;
    f.streakSeconds = .02f;
    f.color = {.6f, .7f, .8f, .5f};
    f.fade = {.1f, .1f, .1f};
    f.seed = 7;
    return f;
}

weather::Field snowField() {
    weather::Field f;
    f.count = 2048;
    f.halfExtent = {4, 3, 4};
    f.velocity = {0, -.8f, 0};
    f.velocityJitter = {.1f, .2f, .1f};
    f.sway = .3f;
    f.swayFrequency = .5f;
    f.minLifetime = 4;
    f.maxLifetime = 8;
    f.size = {.04f, .04f};
    f.sizeVariation = .3f;
    f.spin = 1;
    f.color = {1, 1, 1, .9f};
    f.brightnessVariation = .2f;
    f.atlas = {{0, 0}, {1, 1}, 2, 2};
    f.seed = 11;
    return f;
}

weather::Plume firePlume() {
    weather::Plume p;
    p.count = 512;
    p.origin = {2, 0, -1};
    p.radius = .2f;
    p.minSpeed = .5f;
    p.maxSpeed = 1;
    p.spread = .1f;
    p.taper = .5f;
    p.buoyancy = 2;
    p.drag = 1;
    p.wind = {.5f, 0, 0};
    p.turbulence = .1f;
    p.turbulenceFrequency = 2;
    p.minLifetime = .8f;
    p.maxLifetime = 1.2f;
    p.keys[0] = {0, {1, 1, .8f, 1}, .2f};
    p.keys[1] = {.5f, {1, .5f, .1f, .6f}, .4f};
    p.keys[2] = {1, {.3f, .05f, 0, 0}, .1f};
    p.keyCount = 3;
    p.flicker = .3f;
    p.flickerFrequency = 5;
    p.atlas = {{0, 0}, {1, 1}, 4, 4};
    p.flipbook = true;
    p.seed = 3;
    return p;
}

void addPanel(Scene& s, std::uint32_t material, glm::vec3 centre, float half) {
    const auto base = static_cast<std::uint32_t>(s.vertices.size());
    const auto first = static_cast<std::uint32_t>(s.indices.size());
    for (glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
        s.vertices.push_back(
            {centre + glm::vec3(c * half, 0), {0, 0, 1}, (c + 1.f) * .5f, {1, 0, 0, 1}, {1, 1, 1, 1}});
    for (std::uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
        s.indices.push_back(base + k);
    s.draws.push_back(
        {0, material, first, 6, centre - glm::vec3(half, half, 0), centre + glm::vec3(half, half, 0)});
}

// Draw 0 is a near wall, draw 1 a far wall. Materials 1 and 2 are blended sprites.
Scene baseScene() {
    Scene s;
    s.nodes = {{"root"}};
    s.materials = {Material{"wall"}, Material{"streaks"}, Material{"flames"}};
    s.materials[0].base = {.8f, .8f, .8f, 1};
    for (std::size_t i : {1u, 2u}) {
        s.materials[i].blend = true;
        s.materials[i].unlit = true;
    }
    addPanel(s, 0, {0, 1, -3}, 1);
    addPanel(s, 0, {0, 1, -60}, 4);
    s.updateWorld();
    return s;
}

void testFieldDeterminismAndBounds() {
    const auto f = rainField();
    const glm::vec3 anchor{1, 2, 3};
    std::vector<weather::Sprite> a, b, c;
    const auto n = weather::evaluate(f, 3.25, anchor, a);
    check(n == a.size() && n > 0 && n <= f.count, "Field count");
    weather::evaluate(f, 3.25, anchor, b);
    check(same(a, b), "Field evaluation is not deterministic");
    weather::evaluate(f, 10.0, anchor, c);
    c.clear();
    weather::evaluate(f, 3.25, anchor, c);
    check(same(a, c), "Seeking back did not reproduce the field");

    for (const auto& s : a) {
        check(glm::all(glm::lessThanEqual(glm::abs(s.position - anchor), f.halfExtent + 1e-3f)),
              "Field escaped box");
        check(s.color.a > 0 && s.color.a <= f.color.a + 1e-6f, "Field alpha out of range");
        check(s.facing == weather::Facing::streak, "Field facing");
        check(s.size.y + 1e-5f >= glm::length(s.velocity) * f.streakSeconds && s.size.y >= s.size.x,
              "Streak length ignores speed");
    }

    auto other = f;
    other.seed = 8;
    std::vector<weather::Sprite> d;
    weather::evaluate(other, 3.25, anchor, d);
    check(!same(a, d), "Seed did not change the field");

    auto half = f;
    half.density = .5f;
    half.fade = {};
    auto full = f;
    full.fade = {};
    std::vector<weather::Sprite> h, all;
    weather::evaluate(half, 1.0, anchor, h);
    weather::evaluate(full, 1.0, anchor, all);
    const double ratio = double(h.size()) / double(all.size());
    check(all.size() == full.count && ratio > .45 && ratio < .55,
          "Density does not scale the active fraction");

    auto none = f;
    none.density = 0;
    std::vector<weather::Sprite> keep(3);
    check(weather::evaluate(none, 1.0, anchor, keep) == 0 && keep.size() == 3,
          "Zero density emitted sprites");
    none = f;
    none.count = 0;
    check(weather::evaluate(none, 1.0, anchor, keep) == 0 && keep.size() == 3, "Zero count emitted sprites");

    // Appending keeps earlier content and long sessions stay bounded and finite.
    const auto before = keep.size();
    weather::evaluate(f, 1e8, anchor, keep);
    check(keep.size() > before, "Late field is empty");
    for (std::size_t i = before; i < keep.size(); ++i)
        check(glm::all(glm::lessThanEqual(glm::abs(keep[i].position - anchor), f.halfExtent + 1e-3f)),
              "Late field escaped box");
    std::vector<weather::Sprite> last;
    weather::evaluate(f, weather::maxSeconds, anchor, last);
    check(!last.empty(), "Field at the time limit is empty");
}

void testFieldWorldStableAndShelters() {
    auto f = snowField();
    std::vector<weather::Sprite> a, b;
    const glm::vec3 p{0, 0, 0}, q{.7f, -.3f, .4f};
    weather::evaluate(f, 5.0, p, a);
    weather::evaluate(f, 5.0, q, b);
    // Inside both boxes, the same particles occupy the same world positions.
    const glm::vec3 lo = glm::max(p, q) - f.halfExtent + .05f, hi = glm::min(p, q) + f.halfExtent - .05f;
    const auto inner = [&](const std::vector<weather::Sprite>& in) {
        std::vector<glm::vec3> out;
        for (const auto& s : in)
            if (glm::all(glm::greaterThan(s.position, lo)) && glm::all(glm::lessThan(s.position, hi)))
                out.push_back(s.position);
        std::ranges::sort(out, [](glm::vec3 x, glm::vec3 y) { return x.x < y.x; });
        return out;
    };
    const auto ia = inner(a), ib = inner(b);
    check(ia.size() > 100 && ia.size() == ib.size(), "Anchor motion changed interior particles");
    for (std::size_t i = 0; i < ia.size(); ++i)
        check(glm::length(ia[i] - ib[i]) < 1e-4f, "Particles swim with the anchor");

    // Atlas cells are within the sheet and vary.
    bool varied = false;
    for (const auto& s : a) {
        check(s.uv.x >= 0 && s.uv.y >= 0 && s.uv.z <= 1 && s.uv.w <= 1 && s.uv.z - s.uv.x == .5f,
              "Atlas cell");
        varied = varied || s.uv != a.front().uv;
    }
    check(varied, "Atlas cells never vary");

    const weather::Box roof{{-10, -10, -10}, {10, 10, 10}};
    std::vector<weather::Sprite> hidden;
    check(weather::evaluate(f, 5.0, p, hidden, std::span(&roof, 1)) == 0, "Shelter did not hide particles");
    const weather::Box half{{-10, -10, -10}, {0, 10, 10}};
    weather::evaluate(f, 5.0, p, hidden, std::span(&half, 1));
    check(!hidden.empty() && std::ranges::all_of(hidden, [](const auto& s) { return s.position.x > 0; }),
          "Partial shelter");
}

void testPlume() {
    const auto p = firePlume();
    std::vector<weather::Sprite> a, b;
    weather::evaluate(p, 7.5, a);
    weather::evaluate(p, 7.5, b);
    check(!a.empty() && same(a, b), "Plume evaluation is not deterministic");

    double oldHeight = 0;
    int old = 0;
    for (const auto& s : a) {
        check(s.heat > 0 && s.heat <= 1, "Plume heat range");
        check(glm::all(glm::greaterThanEqual(s.color, glm::vec4(0))) &&
                  glm::all(glm::lessThanEqual(s.color, glm::vec4(1))),
              "Plume colour range");
        check(s.position.y > p.origin.y - .3f, "Plume sank below its source");
        if (s.heat < .5f) {
            oldHeight += s.position.y - p.origin.y;
            ++old;
        }
    }
    check(old > 10 && oldHeight / old > .3, "Older plume particles did not rise");

    // A flipbook advances with age.
    auto sorted = a;
    std::ranges::sort(sorted, [](const auto& x, const auto& y) { return x.heat > y.heat; });
    int previous = -1;
    for (const auto& s : sorted) {
        const int col = int(std::lround(s.uv.x * 4)), row = int(std::lround(s.uv.y * 4));
        const int frame = row * 4 + col;
        check(frame >= previous && frame < 16, "Flipbook does not advance with age");
        previous = frame;
    }

    const auto g = weather::glow(a, p.count);
    check(g.intensity > 0 && g.intensity <= 1, "Glow intensity range");
    check(glm::length(g.position - (p.origin + glm::vec3(0, .6f, 0))) < 1.f, "Glow far from the flame");
    check(weather::glow({}, p.count).intensity == 0, "Empty glow");

    // Closed-form motion without drag.
    weather::Plume ballistic;
    ballistic.count = 1;
    ballistic.minSpeed = ballistic.maxSpeed = 2;
    ballistic.buoyancy = 1;
    ballistic.wind = {5, 0, 0}; // No effect without drag.
    ballistic.minLifetime = ballistic.maxLifetime = 3;
    ballistic.keys[0] = {0, {1, 1, 1, 1}, .1f};
    ballistic.keyCount = 1;
    for (double t : {.3, 1.7, 2.9, 123.4}) {
        std::vector<weather::Sprite> one;
        weather::evaluate(ballistic, t, one);
        check(one.size() == 1, "Ballistic particle missing");
        const float age = one[0].velocity.y - 2;
        check(age >= 0 && age < 3 && std::abs(one[0].position.x) < 1e-6f, "Ballistic age or drift");
        check(std::abs(one[0].position.y - (2 * age + .5f * age * age)) < 1e-4f, "Ballistic position");
    }

    // Closed-form drag toward the wind.
    weather::Plume drift = ballistic;
    drift.minSpeed = drift.maxSpeed = 0;
    drift.buoyancy = 0;
    drift.drag = 2;
    drift.wind = {1, 0, 0};
    for (double t : {.2, 1.1, 2.5}) {
        std::vector<weather::Sprite> one;
        weather::evaluate(drift, t, one);
        const double e = 1.0 - one[0].velocity.x;
        const double age = -std::log(e) / 2;
        check(std::abs(one[0].position.x - (age - (1 - e) / 2)) < 1e-4, "Drag position");
    }

    // Embers as streaks.
    auto embers = p;
    embers.facing = weather::Facing::streak;
    embers.streakSeconds = .05f;
    std::vector<weather::Sprite> e;
    weather::evaluate(embers, 2.0, e);
    check(!e.empty() && std::ranges::all_of(e,
                                            [](const auto& s) {
                                                return s.facing == weather::Facing::streak &&
                                                       s.size.y >= s.size.x;
                                            }),
          "Ember streaks");
}

void testInvalidInputs() {
    const glm::vec3 o{0};
    std::vector<weather::Sprite> out(2);
    const auto field = [&](auto edit) {
        auto f = rainField();
        edit(f);
        weather::evaluate(f, 1.0, o, out);
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    reject([&] { field([](auto& f) { f.count = weather::maxSlots + 1; }); }, "Field count limit");
    reject([&] { field([&](auto& f) { f.velocity.x = nan; }); }, "Field NaN velocity");
    reject([&] { field([&](auto& f) { f.wind.y = inf; }); }, "Field infinite wind");
    reject([&] { field([](auto& f) { f.density = 1.5f; }); }, "Field density");
    reject([&] { field([](auto& f) { f.halfExtent.y = 0; }); }, "Field extent");
    reject([&] { field([](auto& f) { f.minLifetime = -1; }); }, "Field lifetime");
    reject([&] { field([](auto& f) { f.minLifetime = 3; }); }, "Field lifetime order");
    reject([&] { field([](auto& f) { f.size.x = 0; }); }, "Field size");
    reject([&] { field([](auto& f) { f.sizeVariation = 1; }); }, "Field size variation");
    reject([&] { field([](auto& f) { f.color.r = 1.1f; }); }, "Field colour");
    reject([&] { field([](auto& f) { f.fade = {.6f, .6f, 0}; }); }, "Field fade");
    reject([&] { field([](auto& f) { f.atlas.columns = 0; }); }, "Field atlas");
    reject([&] { field([](auto& f) { f.facing = static_cast<weather::Facing>(7); }); }, "Field facing");
    reject([&] { weather::evaluate(rainField(), -1.0, o, out); }, "Negative time");
    reject([&] { weather::evaluate(rainField(), double(nan), o, out); }, "NaN time");
    reject([&] { weather::evaluate(rainField(), 2e9, o, out); }, "Time limit");
    reject([&] { weather::evaluate(rainField(), 1.0, {nan, 0, 0}, out); }, "NaN anchor");
    reject([&] { weather::evaluate(rainField(), 1.0, {2e6f, 0, 0}, out); }, "Anchor limit");
    const weather::Box flipped{{1, 1, 1}, {0, 0, 0}};
    reject([&] { weather::evaluate(rainField(), 1.0, o, out, std::span(&flipped, 1)); }, "Flipped shelter");
    std::vector<weather::Box> many(weather::maxShelters + 1);
    reject([&] { weather::evaluate(rainField(), 1.0, o, out, many); }, "Shelter count");
    check(out.size() == 2, "Rejected field changed the output");

    const auto plume = [&](auto edit) {
        auto p = firePlume();
        edit(p);
        weather::evaluate(p, 1.0, out);
    };
    reject([&] { plume([](auto& p) { p.keyCount = 0; }); }, "Plume without keys");
    reject([&] { plume([](auto& p) { p.keyCount = 9; }); }, "Plume key limit");
    reject([&] { plume([](auto& p) { p.keys[1].at = 0; }); }, "Plume key order");
    reject([&] { plume([](auto& p) { p.keys[0].color.a = 2; }); }, "Plume key colour");
    reject([&] { plume([](auto& p) { p.axis = {0, 0, 0}; }); }, "Plume axis");
    reject([&] { plume([](auto& p) { p.axis = {0, 2, 0}; }); }, "Plume axis length");
    reject([&] { plume([](auto& p) { p.maxSpeed = 0; }); }, "Plume speed order");
    reject([&] { plume([](auto& p) { p.drag = -1; }); }, "Plume drag");
    reject([&] { plume([&](auto& p) { p.origin.z = nan; }); }, "Plume origin");
    reject([&] { plume([](auto& p) { p.flicker = 2; }); }, "Plume flicker");
    check(out.size() == 2, "Rejected plume changed the output");
    // An empty plume needs no keys.
    weather::Plume idle;
    check(weather::evaluate(idle, 1.0, out) == 0, "Idle plume");

    reject([] { (void)weather::glow({}, weather::maxSlots + 1); }, "Glow slots");
    weather::Sprite bad;
    bad.position.x = nan;
    reject([&] { (void)weather::glow(std::span(&bad, 1), 1); }, "Glow sprite");
}

void testFog() {
    weather::Fog uniform;
    uniform.density = .1f;
    const glm::vec3 eye{0, 2, 0};
    check(std::abs(weather::transmittance(uniform, eye, eye + glm::vec3(0, 0, -10)) - std::exp(-1.f)) < 1e-6f,
          "Uniform fog");
    check(weather::transmittance(uniform, eye, eye) == 1, "Zero distance fog");
    uniform.start = 4;
    check(weather::transmittance(uniform, eye, eye + glm::vec3(3, 0, 0)) == 1, "Fog before start");
    check(std::abs(weather::transmittance(uniform, eye, eye + glm::vec3(0, 0, 14)) - std::exp(-1.f)) < 1e-6f,
          "Fog start offset");

    weather::Fog height;
    height.density = .2f;
    height.heightFalloff = .3f;
    height.referenceHeight = 1;
    height.maxOpacity = 1;
    for (glm::vec3 point : {glm::vec3(30, -4, 20), glm::vec3(-5, 12, 3), glm::vec3(10, 2, -10)}) {
        const int steps = 200000;
        const glm::dvec3 a(eye), d = glm::dvec3(point) - a;
        double depth = 0;
        for (int i = 0; i < steps; ++i) {
            const double y = a.y + d.y * (i + .5) / steps;
            depth += height.density * std::exp(-height.heightFalloff * (y - height.referenceHeight));
        }
        depth *= glm::length(d) / steps;
        const float expected = float(std::exp(-depth));
        const float t = weather::transmittance(height, eye, point);
        check(std::abs(t - expected) < 1e-5f + 1e-4f * expected, "Height fog integral");
    }

    float previous = 1;
    for (float z : {5.f, 10.f, 20.f, 40.f, 80.f}) {
        const float t = weather::transmittance(height, eye, {0, 1, -z});
        check(t <= previous, "Fog does not decrease with distance");
        previous = t;
    }

    auto capped = height;
    capped.maxOpacity = .6f;
    check(weather::transmittance(capped, eye, {0, -50, -1000}) >= .4f - 1e-6f, "Opacity cap");

    // Extremes stay finite and bounded.
    weather::Fog extreme;
    extreme.density = 10;
    extreme.heightFalloff = 10;
    extreme.referenceHeight = 1e6f;
    extreme.maxOpacity = .9f;
    for (auto [e, p] : {std::pair{glm::vec3(0, -1e6f, 0), glm::vec3(1e5f, -1e6f, 0)},
                        std::pair{glm::vec3(0, 1e6f, 0), glm::vec3(0, -1e6f, 1)},
                        std::pair{glm::vec3(0, -1e6f, 0), glm::vec3(0, 1e6f, 1)}}) {
        const float t = weather::transmittance(extreme, e, p);
        check(std::isfinite(t) && t >= .1f - 1e-6f && t <= 1, "Extreme fog");
    }

    weather::Fog off;
    check(weather::transmittance(off, eye, {0, 0, -1e5f}) == 1, "Disabled fog");
    height.color = {.5f, .6f, .7f};
    const glm::vec3 r{2, 1, .5f}, point{0, 1, -25};
    const float t = weather::transmittance(height, eye, point);
    check(glm::length(weather::apply(height, eye, point, r) - (r * t + height.color * (1 - t))) < 1e-6f,
          "Fog apply");

    const auto bad = [&](auto edit) {
        weather::Fog f;
        edit(f);
        (void)weather::transmittance(f, eye, point);
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    reject([&] { bad([](auto& f) { f.density = -1; }); }, "Fog density sign");
    reject([&] { bad([](auto& f) { f.density = 11; }); }, "Fog density limit");
    reject([&] { bad([&](auto& f) { f.density = nan; }); }, "Fog NaN density");
    reject([&] { bad([](auto& f) { f.heightFalloff = 11; }); }, "Fog falloff");
    reject([&] { bad([](auto& f) { f.maxOpacity = 1.5f; }); }, "Fog opacity");
    reject([&] { bad([](auto& f) { f.start = -1; }); }, "Fog start");
    reject([&] { bad([](auto& f) { f.color = {-1, 0, 0}; }); }, "Fog colour");
    reject([&] { (void)weather::transmittance(height, {nan, 0, 0}, point); }, "Fog NaN eye");
}

void testFogPassReference() {
    auto scene = baseScene();
    Renderer<> renderer(scene);
    const ViewInput input{.camera = {{.5f, 1.5f, 2},
                                     glm::normalize(glm::vec3(0, -.05f, -1)),
                                     glm::radians(60.f),
                                     16.f / 9,
                                     .1f,
                                     500.f},
                          .width = 1280,
                          .height = 720};
    const auto& frame = renderer.prepare(input);
    weather::Fog fog;
    fog.color = {.4f, .45f, .5f};
    fog.density = .05f;
    fog.heightFalloff = .2f;
    fog.start = 1;
    const auto c = weather::constants(&fog, frame.view);
    for (glm::vec3 p : {glm::vec3(.5f, 1.2f, -20), glm::vec3(-3, .2f, -8), glm::vec3(4, 3, -70)}) {
        const glm::vec4 clip = frame.view.viewProjection * glm::vec4(p, 1);
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        const glm::vec2 uv{ndc.x * .5f + .5f, .5f - ndc.y * .5f};
        const glm::vec3 r{1, .5f, .25f};
        const auto pass = weather::resolve(c, uv, ndc.z, r);
        const auto cpu = weather::apply(fog, input.camera.eye, p, r);
        check(glm::length(pass - cpu) < 2e-3f, "Fog pass reference disagrees with the CPU fog");
    }
    const auto disabled = weather::constants(nullptr, frame.view);
    check(weather::resolve(disabled, {.5f, .5f}, .9f, {1, 2, 3}) == glm::vec3(1, 2, 3), "Disabled fog pass");
}

void testStage() {
    auto scene = baseScene();
    const auto baseVertices = scene.vertices.size();
    const std::array layers{weather::Layer{0, 1, 64}, weather::Layer{0, 2, 16}};
    auto stage = weather::Stage::attach(scene, layers);
    check(stage.size() == 2 && scene.draws.size() == 4 && stage.draw(0) == 2 && stage.draw(1) == 3,
          "Stage draws");
    check(scene.deform.firstDraw == 2 && scene.deform.firstVertex == baseVertices &&
              scene.deform.revision == 0,
          "Stage deformation range");
    check(scene.vertices.size() == baseVertices + 80 * 4 && scene.indices.size() == 12 + 80 * 6,
          "Stage storage");
    for (std::uint32_t q = 0; q < 80; ++q) {
        const auto base = std::uint32_t(baseVertices) + 4 * q;
        const auto* i = scene.indices.data() + 12 + 6 * q;
        check(i[0] == base && i[1] == base + 1 && i[2] == base + 2 && i[3] == base && i[4] == base + 2 &&
                  i[5] == base + 3,
              "Stage quad pattern");
    }

    // Camera sprites at distinct depths, more than the layer holds.
    const weather::View view{{0, 1, 5}, {0, 0, -1}, {0, 1, 0}};
    std::vector<weather::Sprite> sprites;
    for (int i = 0; i < 100; ++i) {
        weather::Sprite s;
        s.position = {std::sin(float(i)) * 2, 1 + std::cos(float(i)), -float(i) * .37f};
        s.size = {.1f, .1f};
        s.rotation = float(i) * .1f;
        s.color = {1, .5f, .25f, .8f};
        sprites.push_back(s);
    }
    const auto w = stage.write(scene, 0, sprites, view);
    check(w.quads == 64 && w.dropped == 36 && w.faded == 0, "Stage capacity");
    check(stage.used(0) == 64 && stage.last(0).dropped == 36, "Stage counters");
    const auto& draw = scene.draws[stage.draw(0)];
    float last = std::numeric_limits<float>::max();
    for (std::uint32_t q = 0; q < 64; ++q) {
        const auto* v = scene.vertices.data() + stage.firstVertex(0) + 4 * q;
        const glm::vec3 centre = (v[0].position + v[2].position) * .5f;
        const float depth = glm::dot(centre - view.eye, view.forward);
        check(depth <= last + 1e-5f, "Stage quads are not back to front");
        last = depth;
        check(depth <= 5 + 63 * .37f + 1e-3f, "Stage kept a far sprite instead of a near one");
        for (int k = 0; k < 4; ++k) {
            check(glm::all(glm::greaterThanEqual(v[k].position, draw.minimum - 1e-6f)) &&
                      glm::all(glm::lessThanEqual(v[k].position, draw.maximum + 1e-6f)),
                  "Stage bounds");
            check(std::abs(glm::dot(v[k].normal, glm::vec3(v[k].tangent))) < 1e-4f &&
                      std::abs(glm::length(v[k].normal) - 1) < 1e-4f,
                  "Stage frame");
            check(v[k].color.a == .8f, "Stage alpha");
        }
        check(glm::dot(glm::cross(v[1].position - v[0].position, v[2].position - v[0].position),
                       view.eye - centre) > 0,
              "Stage winding faces away from the eye");
    }
    check(stage.publish(scene) && scene.deform.revision == 1, "Publish");
    check(!stage.publish(scene) && scene.deform.revision == 1, "Publish without change");
    const auto& change = scene.deform.history[Scene::Deformation::index(1)];
    check(scene.deform.recorded == 1 && change.firstVertex == stage.firstVertex(0) && change.count == 64 * 4,
          "Publish must record only the touched vertices");

    // Fewer sprites collapse the remainder.
    stage.write(scene, 0, std::span(sprites).first(10), view);
    for (std::uint32_t q = 10; q < 64; ++q) {
        const auto* v = scene.vertices.data() + stage.firstVertex(0) + 4 * q;
        check(v[0].position == v[2].position && v[0].color.a == 0, "Unused quads must collapse");
    }
    stage.write(scene, 0, {}, view);
    check(stage.used(0) == 0 && stage.publish(scene), "Empty write");
    stage.write(scene, 0, {}, view);
    check(!stage.publish(scene), "Repeated empty write changed geometry");

    // Fog and near fade lower alpha. minAlpha drops faint sprites.
    weather::Fog thick;
    thick.density = .1f;
    const auto fogged = stage.write(scene, 0, sprites, view, {&thick, 0, .05f});
    check(fogged.faded > 0 && fogged.quads > 0 && fogged.quads + fogged.faded + fogged.dropped == 100,
          "Fogged sprites must fade");
    const auto nearFaded = stage.write(scene, 0, sprites, view, {nullptr, 100, 1.f / 512});
    check(nearFaded.faded == 0 && scene.vertices[stage.firstVertex(0)].color.a < .8f, "Near fade");

    // Orthographic sprites share the view axis instead of facing the eye point.
    Perspective flat{view.eye, view.forward, 1, 1, .1f, 100};
    flat.orthoHeight = 10;
    stage.write(scene, 0, sprites, weather::View::from(flat));
    for (std::uint32_t q = 0; q < stage.used(0); ++q)
        check(glm::length(scene.vertices[stage.firstVertex(0) + 4 * q].normal - glm::vec3(0, 0, 1)) < 1e-5f,
              "Orthographic sprites must face the view axis");

    // Strong guarantee on invalid sprites.
    stage.write(scene, 0, sprites, view);
    const auto snapshot = range(scene, stage.firstVertex(0), 64);
    auto broken = sprites;
    broken.back().position.y = std::numeric_limits<float>::quiet_NaN();
    reject([&] { stage.write(scene, 0, broken, view); }, "NaN sprite accepted");
    reject(
        [&] {
            stage.write(scene, 0, sprites, {{0, 0, 0}, {0, 0, 0}, {0, 1, 0}});
        },
        "Zero forward accepted");
    reject([&] { stage.write(scene, 0, sprites, view, {nullptr, -1, 0}); }, "Negative near fade accepted");
    reject([&] { stage.write(scene, 9, sprites, view); }, "Layer index accepted");
    check(sameVertices(snapshot, range(scene, stage.firstVertex(0), 64)), "Rejected write changed vertices");

    // Disable, configure and re-enable.
    stage.enable(scene, 0, false);
    check(stage.used(0) == 0 && !stage.enabled(0), "Disable");
    DrawStyle style{{1, 1, 1, 1}, {0, 0, 0}};
    stage.configure(stage.draw(0), style);
    check(!style.visible && !style.castsShadow, "Disabled layer must hide");
    check(stage.write(scene, 0, sprites, view).quads == 0 && stage.used(0) == 0, "Disabled write");
    stage.enable(scene, 0, true);
    stage.write(scene, 0, sprites, view);
    stage.setBrightness(0, 4);
    style = {{.5f, .5f, .5f, .7f}, {0, 0, 0}};
    stage.configure(stage.draw(0), style);
    check(style.visible && style.base == glm::vec4(2, 2, 2, .7f) && !style.castsShadowMap, "Brightness");
    reject([&] { stage.setBrightness(0, -1); }, "Negative brightness");
    style = {{1, 1, 1, 1}, {0, 0, 0}};
    stage.configure(0, style);
    check(style.visible && style.castsShadow, "Stage changed a foreign draw");

    // Storage reuse across many frames.
    const auto field = snowField();
    std::vector<weather::Sprite> frameSprites;
    frameSprites.reserve(field.count);
    weather::evaluate(field, 0.0, view.eye, frameSprites);
    stage.write(scene, 0, frameSprites, view);
    const auto* data = scene.vertices.data();
    const auto capacity = scene.vertices.capacity();
    const auto scratch = stage.scratchBytes();
    const auto spriteCapacity = frameSprites.capacity();
    for (int frame = 1; frame < 200; ++frame) {
        frameSprites.clear();
        weather::evaluate(field, frame / 60.0, view.eye, frameSprites);
        const auto r = stage.write(scene, 0, frameSprites, view);
        check(r.quads <= 64, "Frame capacity");
        stage.publish(scene);
    }
    check(scene.vertices.data() == data && scene.vertices.capacity() == capacity &&
              stage.scratchBytes() == scratch && frameSprites.capacity() == spriteCapacity,
          "Per-frame storage was reallocated");

    // Topology changes are detected.
    auto copy = scene;
    copy.draws.pop_back();
    rejectLogic([&] { stage.write(copy, 0, sprites, view); }, "Removed draw accepted");
    copy = scene;
    copy.deform.firstVertex = UINT32_MAX;
    copy.deform.firstDraw = UINT32_MAX;
    rejectLogic([&] { (void)stage.publish(copy); }, "Lost deformation range accepted");
    weather::Stage empty;
    rejectLogic([&] { empty.verify(scene); }, "Empty stage accepted");
}

void testStageAttachValidation() {
    auto scene = baseScene();
    const auto unchanged = [&](const Scene& s) {
        return s.draws.size() == 2 && s.vertices.size() == 8 && s.indices.size() == 12 &&
               s.deform.firstDraw == UINT32_MAX && s.deform.firstVertex == UINT32_MAX;
    };
    const auto attempt = [&](weather::Layer l) { (void)weather::Stage::attach(scene, std::span(&l, 1)); };
    reject([&] { attempt({0, 1, 0}); }, "Zero capacity");
    reject([&] { attempt({0, 1, weather::maxSlots + 1}); }, "Capacity limit");
    reject([&] { attempt({3, 1, 4}); }, "Node range");
    reject([&] { attempt({0, 9, 4}); }, "Material range");
    reject([&] { (void)weather::Stage::attach(scene, {}); }, "No layers");
    scene.nodes.push_back({"moved", -1, glm::translate(glm::mat4(1), glm::vec3(1, 0, 0))});
    scene.updateWorld();
    reject([&] { attempt({1, 1, 4}); }, "Non-identity node");
    scene.deform.firstDraw = 0;
    reject([&] { attempt({0, 1, 4}); }, "Half-set deformation range");
    scene.deform.firstDraw = UINT32_MAX;
    check(unchanged(scene), "Rejected attach changed the scene");

    // Join an existing tail without moving it.
    scene.deform.firstDraw = 1;
    scene.deform.firstVertex = 4;
    const weather::Layer layer{0, 1, 8};
    auto stage = weather::Stage::attach(scene, std::span(&layer, 1));
    check(scene.deform.firstDraw == 1 && scene.deform.firstVertex == 4 && stage.draw(0) == 2, "Join tail");
    stage.write(scene, 0, {}, {});
    check(!stage.publish(scene), "Idle stage published");
}

void testRendererIntegration() {
    auto scene = baseScene();
    const std::array layers{weather::Layer{0, 1, 2048}, weather::Layer{0, 2, 256}};
    auto stage = weather::Stage::attach(scene, layers);
    Renderer<> renderer(scene);

    auto rain = rainField();
    rain.count = 2048;
    auto fire = firePlume();
    fire.origin = {0, 0, -5};
    weather::Fog fog;
    fog.color = {.3f, .35f, .4f};
    fog.density = .03f;
    fog.start = 1;

    std::vector<weather::Sprite> rainSprites, fireSprites;
    std::vector<Vertex> snapshot;
    const auto frame = [&](double t, bool rainOn, const weather::Fog* f) -> const FramePacket<>& {
        const ViewInput input{
            .camera = {{0, 1.6f, 2 - float(t) * .2f}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 300.f},
            .width = 1280,
            .height = 720,
            .time = float(t)};
        const auto view = weather::View::from(input.camera);
        if (stage.enabled(0) != rainOn)
            stage.enable(scene, 0, rainOn);
        rainSprites.clear();
        fireSprites.clear();
        weather::evaluate(rain, t, input.camera.eye, rainSprites);
        weather::evaluate(fire, t, fireSprites);
        stage.write(scene, 0, rainSprites, view, {f, .5f});
        stage.write(scene, 1, fireSprites, view, {f});
        stage.publish(scene);
        const weather::Policy<> policy(scene, f, &stage);
        return renderer.prepare(input, {}, policy);
    };

    for (int i = 0; i <= 240; ++i) {
        const auto& packet = frame(i / 60.0, true, &fog);
        if (i == 120)
            snapshot = range(scene, stage.firstVertex(0), stage.used(0));
        if (i == 240) {
            const auto &front = packet.instances[0], &back = packet.instances[1];
            check(back.base.r < front.base.r && back.emissive.r > front.emissive.r,
                  "Fog policy did not fade the far wall");
            check(front.base.r < .8f && back.base.r > 0, "Fog policy range");
            const auto has = [&](unsigned id) {
                return std::ranges::find(packet.transparent, id) != packet.transparent.end();
            };
            check(has(stage.draw(0)) && has(stage.draw(1)),
                  "Weather draws missing from the transparent queue");
            check(std::ranges::find(packet.opaque, stage.draw(0)) == packet.opaque.end(),
                  "Weather drawn opaque");
        }
    }

    // Replay a timestamp exactly.
    (void)frame(2.0, true, &fog);
    check(!snapshot.empty() && sameVertices(snapshot, range(scene, stage.firstVertex(0), stage.used(0))),
          "Replay did not reproduce the rain quads");

    // Streaks align with velocity, flames face the eye.
    const glm::vec3 eye{0, 1.6f, 2 - 2.f * .2f};
    for (std::uint32_t q = 0; q < stage.used(0); ++q) {
        const auto* v = scene.vertices.data() + stage.firstVertex(0) + 4 * q;
        const glm::vec3 across = v[1].position - v[0].position, along = v[3].position - v[0].position;
        check(glm::length(along) >= glm::length(across) - 1e-5f, "Rain streak is not elongated");
        check(std::abs(glm::dot(glm::normalize(across), glm::normalize(along))) < 1e-3f,
              "Rain streak skewed");
    }
    check(stage.used(1) > 0, "Fire missing");
    for (std::uint32_t q = 0; q < stage.used(1); ++q) {
        const auto* v = scene.vertices.data() + stage.firstVertex(1) + 4 * q;
        const glm::vec3 centre = (v[0].position + v[2].position) * .5f;
        check(glm::dot(v[0].normal, glm::normalize(eye - centre)) > .999f,
              "Flame sprite does not face the eye");
    }

    // Disable rain and fog.
    const auto& off = frame(4.0, false, nullptr);
    check(std::ranges::find(off.transparent, stage.draw(0)) == off.transparent.end(),
          "Disabled rain still drawn");
    check(std::ranges::find(off.transparent, stage.draw(1)) != off.transparent.end(),
          "Fire lost with rain off");
    check(off.instances[1].base == scene.materials[0].base &&
              off.instances[1].emissive == glm::vec4(0, 0, 0, 1),
          "Disabled fog changed the far wall");

    // Re-enable.
    const auto& on = frame(4.5, true, &fog);
    check(std::ranges::find(on.transparent, stage.draw(0)) != on.transparent.end(), "Rain did not return");
}

template <class P>
concept TracksHistory = requires(P& policy, const Scene& scene) { policy.history(scene, 0u); };

struct MutableHistory : ScenePolicy {
    std::uint64_t history(const Scene&, unsigned) { return 7; }
};

void testPolicyHistory() {
    static_assert(!TracksHistory<const weather::Policy<>>);
    static_assert(TracksHistory<const weather::Policy<game::Policy>>);
    // A non-const hook needs a borrowed host, like the other policy methods.
    static_assert(!TracksHistory<weather::Policy<MutableHistory>>);
    static_assert(!TracksHistory<weather::Policy<const MutableHistory&>>);
    static_assert(TracksHistory<const weather::Policy<MutableHistory&>>);

    auto scene = baseScene();
    MutableHistory host;
    const weather::Policy<MutableHistory&> borrowed(scene, host, nullptr, nullptr);
    check(borrowed.history(scene, 0) == 7, "Borrowed policy history");

    // One slot, so a respawn always reuses it.
    game::World world(scene);
    const auto pool = world.pool(std::array{0u});
    const auto at = [](float x) { return glm::translate(glm::mat4(1), glm::vec3(x, 0, 0)); };
    const auto first = world.spawn(pool, at(-1));
    world.update();
    weather::Fog fog;
    fog.density = .01f;
    const weather::Policy<game::Policy> policy(scene, world.policy(1), &fog, nullptr);
    Renderer<> renderer(scene);
    const ViewInput input{.camera = {{0, 1, 5}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 300.f},
                          .width = 1280,
                          .height = 720};
    (void)renderer.prepare(input, {}, policy);

    world.destroy(first);
    const auto second = world.spawn(pool, at(3));
    world.update();
    const auto& respawned = renderer.prepare(input, {}, policy);
    check(!respawned.view.reset && respawned.instances[0].world == at(3) &&
              respawned.instances[0].previous == at(3),
          "Weather policy lost the respawn history reset");

    world.move(second, at(3.1f));
    world.update();
    const auto& moved = renderer.prepare(input, {}, policy);
    check(!moved.view.reset && moved.instances[0].world == at(3.1f) && moved.instances[0].previous == at(3),
          "Weather policy did not resume motion history");
}

// Returns a temporary that differs per draw and from the authored node matrix.
struct ShiftedWorld : ScenePolicy {
    static glm::mat4 at(unsigned id) {
        return glm::translate(glm::mat4(1), glm::vec3(0, 0, 50.f * float(id)));
    }
    glm::mat4 world(const Scene& scene, unsigned id) const {
        return at(id) * scene.nodes[scene.draws[id].node].world;
    }
};

void testPolicyWorldByValue() {
    const auto scene = baseScene();
    weather::Fog fog;
    fog.color = {.3f, .35f, .4f};
    fog.density = .05f;
    const ViewInput input{.camera = {{0, 1, 5}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 300.f},
                          .width = 1280,
                          .height = 720};
    const auto& wall = scene.materials[0];
    const float t = weather::transmittance(fog, input.camera.eye, {0, 1, -10}); // Far wall at -60 + 50.
    const auto fogged = [&](glm::vec3 base, glm::vec3 emissive) {
        return glm::length(base - glm::vec3(wall.base) * t) < 1e-4f &&
               glm::length(emissive - (wall.emissive * t + fog.color * (1.f - t))) < 1e-4f;
    };

    const weather::Policy<ShiftedWorld> policy(scene, {}, &fog, nullptr);
    Renderer<> renderer(scene);
    const auto& packet = renderer.prepare(input, {}, policy);
    const auto& moved = packet.instances[1];
    check(moved.world == ShiftedWorld::at(1) && moved.previous == ShiftedWorld::at(1),
          "By-value policy world did not reach the frame");
    check(fogged(glm::vec3(moved.base), glm::vec3(moved.emissive)), "Fog ignored the by-value policy world");

    // A copy keeps its own matrix when the original moves to another draw.
    (void)policy.world(scene, 1);
    const auto copy = policy;
    (void)policy.world(scene, 0);
    DrawStyle style{wall.base, wall.emissive};
    copy.configure(1, wall, style);
    check(fogged(glm::vec3(style.base), style.emissive), "Copied policy shares the original's matrix");

    const weather::Policy<> plain(scene);
    check(&plain.world(scene, 0) == &scene.nodes[0].world, "Unfogged policy copied the scene matrix");
}

void testTimedCpuWorkload() {
    auto scene = baseScene();
    const weather::Layer layer{0, 1, 16384};
    auto stage = weather::Stage::attach(scene, std::span(&layer, 1));
    auto f = rainField();
    f.count = 16384;
    f.fade = {};
    std::vector<weather::Sprite> sprites;
    const weather::View view{{0, 1, 0}, {0, 0, -1}, {0, 1, 0}};
    const auto start = std::chrono::steady_clock::now();
    const int frames = 30;
    for (int i = 0; i < frames; ++i) {
        sprites.clear();
        weather::evaluate(f, i / 60.0, view.eye, sprites);
        stage.write(scene, 0, sprites, view);
        stage.publish(scene);
    }
    const auto us =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start)
            .count();
    std::cout << "weather CPU workload: 16384 rain streaks, evaluate + sort + write, " << us / frames
              << " us per frame on this machine\n";
}
} // namespace

int main() {
    try {
        testFieldDeterminismAndBounds();
        testFieldWorldStableAndShelters();
        testPlume();
        testInvalidInputs();
        testFog();
        testFogPassReference();
        testStage();
        testStageAttachValidation();
        testRendererIntegration();
        testPolicyHistory();
        testPolicyWorldByValue();
        testTimedCpuWorkload();
        std::cout << "weather tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
