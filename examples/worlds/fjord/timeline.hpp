// SPDX-License-Identifier: MIT
// What moves in the fjord and when. Everything is a function of the time t from 0 to 18 seconds, and t = 18 is t = 0.
// Metres, y = 0 is the calm water, the camera starts near the origin and looks along -z.
#pragma once
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <initializer_list>

namespace meridian {
using glm::vec2, glm::vec3, glm::vec4, glm::mat3, glm::mat4, glm::quat;
constexpr float tau = 6.2831853f, loop = float(worlds::loop);

// The shortest way from b to a on the loop, from -9 to 9 seconds.
inline float since(float a, float b) { return a - b - loop * std::floor((a - b) / loop + .5f); }
inline float smooth(float a, float b, float x) {
  const float k = std::clamp((x - a) / (b - a), 0.f, 1.f);
  return k * k * (3 - 2 * k);
}

// A closed curve through N keys with a steady second derivative. Keys are times in the loop, in order.
template <class T, std::size_t N> class Curve {
  std::array<float, N> at{};
  std::array<T, N> value{}, bend{};

public:
  struct Key {
    float t;
    T v;
  };
  explicit Curve(const std::array<Key, N> &keys) {
    for (std::size_t i = 0; i < N; ++i)
      at[i] = keys[i].t, value[i] = keys[i].v, bend[i] = T(0);
    // Gauss and Seidel on the cyclic spline equations. They are diagonally dominant, so this settles fast.
    for (int pass = 0; pass < 60; ++pass)
      for (std::size_t i = 0; i < N; ++i) {
        const std::size_t a = (i + N - 1) % N, b = (i + 1) % N;
        const float h = gap(a), k = gap(i);
        bend[i] = (6.f * ((value[b] - value[i]) / k - (value[i] - value[a]) / h) - h * bend[a] - k * bend[b]) / (2 * (h + k));
      }
  }
  [[nodiscard]] float gap(std::size_t i) const { return i + 1 < N ? at[i + 1] - at[i] : at[0] + loop - at[i]; }
  [[nodiscard]] T operator()(float t) const {
    t -= loop * std::floor((t - at[0]) / loop);
    std::size_t i = N - 1;
    while (i > 0 && at[i] > t)
      --i;
    const float h = gap(i), b = (t - at[i]) / h, a = 1 - b;
    const std::size_t j = (i + 1) % N;
    return a * value[i] + b * value[j] + ((a * a * a - a) * bend[i] + (b * b * b - b) * bend[j]) * (h * h / 6);
  }
};
template <class T, std::size_t N> Curve(const std::array<T, N> &) -> Curve<T, N>;

// ---- The leap -------------------------------------------------------------------------------------------
// Numbers of real leaps: Segre et al. 2020, eLife 9:e51760. A humpback leaves the water with up to 8.9 m/s at 14 to 82
// degrees. A body that loses buoyancy as it comes out follows x'' = -g x / L.
struct Leap {
  static constexpr float length = 14, exit = 6.62f, speed = 8.45f, top = 8.5f, slap = 9.72f;
};

// Where the whale is. The model looks along +x, its back is +y and its left side is -z. The origin lies 6.2 m behind the jaw.
struct Whale {
  vec3 at{0};
  float heading = 0, pitch = 0, roll = 0; // Radians. Heading 0 looks along -z, positive turns to the right.
  [[nodiscard]] mat4 place() const {
    return glm::translate(mat4(1), at) * glm::rotate(mat4(1), tau / 4 - heading, vec3(0, 1, 0)) *
           glm::rotate(mat4(1), pitch, vec3(0, 0, 1)) * glm::rotate(mat4(1), roll, vec3(1, 0, 0));
  }
  [[nodiscard]] vec3 forward() const {
    return {std::sin(heading) * std::cos(pitch), std::sin(pitch), -std::cos(heading) * std::cos(pitch)};
  }
};

// How much of the body has left the water at time t of the leap, along the body.
inline float emerged(float t) {
  const float s = t - Leap::exit, w = std::sqrt(9.81f / Leap::length);
  if (s < 0)
    return Leap::speed * s;
  const float rise = Leap::speed / w * std::sin(std::min(w * s, tau / 4));
  return rise;
}

inline Whale whale(float t) {
  t -= loop * std::floor(t / loop);
  Whale w;
  // The leap: the body crosses the water at a point that moves on slowly while it turns over that point.
  static const Curve<vec4, 9> turn(std::array<Curve<vec4, 9>::Key, 9>{{
      // time, {pitch, heading, roll in degrees, how far the crossing point has moved}
      {0.f, {-84, -8, 0, 0}},
      {2.6f, {-30, -40, 0, 0}},
      {5.2f, {35, -72, 0, 0}},
      {6.62f, {61, -76, -6, 0}},
      {7.6f, {57, -76, 0, 1.1f}},
      {8.42f, {45, -76, 10, 2.1f}},
      {9.1f, {27, -76, 28, 3.2f}},
      {9.72f, {8, -76, 44, 4.2f}},
      {11.f, {-6, -60, 50, 6.0f}},
  }});
  static const Curve<vec3, 13> swim(std::array<Curve<vec3, 13>::Key, 13>{{
      {0.f, {12.6f, -5.35f, -43.f}},
      {1.f, {12.7f, -8.6f, -43.3f}},
      {2.f, {12.8f, -12.4f, -43.6f}},
      {4.2f, {12.f, -17.f, -34.f}},
      {5.6f, {9.4f, -11.5f, -25.6f}},
      {11.f, {-1.8f, -3.6f, -22.6f}},
      {12.6f, {2.f, -3.2f, -26.6f}},
      {13.4f, {4.1f, -1.5f, -29.6f}},
      {14.f, {5.8f, -.80f, -32.2f}},
      {14.8f, {7.8f, -1.02f, -35.2f}},
      {15.6f, {9.6f, -1.55f, -38.2f}},
      {16.4f, {11.2f, -2.7f, -40.8f}},
      {17.2f, {12.2f, -4.2f, -42.4f}},
  }});
  static const Curve<vec3, 12> hold(std::array<Curve<vec3, 12>::Key, 12>{{
      // Away from the leap: pitch, heading, roll in degrees.
      {0.f, {-83, 26, 0}},
      {1.f, {-86, 24, 0}},
      {2.4f, {-70, 0, 0}},
      {4.f, {40, -50, 0}},
      {11.5f, {-6, 10, 40}},
      {12.8f, {9, 32, 6}},
      {13.6f, {7, 33, 0}},
      {14.2f, {1, 33, 0}},
      {15.f, {-10, 32, 0}},
      {15.8f, {-29, 31, 0}},
      {16.6f, {-55, 29, 0}},
      {17.4f, {-75, 27, 0}},
  }});
  const vec4 a = turn(t);
  const vec3 b = hold(t);
  const float in = smooth(5.6f, 6.4f, t) * (1 - smooth(9.9f, 11.2f, t));
  const auto deg = [](float d) { return d * tau / 360; };
  Whale leap = w;
  leap.pitch = deg(a.x), leap.heading = deg(a.y), leap.roll = deg(a.z);
  const vec3 way(std::sin(leap.heading), 0, -std::cos(leap.heading));
  const vec3 cross = vec3(5.4f, 0, -22.4f) + way * a.w;
  leap.at = cross + leap.forward() * (emerged(std::min(t, Leap::slap)) - 6.2f);
  leap.at.y -= 2.6f * smooth(9.85f, 11.3f, t);
  w.at = glm::mix(swim(t), leap.at, in);
  w.pitch = glm::mix(deg(b.x), leap.pitch, in);
  w.heading = glm::mix(deg(b.y), leap.heading, in);
  w.roll = glm::mix(deg(b.z), leap.roll, in);
  return w;
}

// ---- The camera -----------------------------------------------------------------------------------------
inline worlds::Pose route(float t, float aspect) {
  static const Curve<vec4, 7> eye(std::array<Curve<vec4, 7>::Key, 7>{{
      // Position and field of view.
      {0.f, {0, 2.2f, 0, 50}},
      {3.f, {.3f, 2.0f, -2.6f, 50}},
      {6.f, {1.0f, 1.55f, -8.0f, 50}},
      {8.4f, {1.2f, 1.45f, -10.6f, 50}},
      {10.6f, {1.0f, 2.3f, -10.4f, 50}},
      {13.2f, {.6f, 3.4f, -7.2f, 50}},
      {16.f, {.1f, 2.7f, -1.9f, 50}},
  }});
  static const Curve<vec2, 7> look(std::array<Curve<vec2, 7>::Key, 7>{{
      // Degrees to the right and up.
      {0.f, {0, 5.1f}},
      {3.f, {3.5f, 4.6f}},
      {6.f, {4.f, 5.5f}},
      {8.4f, {0.f, 7.2f}},
      {10.f, {-3.f, 5.2f}},
      {13.f, {3.f, 3.2f}},
      {16.f, {3.f, 4.4f}},
  }});
  const vec4 e = eye(t);
  const vec2 l = look(t) * (tau / 360);
  const float narrow = std::clamp((1.72f - aspect) / 1.05f, 0.f, 1.f);
  const vec3 way(std::sin(l.x) * std::cos(l.y), std::sin(l.y), -std::cos(l.x) * std::cos(l.y));
  return {vec3(e), vec3(e) + way * 20.f, e.w + 14 * narrow, 6};
}
// Close to the head while it rises, for the film: from 6.8 to 9 seconds.
inline worlds::Pose beside(float t, float aspect) {
  const mat4 at = whale(t).place();
  const vec3 head = vec3(at * vec4(4.2f, -.1f, 0, 1));
  const vec3 eye = head + vec3(-1.6f, -.4f, 5.2f);
  return {vec3(eye.x, std::max(eye.y, .7f), eye.z), head, 46 + 10 * std::clamp((1.72f - aspect) / 1.05f, 0.f, 1.f), 3};
}
// Eight views round a point over the middle of the inlet, for author/surroundings.py.
inline worlds::Pose around(int view) {
  const float a = tau / 4 * float(view % 4), up = view < 4 ? 0.f : 1.1f;
  const vec3 eye(2, 2, -12);
  return {eye, eye + vec3(std::sin(a) * std::cos(up), std::sin(up), -std::cos(a) * std::cos(up)), 90, 6};
}
// The whole leap from the snow beside the station.
inline worlds::Pose ashore(float t, float aspect) {
  const float a = tau * t / loop;
  return {vec3(-19.5f + .4f * std::sin(a), 4.6f, -20 + .4f * std::cos(a)), vec3(1, 3.6f, -24), 52 + 12 * std::clamp((1.72f - aspect) / 1.05f, 0.f, 1.f), 6};
}
} // namespace meridian
