// SPDX-License-Identifier: MIT
// How the choir moves. Everything is a function of the time in the 18 second loop.
#pragma once
#include "world.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace choir {
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;
constexpr float tau = glm::two_pi<float>();
constexpr float turn = tau / float(worlds::loop); // One turn of the loop in radians a second.

inline float step(float a, float b, float t) { return glm::smoothstep(a, b, t); }
// From 0 to 1 and back again.
inline float hold(float t, float up0, float up1, float down0, float down1) { return step(up0, up1, t) * (1 - step(down0, down1, t)); }

constexpr float grown = 1.35f; // Size of the planetarium against its model.

struct Moment {
  float t, angle;  // Seconds, and the same as an angle.
  float lift;      // The planetarium: 0 half drowned, 1 at its highest.
  float open;      // Its rings: 0 folded, 1 spread.
  float charge;    // Light in the planet.
  float eclipse;   // Daylight that fades from the windows.
  float toll;      // The stroke that sends the wave.
  float height;    // Added to the height of the planetarium.
  explicit Moment(double time)
      : t(float(time)), angle(float(time) * turn), lift(hold(t, 2.6f, 7.5f, 12.6f, 17.2f)), open(hold(t, 4.1f, 8.6f, 12.2f, 16.4f)),
        charge(hold(t, 5.8f, 9.6f, 10.4f, 14.4f)), eclipse(hold(t, 4.1f, 6.8f, 12.6f, 16.4f)),
        toll(std::exp(-square((t - 9.72f) / .38f)) + .3f * std::exp(-square((t - 10.2f) / 1.1f))),
        height(grown * (-2.05f + 2.05f * lift + .05f * std::sin(3 * angle) * (1 - lift))) {}

private:
  static float square(float v) { return v * v; }
};

constexpr vec3 heart{0, 4.3f * grown, 0}; // Centre of the planet above its foot.
constexpr vec3 orreryPlace{0, 0, 12}; // Its place in the church.

// The three rings turn inside each other, like the frame of a compass.
inline std::array<mat4, 3> rings(const Moment &m) {
  const mat4 base = glm::scale(glm::translate(mat4(1), orreryPlace + heart + vec3(0, m.height, 0)), vec3(grown));
  const float o = m.open;
  const vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
  const auto spin = [](float a, vec3 axis) { return glm::rotate(mat4(1), a, axis); };
  const mat4 outer = base * spin(-.32f, y) * spin(.58f + .14f * o + .05f * std::sin(m.angle), x);
  const mat4 middle = outer * spin(glm::half_pi<float>(), y) * spin(.03f - .95f * o - .06f * std::sin(m.angle * 2), x);
  const mat4 inner = middle * spin(glm::half_pi<float>(), y) * spin(-.03f - .60f * o + .08f * std::sin(m.angle + 1), x);
  return {outer * spin(0, z), middle, inner};
}

struct Swing { float side, along; };
// Lanterns sway a little in the draught, and widely after the stroke.
inline Swing sway(const Moment &m, unsigned lantern, vec3 at) {
  const float own = float(lantern) * 2.39f;
  float a = .012f * std::sin(6 * m.angle + own), b = .010f * std::sin(5 * m.angle + own * 1.7f);
  const float late = m.t - 9.72f - glm::length(vec2(at.x, at.z - orreryPlace.z)) / 7.5f;
  if (late > 0) {
    const float kick = .10f * std::exp(-late * .55f) * (1 - std::exp(-late * 3.f)) * (1 - step(16, 18, m.t));
    const float away = at.z > orreryPlace.z ? 1.f : -1.f;
    b += away * kick * std::sin(late * 2.05f);
    a += (at.x > 0 ? .5f : -.5f) * kick * std::sin(late * 2.05f);
  }
  return {a, b};
}
inline float flicker(const Moment &m, unsigned lantern) {
  const float own = float(lantern) * 1.913f;
  return 1 + .07f * std::sin(17 * m.angle + own * 3) + .05f * std::sin(29 * m.angle + own * 7) + .04f * std::sin(43 * m.angle + own);
}

inline worlds::Pose route(float t, float aspect) {
  const float a = t * turn, c = std::cos(a), s = std::sin(a);
  const float dolly = (1 - c) / 2, crane = dolly * dolly;
  const float narrow = std::clamp((1.72f - aspect) / 1.05f, 0.f, 1.f), rest = 1 - dolly;
  return {{(2.78f - 4.95f * dolly - .56f * s) * (1 - .23f * narrow * crane), .95f + 1.95f * dolly + 2.30f * crane - .40f * s,
           44.86f - 18.0f * dolly - .63f * s - .50f * crane + .69f * narrow * crane},
          {-8.85f * (1 - narrow) * rest * rest - .39f * crane * narrow, 5.05f - .55f * dolly, 12},
          51.2f + 4.12f * crane + 17 * narrow, 4.25f};
}
} // namespace choir
