#pragma once

#include <engine/device/pyro.hpp>
#include <engine/device/particles.hpp>
#include <engine/render/fx-runtime.hpp>
#include "brazier.hpp"
#include <cmath>

namespace coal {
namespace fx = engine::render::fx;
namespace pyro = engine::device::pyro;
namespace particles = engine::device::particles;
using glm::vec3;
using glm::vec4;

inline constexpr auto lighting = pyro::lightLayout(64, 128, 64);
static_assert(lighting.records <= 64 * 128 * 64);

inline const auto fuelBed = [] {
    std::array<fx::Log, logs.size()> sources{};
    for (size_t i = 0; i < logs.size(); ++i)
        sources[i] = {logs[i].a, logs[i].b, logs[i].radius};
    return sources;
}();

struct alignas(16) Frame {
    pyro::Params sim;
    vec4 eye, right, up, forward, outputSize, settings;
    vec4 view, particles, dynamics, sort;
};
static_assert(sizeof(Frame) == 320);

struct Shot {
    static_assert(logs.size() * 2 == std::tuple_size_v<decltype(pyro::Params::logs)>);
    fx::World world;
    // The interactive example runs its sparks on the GPU. Use the same
    // controls without also simulating the host's default CPU sparks.
    fx::Handle fire =
        world.play(fx::WoodFire{.sparksPerSecond = 0, .heatTicks = 167}, {.source = fuelBed, .seed = 42});
    vec3 target{};
    float orbit = 0, elevation = 0, radius = 0, wind = 0;
    Shot() { entrance(); }
    void entrance() {
        target = {0, .415f, 0};
        orbit = .48f;
        elevation = .255f;
        radius = 1.47f;
    }
    float exposure = 1.f;
    unsigned mode = 0;
    unsigned capacity = 256, active = 42;
    bool fuel = true, highOrder = true;
    Frame frame{};

    // The automatic camera only supplies ordinary controls. The interactive
    // views and the recording share the same simulation and shaders.
    void take(unsigned tick) {
        const float t = float(tick) / 60.f;
        const float pull = glm::smoothstep(.15f, 5.25f, t);
        const float drift = glm::smoothstep(4.5f, 11.9f, t);
        const float orbitMove = glm::smoothstep(-2.f, 14.f, t);
        float reveal = glm::smoothstep(2.f, 4.76f, t) * (1.f - glm::smoothstep(5.2f, 7.23f, t));
        target = glm::mix(vec3(-.052f, .32f, .11f), vec3(0, .414f - .193f * reveal, 0), pull);
        orbit = -.17f + orbitMove * 1.73f - .076f * reveal;
        elevation = .18f + .13f * pull + .13f * std::sin(.54f * t) - .205f * reveal;
        radius = .475f + 1.025f * pull - .37f * drift + .815f * reveal;
        wind = 1.35f * std::sin(3.14159265f * glm::clamp((t - 5.3f) / 1.12f, 0.f, 1.f));
        if (t >= 6.42f)
            wind = -.55f * std::sin(3.14159265f * glm::clamp((t - 6.42f) / 1.1f, 0.f, 1.f));
        if (t >= 7.52f)
            wind = 0;
        fuel = t < 9.78f;
    }

    void update(unsigned width, unsigned height, bool advance) {
        world.set(fire, fx::woodFire::wind, vec3(wind, 0, 0));
        world.set(fire, fx::woodFire::fuel, fuel);
        if (advance)
            world.advance();
        auto s = world.inspect(fire);
        auto& p = frame.sim;
        p.control = {float(s.tick) / 60.f, s.fuel ? 1.f : 0.f, s.wind.x, float(s.seed)};
        for (size_t i = 0; i < s.source.size(); ++i) {
            const auto& log = s.source[i];
            p.logs[i * 2] = vec4(log.a, log.radius);
            p.logs[i * 2 + 1] = vec4(log.b, log.radius);
        }
        p.options = {highOrder ? 5.f : 4.f, .62f, 1.65f, 1.58f};
        const vec3 axis{std::sin(orbit) * std::cos(elevation), std::sin(elevation),
                        std::cos(orbit) * std::cos(elevation)};
        const vec3 right = glm::normalize(glm::cross(-axis, vec3{0, 1, 0}));
        const vec3 up = glm::cross(right, -axis);
        frame.eye =
            vec4(target + axis * radius, radius > 0.f ? radius : glm::length(target - vec3(0, .41f, 0)));
        frame.right = vec4(right, 0);
        frame.up = vec4(up, 0);
        frame.forward = vec4(-axis, 0);
        frame.outputSize = {float(width), float(height), float(width) / float(height), .39f};
        frame.settings = {exposure, float(mode), s.heat, s.smoke};
        frame.view = vec4(-axis, glm::dot(-axis, vec3(frame.eye)));
        frame.particles = {float(capacity), float(active), float(std::min(active, 11u)), 15};
        frame.dynamics = {-9.81f, 0, 0, 1};
        frame.sort = {};
    }
};
} // namespace coal
