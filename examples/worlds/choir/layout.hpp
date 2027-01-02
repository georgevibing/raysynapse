// SPDX-License-Identifier: MIT
// Where everything in the choir stands. The altar is at Z = 0, the nave runs to Z = 56, water at Y = 0.
#pragma once
#include "pieces.hpp"
#include "timeline.hpp"

#include <raysynapse/render/lights.hpp>

namespace choir {
constexpr float bay = 8, pierX = 5.55f, wallX = 5.2f, deep = -1.3f;
constexpr int bays = 7;
constexpr unsigned lanterns = 14;

inline float chance(unsigned n) { // From 0 to 1, always the same.
  n = (n ^ 61u) ^ (n >> 16);
  n *= 9u;
  n ^= n >> 4;
  n *= 0x27d4eb2du;
  n ^= n >> 15;
  return float(n & 0xffffu) / 65535.f;
}
// The baked light belongs to exactly this arrangement. Sines of libraries differ in the last bit, so they
// are taken in double precision and rounded, which gives the same number with every compiler.
inline float sine(float a) { return float(std::sin(double(a))); }
inline float cosine(float a) { return float(std::cos(double(a))); }
inline mat4 turned(float a, vec3 axis) { return mat4(glm::rotate(glm::dmat4(1), double(a), glm::dvec3(axis))); }
inline mat4 at(vec3 p, float turnY = 0, float size = 1) {
  return glm::translate(mat4(1), p) * turned(turnY, vec3(0, 1, 0)) * glm::scale(mat4(1), vec3(size));
}
inline mat4 mirror(float side) { return glm::scale(mat4(1), vec3(side, 1, 1)); }
inline mat4 tilt(vec3 p, float yaw, float pitch, float roll, float size = 1) {
  return glm::translate(mat4(1), p) * turned(yaw, vec3(0, 1, 0)) * turned(pitch, vec3(1, 0, 0)) *
         turned(roll, vec3(0, 0, 1)) * glm::scale(mat4(1), vec3(size));
}

// Top of the chain and place of the flame when it hangs straight.
inline vec3 lanternHook(unsigned i) { return {i % 2 ? 4.21f : -4.21f, 12.1f, bay * float(i / 2)}; }
inline float lanternDrop(unsigned i) { return 8.85f + .35f * (chance(i * 7 + 3) - .5f) - (i / 2 == 0 ? 1.2f : 0); }
inline mat4 lanternAt(unsigned i, const Moment &m) {
  const vec3 hook = lanternHook(i);
  const auto s = sway(m, i, hook);
  return glm::translate(mat4(1), hook) * glm::rotate(mat4(1), s.along, vec3(1, 0, 0)) * glm::rotate(mat4(1), s.side, vec3(0, 0, 1));
}

// Copies that stand still, in groups that are drawn and hidden together.
inline std::vector<std::vector<Place>> layout() {
  std::vector<std::vector<Place>> out;
  const auto group = [&]() -> std::vector<Place> & { return out.emplace_back(); };
  unsigned n = 100;
  // Compilers may work out the arguments of one call in any order. So a call takes one seed at most, and
  // more of them get names or stand in braces, where the order is fixed.
  const auto seed = [&] { return chance(n++); };
  struct Tumble {
    float size, roll, pitch, yaw;
  };
  const auto tumble = [&](float swing, float small, float more) { return Tumble{small + more * seed(), swing * (seed() - .5f), swing * (seed() - .5f), seed() * tau}; };
  constexpr float quarter = glm::half_pi<float>();
  for (int k = 0; k <= bays; ++k)
    for (const float side : {-1.f, 1.f}) {
      const float z = bay * float(k);
      auto &g = group();
      const vec3 foot(side * pierX, 0, z);
      g.push_back({"pier", at(foot, quarter * float(int(seed() * 4))), seed()});
      g.push_back({"shaft", at({0, 0, z}) * mirror(side), seed()});
      if (k <= 6) {
        // A figure looks across the nave and towards the west door.
        const float face = side * -.86f;
        const vec3 way(sine(face), 0, cosine(face));
        const mat4 stand = at(foot + way * .70f + vec3(0, 2.12f, 0), face, .80f);
        g.push_back({"niche", stand, seed()});
        static constexpr std::string_view figures[]{"statue0", "statue1", "statue2"};
        g.push_back({figures[(k * 2 + (side > 0) * 2 + k / 3) % 3], stand, seed()});
      }
      // Ivy climbs on most piers. The pieces show their leaves to -X and +Z.
      static constexpr std::string_view climbers[]{"ivy0", "ivy1", "ivy2"};
      const int kind = (k * 2 + (side > 0) + 1) % 4;
      if (kind < 3)
        g.push_back({climbers[kind], at(foot) * mirror(side) * turned(.35f * (seed() - .5f), vec3(0, 1, 0)), seed()});
      if (seed() > .35f) {
        const auto fern = seed() > .5f ? "fern0" : "fern1";
        const float size = .8f + .5f * seed(), facing = seed() * tau;
        g.push_back({fern, at(foot + vec3(-side * .70f, .30f, .62f), facing, size), seed()});
      }
      if (seed() > .5f) {
        const float size = .6f + .4f * seed(), facing = seed() * tau;
        g.push_back({"fern0", at(foot + vec3(side * .1f, .30f, .88f), facing, size), seed()});
      }
    }
  for (int k = 0; k < bays; ++k) {
    const float z = bay * (float(k) + .5f);
    group().push_back({k == 1 ? "broken" : "vault", at({0, 0, z}), seed()});
    for (const float side : {-1.f, 1.f}) {
      auto &g = group();
      g.push_back({"bay", at({0, 0, z}) * mirror(side), seed()});
      // Plants hang from the string course and from the vault.
      for (int i = 0; i < 3; ++i) {
        if (seed() < .3f)
          continue;
        const float along = z + (seed() - .5f) * 6.6f;
        g.push_back({seed() > .4f ? "curtain0" : "curtain1", at({side * (wallX - .10f), 11.2f, along}, -side * quarter, .8f + .5f * seed()), seed()});
      }
      if (seed() > .35f) {
        const float size = .9f + .5f * seed(), along = seed() > .5f ? 2.6f : -2.6f;
        g.push_back({"creeper", at({side * (wallX - .01f), 10.9f, z + along}, -side * quarter, size), seed()});
      }
      auto &h = group();
      h.push_back({"side", at({0, 0, z}) * mirror(side), seed()});
      h.push_back({"aisle", at({0, 0, z}) * mirror(side), seed()});
      if (seed() > .3f)
        h.push_back({"creeper", at({side * 12.0f, 11.f, z + 3.4f * (seed() > .5f ? 1.f : -1.f)}, -side * quarter, 1.1f), seed()});
    }
  }
  {
    auto &g = group();
    g.push_back({"rose", at({0, 0, -.98f}), .3f});
    g.push_back({"flank", at({0, 0, -.98f}), .5f});
    g.push_back({"flank", at({0, 0, -.98f}) * mirror(-1), .8f});
    g.push_back({"curtain0", at({-3.9f, 13.4f, -.85f}, 0, 1.3f), .2f});
    g.push_back({"curtain1", at({4.1f, 13.0f, -.85f}, 0, 1.3f), .7f});
  }
  {
    auto &g = group();
    g.push_back({"steps", at({0, 0, -.7f}), .4f});
    // Two bays of the screen have fallen.
    for (int i = -4; i <= 4; ++i)
      if (i != -3 && i != -4)
        g.push_back({"screen", at({1.16f * float(i), 1.42f, .28f}, 0, 1), seed()});
    g.push_back({"screen", tilt({-3.6f, 1.55f, 1.1f}, .5f, 1.35f, .1f), .6f});
    g.push_back({"altar", at({0, 1.42f, 1.55f}), .5f});
    g.push_back({"candles", at({-.62f, 2.44f, 1.55f}), .1f});
    g.push_back({"candles", at({.62f, 2.44f, 1.52f}, 3.f), .4f});
    g.push_back({"candelabrum", at({-2.1f, 1.42f, 1.8f}, .4f), .4f});
    g.push_back({"candelabrum", at({2.1f, 1.42f, 1.9f}, 1.4f), .8f});
    static constexpr std::string_view stones[]{"rock0", "rock1", "rock2", "rock3", "rock4", "rock5", "rock6"};
    for (int i = 0; i < 26; ++i) {
      const float a = 1.9f + 1.7f * seed(), r = 3.2f + 3.6f * seed();
      const float x = r * cosine(a) - .6f, z = -.7f + r * sine(a);
      const float ground = 1.42f - .21f * std::floor(std::max(0.f, (r - 3.18f) / .377f + 1));
      const auto t = tumble(.7f, .7f, .8f);
      g.push_back({stones[i % 7], tilt({x, ground + .12f, z}, t.yaw, t.pitch, t.roll, t.size), seed()});
    }
    for (int i = 0; i < 14; ++i) {
      const auto t = tumble(1, .6f, .7f);
      const vec3 place{2.6f + 2.6f * seed(), .25f + .3f * seed(), 4.2f + 2.2f * seed()};
      g.push_back({stones[(i * 3) % 7], tilt(place, t.yaw, t.pitch, t.roll, t.size), seed()});
    }
  }
  group().push_back({"floor", at({0, 0, 12}), .5f});
  group().push_back({"west", at({0, 0, 56}), .5f});
  // Leaves, tiles and candles that sank.
  for (int i = 0; i < 30; ++i) {
    static constexpr std::string_view kinds[]{"litter0", "litter1", "litter2"};
    const float x = (float(i % 3) - 1) * 4.1f + 1.6f * (seed() - .5f), z = 16.6f + 2.55f * float(i / 3) * 1.05f + 1.2f * (seed() - .5f);
    const float size = .9f + .3f * seed();
    group().push_back({kinds[(i + i / 3) % 3], at({x, deep + .004f, z}, seed() * tau, size), seed()});
  }
  // Drowned benches on both sides of the middle way.
  for (int row = 0; row < 6; ++row)
    for (const float side : {-1.f, 1.f}) {
      const float z = 21.5f + 2.65f * float(row);
      if (seed() < .22f)
        continue;
      auto &g = group();
      const bool broken = seed() < .22f;
      const float lift = .10f + .34f * seed();
      const auto pew = broken ? "pew2" : seed() < .3f ? "pew1" : "pew0";
      const float roll = .20f * (seed() - .5f), pitch = .16f * (seed() - .5f), yaw = .24f * (seed() - .5f) + (side < 0 && broken ? glm::pi<float>() : 0.f);
      const vec3 place{side * (3.35f + .5f * (seed() - .5f)), deep + lift, z + .5f * (seed() - .5f)};
      g.push_back({pew, tilt(place, yaw, pitch, roll), seed()});
    }
  {
    auto &g = group();
    static constexpr vec3 stands[]{{-2.35f, 0, 37.4f}, {-3.9f, 0, 33.6f}, {3.75f, 0, 37.9f}, {1.35f, 0, 26.2f}, {-1.2f, 0, 23.6f}, {4.0f, 0, 29.3f}};
    for (const vec3 p : stands) {
      const float roll = .16f * (seed() - .5f), pitch = .16f * (seed() - .5f), yaw = seed() * tau, foot = deep + .22f + .2f * seed();
      g.push_back({"candelabrum", tilt({p.x, foot, p.z}, yaw, pitch, roll), seed()});
    }
    // Part of a window and a broken pillar lie on the right, more stones on the left.
    g.push_back({"fragment", tilt({4.6f, -.62f, 34.9f}, -.40f, -.30f, -1.15f, 1.0f), .4f});
    g.push_back({"pedestal", at({4.72f, -.12f, 39.45f}, .3f, .86f), .7f});
    g.push_back({"rock4", tilt({4.62f, 1.02f, 39.4f}, .8f, .1f, .12f, .7f), .3f});
    g.push_back({"rock1", tilt({3.6f, .02f, 38.6f}, .5f, .3f, .35f, 1.1f), .8f});
    g.push_back({"rock0", tilt({4.5f, .1f, 36.7f}, 2.1f, .2f, -.3f, 1.3f), .5f});
    g.push_back({"rock2", tilt({-4.5f, -.05f, 39.9f}, .7f, .2f, .1f, 1.1f), .2f});
    // The benches next to the camera when the flight begins. Rubble holds them up.
    g.push_back({"pew0", tilt({-2.15f, deep + .50f, 41.5f}, .95f, .05f, -.05f), .3f});
    g.push_back({"pew1", tilt({-3.35f, deep + .56f, 38.9f}, .32f, -.06f, .07f), .8f});
    g.push_back({"pew2", tilt({-.75f, deep + .44f, 37.0f}, .48f, .04f, -.10f), .5f});
    g.push_back({"pew0", tilt({3.62f, deep + .52f, 40.75f}, -1.05f, .04f, .06f), .6f});
    g.push_back({"rock5", tilt({-2.3f, deep + .16f, 41.5f}, 1.7f, .1f, .1f, 1.3f), .6f});
    g.push_back({"rock4", tilt({-3.4f, deep + .14f, 38.9f}, .3f, .1f, .1f, 1.1f), .9f});
    g.push_back({"rock1", tilt({-.7f, deep + .10f, 37.0f}, .9f, .0f, .1f, 1.f), .4f});
    g.push_back({"rock4", tilt({3.5f, deep + .15f, 40.8f}, 1.3f, .1f, .0f, 1.2f), .2f});
    for (int i = 0; i < 18; ++i) {
      const auto t = tumble(1, .6f, 1);
      const vec3 place{(seed() - .5f) * 9.f, deep + .1f, 17.f + 24.f * seed()};
      g.push_back({i % 2 ? "rock3" : "rock6", tilt(place, t.yaw, t.pitch, t.roll, t.size), seed()});
    }
    g.push_back({"fern1", at({-4.5f, .22f, 39.9f}, 1.f, .9f), .5f});
    g.push_back({"fern0", at({4.85f, 1.1f, 39.5f}, 2.f, .7f), .3f});
  }
  // Plants around the broken place.
  {
    auto &g = group();
    for (int i = 0; i < 9; ++i) {
      const float a = tau * (float(i) + seed() * .6f) / 9;
      const float x = 1.37f + 2.45f * cosine(a), z = 10.38f + 2.45f * sine(a);
      const float share = std::min(1.f, std::min(std::abs(x) / 5.2f, std::abs(z - 12) / 4));
      const float r = 7.725f, y = 8.4f + std::sqrt(std::max(0.f, r * r - (share * 5.2f + 2.525f) * (share * 5.2f + 2.525f)));
      g.push_back({i % 2 ? "curtain0" : "curtain1", at({x, y + .25f, z}, -a + quarter, .7f + .5f * seed()), seed()});
    }
  }
  return out;
}

// Lamps for one moment. The channel tells which baked shadow belongs to a lamp.
inline std::vector<render::lights::Light> lamps(const Moment &m) {
  std::vector<render::lights::Light> out;
  for (unsigned i = 0; i < lanterns; ++i) {
    const vec3 p(lanternAt(i, m) * vec4(0, -lanternDrop(i) - .74f, 0, 1));
    out.push_back({.position = p, .range = 8.f, .intensity = vec3(5.6f, 2.5f, .62f) * flicker(m, i), .radius = .11f, .bakedLamp = int((i / 2 + (i % 2) * 2) % 4)});
  }
  out.push_back({.position = {0, 2.95f, 1.75f}, .range = 7, .intensity = vec3(4.2f, 1.9f, .48f) * flicker(m, 40), .radius = .25f});
  return out;
}
constexpr vec3 toSun{.28f, 1, -.22f}; // The beam comes from behind the altar and lands on the water left of the planetarium.
constexpr vec3 opening{1.37f, 14.5f, 10.38f}; // Middle of the hole in the vault. common.slang holds both too.
} // namespace choir
