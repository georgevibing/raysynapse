// SPDX-License-Identifier: MIT
// The water as a mesh, its movement for things that float, and the shapes of the sky.
#pragma once
#include "timeline.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <vector>

namespace meridian {
using namespace raysynapse;

// The same numbers as in shaders/waves.slang.
constexpr std::array<vec4, 6> swells{{{.28f, .96f, 4, .050f}, {-.35f, .94f, 6, .036f}, {.62f, .78f, 8, .026f},
                                      {-.10f, .99f, 11, .017f}, {.81f, .59f, 14, .011f}, {-.64f, .77f, 17, .008f}}};
inline vec3 swell(vec2 p, float t) {
  vec3 o(0);
  for (std::size_t i = 0; i < swells.size(); ++i) {
    const vec4 s = swells[i];
    const float w = s.z * tau / loop, k = w * w / 9.81f, a = (s.x * p.x + s.y * p.y) * k - w * t + float(i) * 1.7f;
    o += vec3(s.x * k * std::cos(a), std::sin(a), s.y * k * std::cos(a)) * s.w;
  }
  return o;
}

// Rings round the camera's way, fine where the whale leaps and coarse far out and behind.
inline render::Geometry waterGrid(unsigned around) {
  render::Geometry g;
  const vec3 middle(2, 0, -8);
  g.vertices.push_back({middle, {0, 1, 0}, {0, 0}, {1, 0, 0, 1}, vec4(1)});
  unsigned out = 0;
  for (float r = .6f; r < 1600; r += r < 8 ? r * .06f : r < 36 ? .38f : r < 160 ? (r - 28) * .055f : r * .25f, ++out) // Far out it is flat.
    for (unsigned i = 0; i < around; ++i) {
      const float q = 2 * float(i) / float(around) - 1, a = tau / 2 * (.38f * q + .62f * q * q * q);
      g.vertices.push_back({middle + vec3(std::sin(a), 0, -std::cos(a)) * r, {0, 1, 0}, {a, r}, {1, 0, 0, 1}, vec4(1)});
    }
  const auto at = [&](unsigned i, unsigned j) { return 1 + j * around + i % around; };
  for (unsigned i = 0; i < around; ++i)
    g.indices.insert(g.indices.end(), {0u, at(i + 1, 0), at(i, 0)});
  for (unsigned j = 0; j + 1 < out; ++j)
    for (unsigned i = 0; i < around; ++i)
      g.indices.insert(g.indices.end(), {at(i, j), at(i + 1, j + 1), at(i, j + 1), at(i, j), at(i + 1, j), at(i + 1, j + 1)});
  return g;
}

// One curtain of light. The foot follows points of azimuth and height in degrees, the rays stand up from it.
struct Fold {
  float azimuth, foot, top, strength;
};
inline render::Geometry curtain(std::span<const Fold> folds, float radius, unsigned steps, float start) {
  render::Geometry g;
  const auto way = [](float az, float el) {
    az *= tau / 360, el *= tau / 360;
    return vec3(std::sin(az) * std::cos(el), std::sin(el), -std::cos(az) * std::cos(el));
  };
  constexpr unsigned rows = 9;
  const auto n = unsigned(folds.size());
  const auto pick = [&](float x, auto member) {
    // Catmull and Rom through the folds.
    const int i = std::clamp(int(x), 0, int(n) - 2);
    const auto v = [&](int k) { return folds[std::size_t(std::clamp(k, 0, int(n) - 1))].*member; };
    const float t = x - float(i), a = v(i - 1), b = v(i), c = v(i + 1), d = v(i + 2);
    return b + .5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
  };
  float u = start;
  vec3 last(0);
  for (unsigned i = 0; i <= steps; ++i) {
    const float x = float(i) / float(steps) * float(n - 1);
    const float az = pick(x, &Fold::azimuth), low = pick(x, &Fold::foot), high = pick(x, &Fold::top);
    const float strength = std::clamp(pick(x, &Fold::strength), 0.f, 1.f);
    const vec3 foot = way(az, low);
    if (i)
      u += glm::length(foot - last) * .55f;
    last = foot;
    for (unsigned j = 0; j < rows; ++j) {
      const float h = std::pow(float(j) / float(rows - 1), 1.6f);
      const vec3 d = way(az + (high - low) * h * .10f, low + (high - low) * h);
      g.vertices.push_back({d * radius, -d, {u, h}, {glm::normalize(glm::cross(vec3(0, 1, 0), d)), 1}, {strength, 0, 0, 1}});
    }
  }
  for (unsigned i = 0; i < steps; ++i)
    for (unsigned j = 0; j + 1 < rows; ++j) {
      const unsigned a = i * rows + j, b = a + rows;
      g.indices.insert(g.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
    }
  return g;
}
} // namespace meridian
