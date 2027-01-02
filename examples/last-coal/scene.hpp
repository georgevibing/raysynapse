#pragma once

#include "fire.hpp"
#include <raysynapse/device/particles.hpp>
#include "brazier.hpp"
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace coal {
namespace particles = raysynapse::device::particles;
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
    bool shore = false;
    Shot() { entrance(); }
    void entrance() {
        if (shore) {
            target = {0, .025f, 0};
            orbit = .45f;
            elevation = .12f;
            radius = 2.16f;
            return;
        }
        target = {0, .415f, 0};
        orbit = .48f;
        elevation = .255f;
        radius = 1.47f;
    }
    void zoom(float factor) {
        radius = glm::clamp(radius * factor, .12f, 3.8f);
        if (shore) {
            // A dolly from the reflection should arrive at the burning
            // wood and keep the bowl in view.
            target.y = glm::mix(.377f, .025f, glm::smoothstep(.85f, 2.16f, radius));
        }
    }
    float exposure = 1.f;
    unsigned mode = 0;
    unsigned capacity = 256, active = 42;
    bool fuel = true, highOrder = true;
    bool hearth = false, scatter = false, refraction = false, water = false;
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

    // The recording starts with an established fire. Time here is measured
    // from the first exposed frame, after the solver's two-second lead-in.
    static constexpr unsigned leadIn = 120, filmTicks = 1080;
    void film(unsigned tick) {
        const float t = float(tick) / 60.f;
        const auto ease = [](float x) {
            x = glm::clamp(x, 0.f, 1.f);
            return x * x * (3.f - 2.f * x);
        };
        if (t < 5.25f) {
            float u = t / 5.25f, lift = ease((t - .2f) / 4.65f);
            radius = 2.068f + .172f * u;
            orbit = .313f + .24f * ease((t + 1.45f) / 7.8f);
            target = {0, -.004f + .070f * lift, 0};
            elevation = std::asin((.271f + .036f * lift - target.y) / radius);
        } else if (t < 9.7f) {
            float u = (t - 5.25f) / 4.45f;
            radius = .451f + .226f * u;
            target = {-.051f + .073f * u, .337f + .037f * u, .106f - .051f * u};
            elevation = .224f + .113f * ease(u);
            orbit = -.20f + .66f * ease(.12f + .78f * u);
        } else if (t < 15.3f) {
            float u = ease(.076f + .839f * (t - 9.7f) / 5.6f);
            radius = 1.353f + .327f * u;
            target = {-.018f, .342f + .101f * u, .021f};
            elevation = .121f + .35f * u;
            orbit = 1.235f - .92f * u;
        } else {
            float u = (t - 15.3f) / 2.7f;
            radius = 1.93f + .34f * u;
            target = {0, .212f + .088f * u, 0};
            orbit = .42f + .107f * u;
            elevation = .034f + .022f * u;
        }
        const auto gust = [t](float begin, float end) {
            return t > begin && t < end ? std::sin(3.14159265f * (t - begin) / (end - begin)) : 0.f;
        };
        wind = 1.35f * gust(11.62f, 12.78f) - .55f * gust(12.78f, 13.72f);
        fuel = t < 15.5f;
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
        frame.forward = vec4(-axis, water && mode == 0 ? 1.f : 0.f);
        frame.outputSize = {float(width), float(height), float(width) / float(height), .39f};
        frame.settings = {exposure, float(mode), float(heat) / heatTicks, float(smoke) / smokeTicks};
        frame.view = vec4(-axis, glm::dot(-axis, vec3(frame.eye)));
        frame.particles = {float(capacity), float(active), float(std::min(active, 11u)), 15};
        frame.dynamics = {-9.81f, 0, 0, 1};
        frame.sort = {};
    }
};
} // namespace coal
