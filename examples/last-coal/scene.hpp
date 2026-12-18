#pragma once

#include "fire.hpp"
#include <engine/device/particles.hpp>
#include "brazier.hpp"
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace coal {
namespace particles = engine::device::particles;
using glm::vec3;
using glm::vec4;

inline constexpr auto lighting = fire::lightLayout(64, 128, 64);
static_assert(lighting.records <= 64 * 128 * 64);

struct alignas(16) Frame {
    fire::Params sim;
    vec4 eye, right, up, forward, outputSize, settings;
    vec4 view, particles, dynamics, sort;
};
static_assert(sizeof(Frame) == 320);

struct Shot {
    static_assert(logs.size() * 2 == std::tuple_size_v<decltype(fire::Params::logs)>);
    // The GPU simulates particles. The example controls the burn envelope.
    static constexpr unsigned heatTicks = 167, smokeTicks = 150;
    unsigned seed = 42, heat = heatTicks, smoke = smokeTicks;
    std::uint64_t elapsed = 0;
    void restart() {
        elapsed = 0;
        heat = heatTicks;
        smoke = smokeTicks;
    }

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
    bool hearth = false, scatter = false, refraction = false;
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
        if (!(std::abs(wind) <= 100.f))
            throw std::invalid_argument("Wind must be in [-100,100] m/s");
        if (advance) {
            ++elapsed;
            if (fuel) {
                if (heat < heatTicks)
                    ++heat;
                smoke = smokeTicks;
            } else if (heat)
                --heat;
            else if (smoke)
                --smoke;
        }
        auto& p = frame.sim;
        p.control = {float(elapsed) / 60.f, fuel ? 1.f : 0.f, wind, float(seed)};
        for (size_t i = 0; i < logs.size(); ++i) {
            const auto& log = logs[i];
            p.logs[i * 2] = vec4(log.a, log.radius);
            p.logs[i * 2 + 1] = vec4(log.b, log.radius);
        }
        p.options = {highOrder ? 5.f : 4.f, .62f, 1.65f, 1.58f};
        if (hearth && mode == 0)
            p.options.x += 8.f + (scatter ? 16.f : 0.f);
        const vec3 axis{std::sin(orbit) * std::cos(elevation), std::sin(elevation),
                        std::cos(orbit) * std::cos(elevation)};
        const vec3 right = glm::normalize(glm::cross(-axis, vec3{0, 1, 0}));
        const vec3 up = glm::cross(right, -axis);
        frame.eye =
            vec4(target + axis * radius, radius > 0.f ? radius : glm::length(target - vec3(0, .41f, 0)));
        // Keep the diagnostic modes unchanged. Camera axes use xyz only.
        frame.right = vec4(right, mode == 0 && scatter ? 1.f : 0.f);
        frame.up = vec4(up, mode == 0 && refraction ? 1.f : 0.f);
        frame.forward = vec4(-axis, 0);
        frame.outputSize = {float(width), float(height), float(width) / float(height), .39f};
        frame.settings = {exposure, float(mode), float(heat) / heatTicks, float(smoke) / smokeTicks};
        frame.view = vec4(-axis, glm::dot(-axis, vec3(frame.eye)));
        frame.particles = {float(capacity), float(active), float(std::min(active, 11u)), 15};
        frame.dynamics = {-9.81f, 0, 0, 1};
        frame.sort = {};
    }
};
} // namespace coal
