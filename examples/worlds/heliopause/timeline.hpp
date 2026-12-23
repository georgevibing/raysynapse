// SPDX-License-Identifier: MIT
// When things happen in Heliopause and where the camera is. Everything is a function of the time t
// in seconds, and t = 18 is the same as t = 0.
#pragma once
#include "../world.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace heliopause {
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;
constexpr float pi = glm::pi<float>();
constexpr float loop = float(worlds::loop);
constexpr vec3 gate{0, 9, 0};  // Middle of the ring, which stands in the plane z = 0.
constexpr float railRadius = 10.24f;
constexpr float axis = .369f;   // The sun stands behind the ring at this angle from -z, towards -x.

inline float smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
  return t * t * (3 - 2 * t);
}

struct Beat {
  float t = 0;
  float charge = 0;   // The rail draws power, 0 to 1.
  float apart = 0;    // From the middle of the sun to that of the disc, in radii of the sun.
  float total = 0;    // How dark the land is while the disc covers the sun, 0 to 1.
  float open = 0;     // How far the way to the other side is open, 0 to 1.
  float cold = 0;     // The rail and the lamps burn blue-white, 0 to 1.
  float burst = 0;    // The flash when the way opens and a smaller one when it closes.
  float wave = -1;    // Radius of the dust wave from the gate in metres. Below 0 there is none.
  float swell = 0;    // Strength of that wave, 0 to 1.
  float drive = 0;    // Turn of the drive ring in radians.
  vec3 sun{0, 0, -1}; // Towards the sun.
  vec3 moon{0, 0, -1};
  float sunRadius = .0122f, moonRadius = .0128f; // Angles in radians.
};

// The drive makes a quarter turn in one loop: six of its 24 sectors, which repeat after six.
inline float gearbox(float t) { return (t / loop * 1.5f + 4.5f * smooth(3.f, 11.2f, t)) / 6 * (pi / 2); }

// The light on the land comes from a little higher than the sun seems to stand. See RISE in light.slang.
constexpr float rise = .17f;

inline vec3 heading(float azimuth, float height) {
  return {-std::sin(azimuth) * std::cos(height), std::sin(height), -std::cos(azimuth) * std::cos(height)};
}

inline Beat beat(double time) {
  Beat b;
  b.t = float(std::fmod(std::fmod(time, worlds::loop) + worlds::loop, worlds::loop));
  const float t = b.t;
  b.charge = smooth(2.4f, 6.6f, t) * (1 - smooth(12.9f, 14.4f, t));
  b.total = smooth(4.6f, 7.9f, t) * (1 - smooth(13.0f, 14.7f, t));
  b.open = smooth(8.0f, 8.6f, t) * (1 - smooth(13.05f, 13.6f, t));
  b.cold = smooth(7.0f, 8.1f, t) * (1 - smooth(13.1f, 13.9f, t));
  const auto flash = [t](float at) { return smooth(at - .3f, at, t) * std::exp(-std::max(t - at, 0.f) * 2.2f); };
  b.burst = flash(8.3f) + .5f * flash(13.5f);
  // A wave of dust runs out when the way opens and a weaker one when it closes.
  const bool second = t > 13.4f;
  const float d = t - (second ? 13.4f : 8.1f);
  if (d > 0 && d < 6) {
    b.wave = 6 + 21 * d + 1.2f * d * d;
    b.swell = second ? .5f * smooth(0, .3f, d) * (1 - smooth(1.2f, 2.4f, d)) : smooth(0, .4f, d) * (1 - smooth(2.6f, 5.2f, d));
  }
  b.drive = gearbox(t);
  // The sun climbs a little until it stands in the middle of the ring, then sinks back.
  const float climb = smooth(1.5f, 8.2f, t) * (1 - smooth(10.8f, 17.2f, t));
  const float height = .050f + .038f * climb;
  b.sun = heading(axis, height);
  b.sunRadius = .0118f + .0072f * climb;
  b.moonRadius = b.sunRadius * 1.045f;
  // How far the disc stands from the sun, in radii of the sun. It touches the sun at time 0,
  // enters from the upper right, covers it, leaves at the lower left and comes round unseen.
  float apart = 0;
  if (t < 7.9f)
    apart = 1.8f * std::pow(1 - t / 7.9f, 1.2f);
  else if (t > 15) {
    const float left = loop - t;
    apart = 1.8f + .273f * left + .49f * left * left;
  } else if (t > 13.6f)
    apart = -7 * std::pow((t - 13.6f) / 1.4f, 1.6f);
  b.apart = apart;
  b.moon = heading(axis - .62f * apart * b.sunRadius, height + .78f * apart * b.sunRadius);
  return b;
}

inline worlds::Pose route(double time, float aspect) {
  const float phase = float(time) * pi / 9, wave = std::sin(phase);
  const float cycle = .5f - .5f * std::cos(phase), reach = smooth(0, 1, cycle);
  const float radius = 81 + 5.3f * wave - 36 * reach;
  // The route passes the line from the sun through the ring when the disc covers the sun.
  const float orbit = .373f + .232f * wave * (1 - reach) - .004f * cycle;
  const float altitude = 6 - 1.15f * wave - .9f * reach;
  const vec3 eye(radius * std::sin(orbit), altitude, radius * std::cos(orbit));
  const float framing = std::clamp((aspect - 1) / .78f, 0.f, 1.f);
  const float fov = std::max(glm::radians(35.2f + 5.4f * cycle), 2 * std::atan(.39f / aspect));
  const float look = orbit + .199f * framing * (1 - .95f * cycle);
  const vec3 target(eye.x - radius * std::sin(look), glm::mix(8.15f, 8.82f, cycle), eye.z - radius * std::cos(look));
  return {eye, target, glm::degrees(fov), 8};
}

// Closer looks for the film: at the drive while it couples, and over a dune towards the gate.
inline worlds::Pose shot(double time, float aspect, std::string_view name) {
  const float t = float(time);
  if (name.empty())
    return route(time, aspect);
  if (name == "clutch") {
    const float a = (t - 5) * .19f;
    return {{-15.98f + 10 * a, 16.7f + 7.6f * a, 8.8f}, {-10.5f + 6 * a, 17.3f + 8.3f * a, 1}, 46, 4};
  }
  if (name == "dune") {
    const float z = 41 - 5.7f * t;
    return {{20 - 3.18f * t, 3.1f + .85f * t, z}, {0, 9, 0}, 49, 6};
  }
  throw std::invalid_argument("Heliopause has no camera named " + std::string(name) + ". Use clutch or dune");
}
} // namespace heliopause
