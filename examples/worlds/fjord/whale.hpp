// SPDX-License-Identifier: MIT
// The whale: how its body bends along the way that timeline.hpp gives it.
#pragma once
#include "timeline.hpp"

#include <raysynapse/stage/stage.hpp>

#include <stdexcept>
#include <string>
#include <vector>

namespace meridian {
using namespace raysynapse;

// Angles in degrees. A positive arch bends the back into a hill, a negative one lifts head and tail.
struct Limbs {
  float arch, head, jaw, flukes, stroke;
  struct Flipper {
    float sweep, lift, twist; // Back along the body, up, and round its own length with the front edge up.
  } left, right;
};

inline Limbs limbs(float t) {
  using A = Curve<vec4, 14>;
  static const A spine(std::array<A::Key, 14>{{
      // Arch of each joint, head, tips of the flukes, strength of the stroke.
      {0.f, {-1.5f, 0, -13, 0}},
      {1.f, {-1, 0, -9, .1f}},
      {3.4f, {0, 0, 0, .7f}},
      {5.4f, {0, 0, 0, 1}},
      {6.6f, {-2, 2, 4, .8f}},
      {7.6f, {-3.4f, 4, 6, .25f}},
      {8.4f, {-3.0f, 5, 2, .15f}},
      {9.3f, {1.2f, 1, -5, .1f}},
      {10.2f, {3.f, -2, -6, .1f}},
      {12.4f, {0, 0, 0, .55f}},
      {14.f, {1.5f, -2, 0, .35f}},
      {15.2f, {7.5f, -4, 4, .1f}},
      {16.2f, {11.5f, -5, 9, 0}},
      {17.2f, {5.f, -2, 4, 0}},
  }});
  using F = Curve<vec3, 10>;
  static const F left(std::array<F::Key, 10>{{
      {0.f, {30, -14, 0}},
      {3.f, {26, -10, 4}},
      {5.8f, {46, -18, 0}},
      {6.8f, {38, -22, 2}},
      {7.6f, {-10, -40, 10}},
      {8.4f, {-46, -46, 14}},
      {9.2f, {-20, -20, 8}},
      {9.9f, {8, 16, 0}},
      {11.4f, {30, -4, 0}},
      {14.5f, {28, -12, 0}},
  }});
  static const F right(std::array<F::Key, 10>{{
      {0.f, {30, -14, 0}},
      {3.f, {26, -10, 4}},
      {5.8f, {46, -18, 0}},
      {6.9f, {36, 6, 0}},
      {7.7f, {0, 62, 0}},
      {8.4f, {-36, 102, 0}},
      {9.3f, {16, 50, 0}},
      {10.1f, {34, 8, 0}},
      {11.6f, {32, -6, 0}},
      {14.5f, {28, -12, 0}},
  }});
  const vec4 a = spine(t);
  const vec3 l = left(t), r = right(t);
  return {a.x, a.y, 1.2f + 1.5f * smooth(6.6f, 7.4f, t) * (1 - smooth(8.8f, 9.8f, t)), a.z, a.w, {l.x, l.y, l.z}, {r.x, r.y, r.z}};
}

class Body {
  std::vector<animation::Transform> rest, now;
  struct Joints {
    int head, jaw, loin, tail[4], fluke, tip[2][2], flipper[2][3];
  } at{};

public:
  explicit Body(const animation::Rig *rig) {
    if (!rig)
      throw std::runtime_error("whale.glb has no skeleton. Run author/whale.py again");
    for (const auto &b : rig->bones)
      rest.push_back(b.rest);
    now = rest;
    const auto find = [&](const std::string &name) {
      const int i = rig->bone(name);
      if (i < 0)
        throw std::runtime_error("whale.glb has no joint " + name + ". Run author/whale.py again");
      return i;
    };
    at.head = find("Head"), at.jaw = find("Jaw"), at.loin = find("Loin"), at.fluke = find("Fluke");
    for (int i = 0; i < 4; ++i)
      at.tail[i] = find("Tail" + std::to_string(i + 1));
    for (int side = 0; side < 2; ++side) {
      const std::string tag = side ? "R" : "L";
      for (int i = 0; i < 2; ++i)
        at.tip[side][i] = find("Fluke" + tag + std::to_string(i + 1));
      for (int i = 0; i < 3; ++i)
        at.flipper[side][i] = find("Flipper" + tag + std::to_string(i + 1));
    }
  }

  // The pose at time t. The joints turn along the axes of the model: x forward, y up, -z to its left.
  [[nodiscard]] std::span<const animation::Transform> pose(float t) {
    const auto deg = [](float d) { return d * tau / 360; };
    const auto turn = [&](int joint, float angle, vec3 axis) {
      now[std::size_t(joint)].rotation = glm::angleAxis(deg(angle), glm::normalize(axis));
    };
    const Limbs p = limbs(t), before = limbs(t - .12f);
    const vec3 across(0, 0, 1), up(0, 1, 0), along(1, 0, 0);
    // The stroke of the tail runs from the loin to the flukes, half a turn a second.
    const auto wave = [&](float late) { return p.stroke * std::sin(tau * (t * .5f) - late); };
    turn(at.head, p.head - .5f * p.arch - 1.5f * wave(-.8f), across);
    turn(at.jaw, -p.jaw, across);
    turn(at.loin, .8f * p.arch + 2.5f * wave(.2f), across);
    for (int i = 0; i < 4; ++i)
      turn(at.tail[i], p.arch * (i < 3 ? 1.f : .8f) + (4.f + 1.3f * float(i)) * wave(.7f + .5f * float(i)), across);
    turn(at.fluke, .5f * p.arch + 13 * wave(3.1f), across);
    for (int side = 0; side < 2; ++side) {
      const float s = side ? -1.f : 1.f;
      // The tips bend after the stroke. The flippers bend against their own movement.
      turn(at.tip[side][0], s * (.4f * p.flukes + 5 * wave(3.6f)), along);
      turn(at.tip[side][1], s * (.8f * p.flukes + 9 * wave(4.0f)), along);
      const auto &f = side ? p.right : p.left, &g = side ? before.right : before.left;
      const vec3 span = glm::normalize(vec3(-.30f, -.31f, -s * .90f));
      now[std::size_t(at.flipper[side][0])].rotation = glm::angleAxis(deg(s * f.sweep), up) * glm::angleAxis(deg(s * f.lift), along) *
                                                       glm::angleAxis(deg(-s * f.twist), span);
      const float lag = std::clamp((f.lift - g.lift) * -1.1f, -16.f, 16.f), drag = std::clamp((f.sweep - g.sweep) * -.7f, -12.f, 12.f);
      for (int i = 1; i < 3; ++i)
        now[std::size_t(at.flipper[side][i])].rotation =
            glm::angleAxis(deg(s * (drag * .5f + 2)), up) * glm::angleAxis(deg(s * (lag * (i == 1 ? .6f : 1.f) - 2)), along);
    }
    return now;
  }
};
} // namespace meridian
