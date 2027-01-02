#include <raysynapse/render/fx-runtime.hpp>
#include <raysynapse/render/trail.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define API
#endif

namespace {
namespace fx = raysynapse::render::fx;
constexpr unsigned capacity = 4096;
fx::World world;
fx::Handle source;
struct History {
    fx::Trail path{36};
    std::uint64_t last{};
};
std::map<std::uint64_t, History> paths;
fx::Geometry strip;
std::vector<float> output;
float duration, travel, displacement;
fx::Response response;
std::array<fx::Child, fx::maxChildDepth> layers;

// The contact surface and its visible wireframe share these corners.
constexpr std::array faces{fx::Triangle{{-4, 0, -4}, {0, .28f, -4}, {0, .28f, 4}},
                           fx::Triangle{{-4, 0, -4}, {0, .28f, 4}, {-4, 0, 4}},
                           fx::Triangle{{0, .28f, -4}, {4, 0, -4}, {4, 0, 4}},
                           fx::Triangle{{0, .28f, -4}, {4, 0, 4}, {0, .28f, 4}}};
auto translated(float offset) {
    auto copy = faces;
    for (auto &f : copy) {
        f.a.y += offset;
        f.b.y += offset;
        f.c.y += offset;
    }
    return copy;
}
} // namespace

// Called in generation order after setup. Reject malformed or skipped layers.
API int layer(unsigned index, unsigned count, int onHit, float speed, float lifetime, float gravity,
              unsigned seed) {
    if (index >= layers.size() || (index && !layers[index - 1].count) || !count || count > 5 ||
        !(speed >= .1f && speed <= 4.f) || !(lifetime >= .1f && lifetime <= 2.f) ||
        !(gravity >= 0.f && gravity <= 18.f) || !world.alive(source))
        return 0;
    layers[index] = {.trigger = onHit ? fx::Trigger::impact : fx::Trigger::death,
                     .particle = {.velocityMin = {-speed, .4f * speed, -speed},
                                  .velocityMax = {speed, 1.9f * speed, speed},
                                  .minLifetime = lifetime * .375f,
                                  .maxLifetime = lifetime,
                                  .radius = .009f,
                                  .acceleration = {0, -gravity, 0}},
                     .count = count,
                     .seed = seed,
                     .minImpactSpeed = .35f};
    world.setChain(source, std::span{layers}.first(index + 1));
    return 1;
}

API void setup(unsigned seed, unsigned rate, float lift, float spread, float gravity, float wind,
               float bounce, int contact, float trail, bool rain = false, float motion = 0.f) {
    world = fx::World({.particles = capacity, .emitters = 1, .events = capacity, .triangles = 4});
    paths.clear();
    for (auto &child : layers)
        child.count = 0;
    response = {.restitution = bounce, .friction = .18f};
    travel = contact ? motion : 0.f;
    displacement = 0.f;
    duration = trail;
    const std::array sources{rain ? fx::Source::segment({-3, 3.8f, -1.5f}, {3, 3.8f, -1.5f})
                                  : fx::Source::point({0, .34f, 0}),
                             fx::Source::segment({-3, 3.8f, -.5f}, {3, 3.8f, -.5f}),
                             fx::Source::segment({-3, 3.8f, .5f}, {3, 3.8f, .5f}),
                             fx::Source::segment({-3, 3.8f, 1.5f}, {3, 3.8f, 1.5f})};
    const auto shapes = std::span{sources}.first(rain ? 4u : 1u);
    const fx::ParticleSpec body{.velocityMin = {-spread, rain ? -lift : lift * .6f, -spread},
                                .velocityMax = {spread, rain ? -lift * .6f : lift, spread},
                                .minLifetime = rain ? .7f : 1.5f,
                                .maxLifetime = rain ? .85f : 2.3f,
                                .radius = .018f,
                                .acceleration = {0, -gravity, 0},
                                .drag = .5f};
    source = world.play({body, rate}, {.source = shapes, .seed = seed, .wind = {wind, 0, 0}});
    if (contact)
        world.setCollider(faces, response);
}

