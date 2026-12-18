#include <engine/render/fx-runtime.hpp>
#include <engine/render/trail.hpp>

#include <array>
#include <map>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define API
#endif

namespace {
namespace fx = engine::render::fx;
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
float duration;

// The contact surface and its visible wireframe share these corners.
constexpr std::array faces{fx::Triangle{{-4, 0, -4}, {0, .28f, -4}, {0, .28f, 4}},
                           fx::Triangle{{-4, 0, -4}, {0, .28f, 4}, {-4, 0, 4}},
                           fx::Triangle{{0, .28f, -4}, {4, 0, -4}, {4, 0, 4}},
                           fx::Triangle{{0, .28f, -4}, {4, 0, 4}, {0, .28f, 4}}};
} // namespace

API void setup(unsigned seed, unsigned rate, float lift, float spread, float gravity, float wind,
               float bounce, int contact, unsigned children, float trail, bool rain = false) {
    world = fx::World({.particles = capacity, .emitters = 1, .events = capacity, .triangles = 4});
    paths.clear();
    duration = trail;
    const std::array sources{
        rain ? fx::Source::segment({-3, 3.8f, -1.5f}, {3, 3.8f, -1.5f}) : fx::Source::point({0, .34f, 0}),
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
        world.setCollider(faces, {.restitution = bounce, .friction = .18f});
    if (children) {
        const fx::Child child{.trigger = contact ? fx::Trigger::impact : fx::Trigger::death,
                              .particle = {.velocityMin = {-1, .4f, -1},
                                           .velocityMax = {1, 1.9f, 1},
                                           .minLifetime = .18f,
                                           .maxLifetime = .48f,
                                           .radius = .009f,
                                           .acceleration = {0, -gravity, 0}},
                              .count = children,
                              .seed = seed,
                              .minImpactSpeed = .35f};
        world.setChain(source, {&child, 1});
    }
}

API void style(float a, float b, float c, float r, float g, float blue) {
    const glm::vec3 color{r, g, blue};
    const std::array curve{fx::LifetimeKey{0, a, {glm::mix(color, glm::vec3(1), .6f), 1}},
                           fx::LifetimeKey{.5f, b, {color, .86f}}, fx::LifetimeKey{1, c, {color, .04f}}};
    world.setCurve(source, curve);
}

API void advance() {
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
    const auto run = [](bool contact) {
        setup(91, 140, 6, 2, 9, 1, .48f, contact, 2, .22f);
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
    setup(19, 300, 6, .2f, 9.8f, -4, .08f, 1, 2, .08f, true);
    for (unsigned i = 0; i < 120; ++i)
        advance();
    if (!hits() || dropped() || frame(0, 0, 5) <= 9 * count())
        return 1;
    setup(1, 0, 1, 1, 1, 0, 0, 0, 0, 0);
    advance();
    return frame(0, 0, 0) ? 1 : 0;
}
#endif
