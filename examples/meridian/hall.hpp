// SPDX-License-Identifier: MIT
// The light inside the hall. A plain copy of the room, its lamps and its two doorways feeds the
// engine's probe bakers, so that polished stone and brass show warm walls instead of open sky.
#pragma once
#include "scenery.hpp"

#include <raysynapse/materials/probes.hpp>

namespace meridian {
struct HallLight {
  materials::Environment atlas; // The same size as the sky's.
  materials::Probes probes;
};

namespace room {
inline constexpr vec3 lower{-8.2f, hall, -16.4f}, upper{8.2f, 7.5f, -.55f}, middle{0, 2.1f, -6.2f};

// Which part of the picture a ray sees: distance to the box and the axis of the wall it meets.
inline std::pair<float, int> leave(vec3 from, vec3 d) {
  std::pair<float, int> hit{1e9f, 1};
  for (int i = 0; i < 3; ++i)
    if (std::abs(d[i]) > 1e-6f)
      if (const float t = ((d[i] < 0 ? lower[i] : upper[i]) - from[i]) / d[i]; t < hit.first)
        hit = {t, i};
  return hit;
}
// The rows of columns stand at 5.38 m from the axis.
inline float column(vec3 from, vec3 d) {
  const float a = d.x * d.x + d.z * d.z;
  float nearest = 1e9f;
  for (int k = 0; k < 12 && a > 1e-6f; ++k) {
    const vec2 to(from.x - (k % 2 ? 5.38f : -5.38f), from.z + 1.13f + 2.85f * float(k / 2));
    const float b = to.x * d.x + to.y * d.z, root = b * b - a * (glm::dot(to, to) - .1225f);
    if (root > 0 && b < 0)
      nearest = std::min(nearest, (-b - std::sqrt(root)) / a);
  }
  return nearest;
}
} // namespace room

// lamps are the level's own, sky the panorama that lights the game outside.
inline HallLight bakeHall(const Panorama &sky, std::span<const render::lights::Light> lamps) {
  const auto received = [&](vec3 p, vec3 n) { // Radiance of a white wall.
    vec3 sum(.012f, .009f, .007f);
    for (const auto &lamp : lamps) {
      const vec3 to = lamp.position - p;
      const float d2 = std::max(.25f, glm::dot(to, to));
      if (lamp.position.z < 0 && lamp.position.z > -16.5f)
        sum += lamp.intensity * std::max(0.f, glm::dot(n, to)) / (d2 * std::sqrt(d2) * glm::pi<float>());
    }
    return sum;
  };
  const auto radiance = [&](vec3 from, vec3 d) {
    const auto [wall, axis] = room::leave(from, d);
    const float shaft = room::column(from, d);
    if (shaft < wall) {
      const vec3 p = from + d * shaft;
      return vec3(.50f, .42f, .31f) * received(p, glm::normalize(vec3(-d.x, 0, -d.z)));
    }
    const vec3 p = from + d * wall;
    vec3 n(0);
    n[axis] = d[axis] < 0 ? 1.f : -1.f;
    if (axis == 1)
      return (d.y < 0 ? vec3(.034f, .034f, .036f) : vec3(.022f, .026f, .025f)) * received(p, n);
    if (axis == 2) {
      const bool front = d.z > 0;
      const float x = std::abs(p.x), y = p.y - hall;
      const bool open = front ? x < 1.72f && y < 3.5f + std::sqrt(std::max(0.f, 2.95f - x * x)) : x < 1.95f && y < 2.55f;
      if (open) // Sunlit stone below, sky above.
        return d.y < -.02f ? vec3(.24f, .17f, .105f) : sky.at(d);
      const vec3 paint = !front && x > 3.4f && x < 7 && y > 1.1f && y < 6.2f ? vec3(.30f, .035f, .02f) : vec3(.42f, .35f, .26f);
      return paint * received(p, n);
    }
    const float bay = std::abs(std::remainder(p.z + 1.55f, 2.75f));
    const vec3 paint = p.y < .85f ? vec3(.03f) : bay < .88f && p.y > 1.5f && p.y < 6.2f ? vec3(.30f, .035f, .02f) : vec3(.10f, .13f, .11f);
    return paint * received(p, n);
  };
  return {materials::captureEnvironment(room::middle, radiance, 128, 64, 64, 64),
          materials::bakeProbes({.lower = room::lower, .upper = room::upper, .center = room::middle, .fade = .45f, .inset = 1.f}, radiance)};
}
} // namespace meridian