API void style(float a, float b, float c, float r, float g, float blue) {
    const glm::vec3 color{r, g, blue};
    const std::array curve{fx::LifetimeKey{0, a, {glm::mix(color, glm::vec3(1), .6f), 1}},
                           fx::LifetimeKey{.5f, b, {color, .86f}}, fx::LifetimeKey{1, c, {color, .04f}}};
    world.setCurve(source, curve);
}

API float offset() { return displacement; }

API void advance() {
    if (travel > 0) {
        const auto start = translated(displacement);
        const float phase = float((world.tick() + 1) % 171) * (2.f * std::numbers::pi_v<float> / 171.f);
        displacement = .5f * travel * (std::cos(phase) - 1.f);
        const auto end = translated(displacement);
        world.setMovingCollider(start, end, response);
    }
    world.advance();
    if (duration <= 0)
        return;
    for (const auto &p : world.particles()) {
        if (p.depth)
            continue;
        auto &history = paths[p.id];
        history.last = world.tick();
        history.path.push({p.position, world.tick() / 60., world.appearance(p).radius * 1.1f});
    }
    std::erase_if(paths, [](const auto &pair) { return pair.second.last != world.tick(); });
}

// Return head, tint and both edges of each ribbon. The host chooses how to
// composite them.
API unsigned frame(float x, float y, float z) {
    output.clear();
    for (const auto &p : world.particles()) {
        const auto look = world.appearance(p);
        output.insert(output.end(), {p.position.x, p.position.y, p.position.z, look.radius, look.color.r,
                                     look.color.g, look.color.b, look.color.a, 0});
        const auto it = paths.find(p.id);
        if (it == paths.end())
            continue;
        it->second.path.build({.eye = {x, y, z},
                               .seconds = world.tick() / 60.,
                               .lifetime = duration,
                               .tailScale = 0,
                               .tailOpacity = 0},
                              strip);
        output.back() = float(strip.vertices.size());
        for (const auto &v : strip.vertices)
            output.insert(output.end(), {v.position.x, v.position.y, v.position.z});
    }
    return static_cast<unsigned>(output.size());
}
API const float *buffer() { return output.data(); }
API unsigned count() { return world.stats().live; }
API unsigned hits() { return static_cast<unsigned>(world.stats().impacts); }
API unsigned dropped() { return static_cast<unsigned>(world.stats().dropped + world.stats().droppedEvents); }
#ifndef __EMSCRIPTEN__
#include <iostream>
int main() {
    const auto run = [](bool contact, float motion = 0.f) {
        setup(91, 140, 6, 2, 9, 1, .48f, contact, .22f, false, motion);
        if (layer(1, 1, 1, 1, .48f, 9, 91) || !layer(0, 2, contact, 1, .48f, 9, 91) ||
            !layer(1, 1, 0, 1, .33f, 9, 92))
            throw std::runtime_error("Invalid generation order");
        style(1, .6f, .2f, 1, .4f, 0);
        for (unsigned i = 0; i < 120; ++i)
            advance();
        if (!count() || (hits() > 0) != contact || dropped() || frame(1, 2, 3) <= 9 * count())
            throw std::runtime_error("Missing contacts, trails or particles");
        std::cout << count() << " live, " << hits() << " impacts\n";
        return output;
    };
    const auto first = run(true);
    if (run(false) == first || run(true) != first)
        return 1;
    if (run(true, .75f) == first || offset() >= 0.f || run(true) != first || offset() != 0.f)
        return 1;
    setup(19, 300, 6, .2f, 9.8f, -4, .08f, 1, .08f, true);
    if (!layer(0, 2, 1, 1, .48f, 9.8f, 19))
        return 1;
    for (unsigned i = 0; i < 120; ++i)
        advance();
    if (!hits() || dropped() || frame(0, 0, 5) <= 9 * count())
        return 1;
    setup(1, 0, 1, 1, 1, 0, 0, 0, 0);
    advance();
    return frame(0, 0, 0) ? 1 : 0;
}
#endif
