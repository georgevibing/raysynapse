// SPDX-License-Identifier: MIT
// Night Shift's baked indoor light. An analytic copy of the station hall with
// its pendants, pier lamps, windows and counter supplies radiance to the
// engine's generic bakers. No file or texture is read.
//
// Both functions throw std::invalid_argument or std::bad_alloc on failure. Keep
// the constant ambient light in that case by leaving the environment null and
// the probes empty.
//
// Bake once per Pipeline and reuse both results. The colours are authored to
// replace the constant ambient term. The key and counter lights stay separate.
#pragma once

#include <raysynapse/materials/probes.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace night_probe {
namespace detail {
using glm::vec2;
using glm::vec3;

// Inner faces of the hall, in the frame of scene.hpp and concourse.hpp.
inline constexpr vec3 lower{-7.8f, 0, 0}, upper{7.8f, 5.25f, 7.75f}, centre{0, 1.9f, 3.4f};
inline constexpr vec3 counterLower{-2.14f, 0, 0}, counterUpper{2.14f, 1.108f, .87f};

struct Lamp {
    vec3 position;
    float radius;
    vec3 glass; // The emissive colour of the visible shade.
};
// Brighter than the glass itself: polished brass needs lamps to mirror.
inline constexpr vec3 pendant{15.f, 8.2f, 3.1f}, opal{11.f, 6.2f, 2.3f};
inline constexpr std::array lamps{
    Lamp{{-4.8f, 3.87f, 1.08f}, .225f, pendant},  Lamp{{4.8f, 3.87f, 1.08f}, .225f, pendant},
    Lamp{{-1.64f, 3.91f, 1.08f}, .225f, pendant}, Lamp{{1.64f, 3.91f, 1.08f}, .225f, pendant},
    Lamp{{-3.63f, 4.23f, 3.5f}, .225f, pendant},  Lamp{{3.63f, 4.23f, 3.5f}, .225f, pendant},
    Lamp{{-2.5f, 4.22f, 6.46f}, .34f, opal},      Lamp{{2.5f, 4.22f, 6.46f}, .34f, opal}};

// Light falling on a surface, divided by pi. The shades are capped, so little
// of it goes up. The lamp strength is authored brighter than the glass alone.
[[nodiscard]] inline vec3 received(vec3 point, vec3 normal) {
    vec3 sum(.55f, .81f, 1.14f);
    for (const auto& lamp : lamps) {
        const vec3 to = lamp.position - point;
        const float d2 = std::max(.3f, glm::dot(to, to));
        const vec3 l = to / std::sqrt(d2);
        const float shade = glm::mix(.12f, 1.f, glm::smoothstep(-.4f, .4f, l.y));
        sum += vec3(9, 6, 3.1f) * (shade * std::max(0.f, glm::dot(normal, l)) / d2);
    }
    return sum;
}

// Night sky over city glow, with warm light on the wet platform below.
[[nodiscard]] inline vec3 outdoors(vec3 d) {
    const float height = std::max(0.f, d.y);
    vec3 sky = glm::mix(vec3(.040f, .112f, .150f), vec3(.017f, .038f, .098f),
                        glm::smoothstep(0.f, .42f, height));
    sky += vec3(.16f, .075f, .026f) * std::exp(-13 * std::abs(d.y));
    const vec3 moon = glm::normalize(vec3(.945f, .325f, -.03f));
    const float glow = std::max(0.f, glm::dot(d, moon));
    sky += vec3(1.1f, 1.2f, 1.15f) * std::pow(glow, 180.f);
    return d.y < 0 ? glm::mix(sky, vec3(.12f, .075f, .042f), std::min(1.f, -4 * d.y)) : sky;
}

// Arched openings above a 0.72 m sill. u runs along the wall.
[[nodiscard]] inline bool opening(float u, float y, float middle, float radius, float spring, float rise) {
    const vec2 p((u - middle) / radius, std::max(0.f, (y - spring) / rise));
    return y > .72f && glm::dot(p, p) < 1;
}

// Three opal tubes per pier, with the soft halo they leave on the wall.
[[nodiscard]] inline vec3 pier(float u, float y, float middle) {
    const float x = std::abs(u - middle), h = std::abs(y - 2.84f);
    if (x < .12f && h < .54f)
        return .8f * opal;
    const float beyond = std::max(0.f, h - .5f);
    return vec3(.62f, .34f, .12f) * std::exp(-3.f * (x * x + beyond * beyond));
}

[[nodiscard]] inline vec3 wall(vec3 p, vec3 d, int axis) {
    const bool front = axis == 2 && d.z < 0, rear = axis == 2 && !front;
    const vec3 normal = axis == 0 ? vec3(d.x < 0 ? 1 : -1, 0, 0) : vec3(0, 0, front ? 1 : -1);
    vec3 paint(.022f, .070f, .064f); // Peacock tile and enamel.
    if (p.y < .7f)
        paint = {.020f, .045f, .038f};
    else if (p.y > 4.95f)
        paint = {.50f, .29f, .10f}; // Brass cornice.
    const vec3 lit = paint * received(p, normal);
    if (front) {
        // The glowing fanlight above the service window, dimmed by its ribs.
        const vec2 fan(p.x, p.y - 2.42f);
        if (fan.y > 0 && glm::dot(fan, fan) < 2.01f * 2.01f)
            return vec3(.02f, .075f, .17f) + .3f * lit;
        return lit;
    }
    const float u = rear ? p.x : p.z;
    const bool open = rear ? opening(u, p.y, 0, 3, 2.6f, 2.25f) ||
                                 opening(std::abs(u), p.y, 5.1f, 1.6f, 3.2f, 1.55f)
                           : opening(u, p.y, 1.96f, 1.52f, 3.2f, 1.48f) ||
                                 opening(u, p.y, 5.65f, 1.52f, 3.2f, 1.48f);
    const vec3 tubes = rear ? pier(std::abs(u), p.y, 3.25f) + pier(std::abs(u), p.y, 7.18f)
                            : pier(u, p.y, 3.805f) + pier(u, p.y, 7.47f);
    return open ? .82f * outdoors(d) + .1f * lit : lit + tubes;
}

[[nodiscard]] inline vec3 surface(vec3 p, vec3 d, int axis) {
    if (axis != 1)
        return wall(p, d, axis);
    if (d.y < 0)
        { // Dark verde and grey marble in squares, dim enough to keep polished metal contrasty.
        const bool dark = (int(std::floor(p.x / .62f)) + int(std::floor(p.z / .62f))) % 2 != 0;
        return (dark ? vec3(.014f, .036f, .032f) : vec3(.105f, .100f, .092f)) * received(p, {0, 1, 0});
    }
    vec3 roof = vec3(.030f, .050f, .066f) * received(p, {0, -1, 0});
    if (p.z > 5.55f && p.z < 7.37f)
        roof += vec3(.012f, .06f, .16f); // Skylights over the platform bay.
    return roof;
}

// Radiance arriving at a position inside the hall from a unit direction.
[[nodiscard]] inline vec3 radiance(vec3 from, vec3 d) {
    float nearest = std::numeric_limits<float>::max();
    int axis = 1;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-6f)
            continue;
        const float t = ((d[i] < 0 ? lower[i] : upper[i]) - from[i]) / d[i];
        if (t < nearest) {
            nearest = t;
            axis = i;
        }
    }
    vec3 colour = surface(from + d * nearest, d, axis);

    // Booking counter, entered from outside.
    float enter = 0, leave = nearest;
    int face = -1;
    for (int i = 0; i < 3 && enter <= leave; ++i) {
        if (std::abs(d[i]) < 1e-6f) {
            if (from[i] < counterLower[i] || from[i] > counterUpper[i])
                leave = -1;
            continue;
        }
        const float a = (counterLower[i] - from[i]) / d[i], b = (counterUpper[i] - from[i]) / d[i];
        if (std::min(a, b) > enter) {
            enter = std::min(a, b);
            face = i;
        }
        leave = std::min(leave, std::max(a, b));
    }
    // Inside the front wall, a warm row of bulbs under the sign.
    if (axis == 2 && d.z < 0) {
        const vec3 p = from + d * nearest;
        if (std::abs(p.x) < 2.1f && std::abs(p.y - 2.55f) < .045f)
            colour = vec3(6.5f, 3.6f, 1.35f);
    }
    if (face >= 0 && enter <= leave) {
        vec3 normal(0);
        normal[face] = d[face] < 0 ? 1.f : -1.f;
        const vec3 paint = face == 1 ? vec3(.115f, .044f, .019f) : vec3(.020f, .055f, .050f); // Walnut on enamel.
        nearest = enter;
        colour = paint * received(from + d * enter, normal);
    }

    for (const auto& lamp : lamps) {
        const vec3 to = from - lamp.position;
        const float b = glm::dot(to, d), root = b * b - glm::dot(to, to) + lamp.radius * lamp.radius;
        if (root <= 0)
            continue;
        const float t = -b - std::sqrt(root);
        if (t > 0 && t < nearest) {
            nearest = t;
            colour = lamp.glass;
        }
    }
    return colour;
}
} // namespace detail

// A 256 x 192 RGBA16F atlas, 384 KiB. Polished brass shows lamps and windows in it.
[[nodiscard]] inline raysynapse::materials::Environment bake() {
    return raysynapse::materials::captureEnvironment(detail::centre, detail::radiance, 256, 128, 64, 48);
}

// The fade ends at the outer face of the hall, before the open platform. The
// irradiance positions stand clear of the counter and every lamp.
[[nodiscard]] inline raysynapse::materials::Probes volume() {
    return raysynapse::materials::bakeProbes(
        {.lower = detail::lower, .upper = detail::upper, .center = detail::centre, .fade = .35f, .inset = .9f},
        detail::radiance, 2048);
}
} // namespace night_probe
