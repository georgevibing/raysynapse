// SPDX-License-Identifier: MIT
// Water in the air: the splash of the leap, water that runs off the whale, its blow. Every clump of drops gets its birth
// and its speed once, from the movement of the whale. shaders/spray.slang then flies it, so any time can be drawn.
#pragma once
#include "whale.hpp"

#include <array>
#include <cstdint>
#include <engine/render/mesh.hpp>

namespace meridian {

// Places points of the body in the world at any time.
class Skin {
  const animation::Rig &rig;
  Body &body;
  std::vector<vec3> rest;

public:
  Skin(const animation::Rig &r, Body &b) : rig(r), body(b) {
    for (const auto &bone : rig.bones)
      rest.push_back(bone.rest.translation + (bone.parent < 0 ? vec3(0) : rest[std::size_t(bone.parent)]));
    sort();
  }
  // p in metres of the model at rest. The joints of the model stand upright at rest.
  [[nodiscard]] vec3 at(int joint, vec3 p, float t) const {
    t -= loop * std::floor(t / loop);
    const auto pose = body.pose(t);
    p -= rest[std::size_t(joint)];
    for (int j = joint; j >= 0; j = rig.bones[std::size_t(j)].parent)
      p = pose[std::size_t(j)].translation + pose[std::size_t(j)].rotation * p;
    return vec3(whale(t).place() * vec4(p, 1));
  }
  [[nodiscard]] vec3 speed(int joint, vec3 p, float t) const { return (at(joint, p, t + .02f) - at(joint, p, t - .02f)) / .04f; }
  [[nodiscard]] int joint(const char *name) const { return rig.bone(name); }

  // A point of the real skin in the world, bent by every joint that holds it.
  [[nodiscard]] vec3 on(std::uint32_t vertex, float t) {
    if (t != posed) {
      posed = t;
      const auto pose = body.pose(t);
      const mat4 place = whale(t).place();
      std::vector<mat4> joints(rig.bones.size());
      for (std::size_t i = 0; i < joints.size(); ++i) {
        const auto &b = rig.bones[i];
        joints[i] = (b.parent < 0 ? place : joints[std::size_t(b.parent)]) * glm::translate(mat4(1), pose[i].translation) * glm::mat4_cast(pose[i].rotation);
      }
      palette.clear();
      for (const auto &b : rig.bindings)
        palette.push_back(joints[b.bone] * b.inverseBind);
    }
    vec3 sum(0);
    const auto &held = rig.influences[vertex];
    for (std::size_t i = 0; i < 8; ++i)
      if (held.weights[i] > 0)
        sum += held.weights[i] * vec3(palette[held.bindings[i]] * vec4(rig.vertices[vertex].position, 1));
    return sum;
  }
  [[nodiscard]] vec3 flow(std::uint32_t vertex, float t) {
    const vec3 before = on(vertex, t - .02f);
    return (on(vertex, t + .02f) - before) / .04f;
  }
  // The point of the body, x metres before its middle, that hangs lowest at t. Between -2 and 6 metres.
  [[nodiscard]] std::uint32_t lowest(float x, float t) {
    const auto &around = rings[std::size_t(std::clamp((x + 2) / width, 0.f, float(rings.size()) - 1))];
    return *std::ranges::min_element(around, {}, [&](std::uint32_t v) { return on(v, t).y; });
  }
  // The rear edge of a flipper, k from 0 near the body to 1 at the tip.
  [[nodiscard]] std::uint32_t edge(bool right, float k) const {
    const auto &e = edges[right];
    return e[std::size_t(std::clamp(k, 0.f, 1.f) * float(e.size() - 1) + .5f)];
  }
  // Half the width of the body, x metres before its middle.
  [[nodiscard]] float girth(float x) const { return girths[std::size_t(std::clamp((x + 2) / width, 0.f, float(girths.size()) - 1))]; }

private:
  static constexpr float width = .16f;
  float posed = -1;
  std::vector<mat4> palette;
  std::array<std::vector<std::uint32_t>, 50> rings;
  std::array<float, 50> girths{};
  std::array<std::array<std::uint32_t, 24>, 2> edges{};

  void sort() {
    std::vector<mat4> joints;
    for (const auto &b : rig.bones)
      joints.push_back(glm::translate(b.parent < 0 ? mat4(1) : joints[std::size_t(b.parent)], b.rest.translation));
    std::array<std::array<float, 24>, 2> last;
    for (auto &side : last)
      side.fill(1e9f);
    const std::array<vec3, 2> foot{rest[std::size_t(rig.bone("FlipperL1"))], rest[std::size_t(rig.bone("FlipperR1"))]};
    const std::array<vec3, 2> far{rest[std::size_t(rig.bone("FlipperL3"))], rest[std::size_t(rig.bone("FlipperR3"))]};
    for (std::uint32_t v = 0; v < rig.vertices.size(); ++v) {
      vec3 p(0);
      int most = 0;
      for (std::size_t i = 0; i < 8; ++i)
        if (const float w = rig.influences[v].weights[i]; w > 0) {
          const auto &b = rig.bindings[rig.influences[v].bindings[i]];
          p += w * vec3(joints[b.bone] * b.inverseBind * vec4(rig.vertices[v].position, 1));
          if (w >= .5f)
            most = int(b.bone);
        }
      const auto &name = rig.bones[std::size_t(most)].name;
      if (name.starts_with("Flipper")) {
        const std::size_t side = name[7] == 'R';
        const float reach = glm::distance(foot[side], far[side]) / .60f, k = glm::dot(p - foot[side], glm::normalize(far[side] - foot[side])) / reach;
        const auto bin = std::size_t(std::clamp((k - .25f) / .75f, 0.f, 1.f) * 23.f);
        if (k > .22f && p.x < last[side][bin])
          last[side][bin] = p.x, edges[side][bin] = v;
      } else if (const float bin = (p.x + 2) / width; bin >= 0 && bin < float(rings.size()) && !name.starts_with("Fluke")) {
        rings[std::size_t(bin)].push_back(v);
        girths[std::size_t(bin)] = std::max(girths[std::size_t(bin)], std::abs(p.z));
      }
    }
    for (std::size_t side = 0; side < 2; ++side) // An empty place takes its neighbour toward the body.
      for (std::size_t i = 1; i < 24; ++i)
        if (last[side][i] > 1e8f)
          edges[side][i] = edges[side][i - 1];
    for (auto &ring : rings) // Four dozen points round the body are enough.
      if (const std::size_t n = ring.size(); n > 48) {
        for (std::size_t i = 0; i < 48; ++i)
          ring[i] = ring[i * n / 48];
        ring.resize(48);
      }
    for (std::size_t i = 1; i < rings.size(); ++i)
      if (rings[i].empty())
        rings[i] = rings[i - 1], girths[i] = girths[i - 1];
  }
};

// Ten random numbers from 0 to 1 for one drop. They depend on its group and its number alone. A shared generator would not
// do: C++ leaves open in which order the arguments of a call are made, so every compiler would make other water.
inline std::array<float, 10> dice(std::uint32_t group, std::uint32_t number) {
  std::uint32_t state = (group * 0x9e3779b9u + number) * 747796405u + 2891336453u;
  std::array<float, 10> out{};
  for (float &x : out) {
    state = state * 747796405u + 2891336453u;
    std::uint32_t w = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
    w = (w >> 22) ^ w;
    x = float(w >> 8) / float(1u << 24);
  }
  return out;
}

enum class Clump { drops, mist, threads, sheet, rag }; // A rag is a torn piece of a sheet. The shader draws it like drops.

// Thrown water is cut out of its pictures and hides what is behind it, so the renderer can follow each clump from frame to
// frame, and clumps shade each other. Mist is see-through.
struct Spray {
  render::Geometry water, mist;
};

inline Spray spray(Skin &&skin) {
  Spray out;
  const auto in = [](float share, float a, float b) { return a + (b - a) * share; };
  const auto off = [](float x, float y, float z, float most) { return (vec3(x, y, z) * 2.f - 1.f) * most; };
  const auto add = [&](Clump kind, vec3 at, vec3 speed, float birth, float life, float size, float pick, int tone = -1) {
    const float fast = std::max(glm::length(speed), .01f), cell = (kind == Clump::rag ? 0 : 8) + std::floor(pick * 8); // The first eight pictures are rags, the others clouds of drops.
    const float shade = tone < 0 ? std::floor(std::fmod(pick * 64, 8.f)) : float(std::min(tone, 7)); // From deep shade to full light.
    const vec3 way = speed / fast, across = glm::normalize(glm::cross(way, std::abs(way.y) < .9f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
    birth -= loop * std::floor(birth / loop);
    const vec4 colour(birth / loop, std::min(fast / 25, 1.f), std::min(life / 8, 1.f), std::min(size / 4, 1.f));
    auto &g = kind == Clump::mist ? out.mist : out.water;
    const auto first = std::uint32_t(g.vertices.size());
    for (const vec2 corner : {vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 1)})
      g.vertices.push_back({at, way, corner + 4.f * vec2(cell, (kind == Clump::rag ? 0.f : float(kind)) + 4 * shade), vec4(across, 1), colour});
    g.indices.insert(g.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
  };
  // One handful of thrown water: torn sheets, rags and clouds of drops that leave together, but not at one speed.
  const auto burst = [&](std::uint32_t group, vec3 at, vec3 way, float birth, float size) {
    const float fast = glm::length(way);
    const auto light = int(dice(group, 99)[0] * 7); // One handful stands in the light, the next in its shade.
    for (unsigned i = 0; i < 13; ++i) {
      const auto r = dice(group, i);
      const bool torn = i < 8;
      const vec3 from = at + off(r[0], .5f, r[1], .35f * size), v = way * in(r[2], torn ? .50f : .40f, torn ? 1.f : 1.22f) + off(r[3], r[4], r[5], fast * (torn ? .17f : .30f));
      const float wide = i < 3 ? in(r[6], .95f, 1.8f) : torn ? in(r[6], .40f, 1.05f) : in(r[6], .45f, 1.2f);
      add(torn ? Clump::rag : Clump::drops, from, v, birth + .12f * r[7], std::max(v.y, .6f) / 4.9f + .32f, wide * size, r[8], light + int(r[9] * 2));
    }
  };
  // Which of the eight patterns of holes each sheet tears into, chosen by eye.
  static constexpr std::array pattern{3, 6, 7, 0, 2, 5, 1, 4, 0, 7, 2, 6, 3};
  unsigned sheets = 0;
  // A sheet of water that leaves a line. Every point of it was thrown up at its own moment a, so the mesh follows the fall
  // of the water by itself. from(u, v) is the line at that moment, way(u, v) the speed, both for u and v from 0 to 1.
  const auto sheet = [&](unsigned wide, unsigned rows, float start, float lasts, float life, float ropes, auto &&from, auto &&way) {
    auto &g = out.water;
    const auto first = std::uint32_t(g.vertices.size());
    const float seed = float(pattern[sheets++ % pattern.size()]);
    for (unsigned i = 0; i <= wide; ++i)
      for (unsigned j = 0; j <= rows; ++j) {
        const float u = float(i) / float(wide), v = float(j) / float(rows), birth = start + lasts * v;
        const vec3 speed = way(u, v), at = from(u, v);
        const float fast = std::max(glm::length(speed), .01f);
        const vec3 d = speed / fast, across = glm::normalize(glm::cross(d, std::abs(d.y) < .95f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
        g.vertices.push_back({at, d, vec2(u, v) + 4.f * vec2(seed, float(Clump::sheet)), vec4(across, 1),
                              {birth / loop, std::min(fast / 25, 1.f), life / 8, std::min(ropes / 200, 1.f)}});
      }
    const auto row = rows + 1;
    for (unsigned i = 0; i < wide; ++i)
      for (unsigned j = 0; j < rows; ++j) {
        const auto k = first + i * row + j;
        g.indices.insert(g.indices.end(), {k, k + row, k + 1, k + 1, k + row, k + row + 1});
      }
  };
  // Smooth noise from -1 to 1 along a line.
  const auto wave = [](float x, float seed) {
    return .5f * std::sin(x + seed) + .3f * std::sin(2.3f * x + 1.7f * seed) + .2f * std::sin(5.1f * x + 2.9f * seed);
  };

  // It breaks through: the water slides off the head and leaves as a ring.
  const auto mouth = [](float t) {
    const Whale w = whale(std::max(t, Leap::exit));
    return w.at + w.forward() * ((.1f - w.at.y) / std::max(w.forward().y, .2f));
  };
  for (int ring = 0; ring < 2; ++ring) {
    const float start = 6.56f + .34f * float(ring), seed = float(ring) * 2.1f;
    const vec3 middle = mouth(start);
    const auto around = [](float u) { return vec3(std::cos(u * tau), 0, std::sin(u * tau)); };
    sheet(120, 9, start, .34f, 1.7f, 120, [&](float u, float) { return middle + around(u) * (1.70f + .15f * float(ring) + .35f * wave(std::sin(u * tau) * 3 - std::cos(u * tau) * 4, 2 * seed)); },
          [&](float u, float a) {
            const float lobes = 1 + .30f * wave(std::sin(u * tau) * 5 + std::cos(u * tau) * 4, seed);
            return around(u) * (1.5f + .25f * float(ring % 3)) * lobes + vec3(0, (4.7f - .45f * float(ring)) * lobes * (1 - .75f * a) * (1 + .3f * std::cos(u * tau)), 0);
          });
  }
  for (unsigned i = 0; i < 38; ++i) {
    const auto r = dice(1, i);
    const float a = tau * r[0], up = in(r[1], 2.2f, 5.8f);
    const vec3 out(std::cos(a), 0, std::sin(a));
    const float t = 6.52f + .7f * r[2] * r[3];
    burst(100 + i, mouth(t) + out * in(r[4], 1.3f, 2.1f), out * in(r[5], .8f, 3.f) + vec3(0, up, 0), t, in(r[6], .6f, 1.1f));
  }
  // While the body slides through, it pushes up a collar of white water. The hole it makes is an ellipse, long where the
  // body lies flat. a is the angle round it, 0 at the head side.
  const auto collar = [&](float t, float a, float wider) {
    const Whale w = whale(t);
    const vec3 f = w.forward(), ahead = glm::normalize(vec3(f.x, 0, f.z)), beside(-ahead.z, 0, ahead.x);
    const float r = std::max(skin.girth(-w.at.y / std::max(f.y, .2f)), .7f), steep = std::max(f.y, .42f);
    return std::pair(mouth(t) + ahead * std::cos(a) * (r / steep + wider) + beside * std::sin(a) * (r + wider),
                     glm::normalize(ahead * std::cos(a) + beside * std::sin(a)));
  };
  // Behind the body, where the water rushes in again, it goes highest.
  for (unsigned i = 0; i < 150; ++i) {
    const auto r = dice(2, i);
    const float t = in(r[0], 6.75f, 9.4f), a = tau * r[1], rear = .5f - .5f * std::cos(a), up = in(r[2], 1.0f, 2.4f) + 4.2f * rear * r[3] * r[4];
    const auto [at, out] = collar(t, a, in(r[5], .0f, .6f));
    burst(200 + i, at, out * in(r[6], .4f, 2.2f + 1.6f * rear) + vec3(0, up, 0), t, in(r[7], .55f, 1.15f));
  }
  for (unsigned i = 0; i < 700; ++i) { // Low white water boils all round it.
    const auto r = dice(3, i);
    const float t = in(r[0], 6.7f, 9.7f), up = in(r[1], .7f, 2.0f);
    const auto [at, out] = collar(t, tau * r[2], in(r[3], -.1f, 1.1f));
    add(i % 2 ? Clump::rag : Clump::drops, at, out * in(r[4], .3f, 1.7f) + vec3(0, up, 0) + off(r[5], .5f, r[6], .4f), t, up / 4.9f + .35f, in(r[7], .35f, 1.05f), r[8]);
  }
  for (unsigned i = 0; i < 90; ++i) {
    const auto r = dice(4, i);
    const float t = in(r[0], 6.7f, 9.2f);
    const auto [at, out] = collar(t, tau * r[1], in(r[2], .1f, .7f));
    add(Clump::mist, at + vec3(0, .3f, 0), out * in(r[3], .5f, 1.8f) + vec3(0, in(r[4], .8f, 2.4f), 0), t, in(r[5], 1.4f, 2.8f), in(r[6], .9f, 1.9f), r[7]);
  }
  // Water runs back along the grooves and leaves where the body turns away from it: along the lowest line of the belly,
  // at the chin and at the rear edges of the flippers. There it hangs as torn curtains and breaks into drops.
  const auto back = [&](float x, float t) { return glm::normalize(skin.on(skin.lowest(x - .6f, t), t) - skin.on(skin.lowest(x + .6f, t), t)); };
  for (int line = 0; line < 3; ++line) {
    const float start = 7.0f + .55f * float(line), lasts = 1.7f, seed = float(line) * 1.9f;
    sheet(44, 30, start, lasts, .66f, 44, [&](float u, float v) { return skin.on(skin.lowest(glm::mix(-1.4f, 5.9f, u), start + lasts * v), start + lasts * v); },
          [&](float u, float v) {
            const float t = start + lasts * v, x = glm::mix(-1.4f, 5.9f, u);
            return skin.flow(skin.lowest(x, t), t) * .85f + back(x, t) * (1.3f + .8f * wave(u * 17, seed)) + vec3(.25f * wave(u * 23, seed), 0, .3f * wave(u * 31 + v * 9, seed));
          });
  }
  for (unsigned i = 0; i < 1300; ++i) {
    const auto r = dice(5, i);
    const float t = 6.95f + 2.6f * std::pow(r[0], 1.3f), x = r[1] < .3f ? in(r[2], 4.9f, 6.1f) : in(r[2], -1.4f, 6.f);
    const auto v = skin.lowest(x, t);
    const vec3 at = skin.on(v, t);
    if (at.y > .25f)
      add(Clump::drops, at, skin.flow(v, t) * .85f + back(x, t) * in(r[3], .5f, 2.2f) + off(r[4], in(r[5], .25f, .87f), r[6], .4f), t, .25f + .42f * std::sqrt(at.y), in(r[7], .08f, .30f), r[8]);
  }
  for (const bool right : {false, true}) {
    for (int part = 0; part < 4; ++part) {
      const float start = 6.95f + .62f * float(part), lasts = .95f, seed = float(part) * 1.3f + (right ? 4.f : 0.f);
      sheet(23, 18, start, lasts, .69f, 30, [&](float u, float v) { return skin.on(skin.edge(right, u), start + lasts * v); },
            [&](float u, float v) {
              return skin.flow(skin.edge(right, u), start + lasts * v) * .85f + vec3(.4f * wave(u * 13, seed), .2f * wave(u * 21 + v * 5, seed), .4f * wave(u * 9 + v * 3, seed + 1));
            });
    }
    for (unsigned i = 0; i < 900; ++i) {
      const auto r = dice(right ? 6 : 7, i);
      const float t = 6.9f + 2.9f * std::pow(r[0], 1.25f);
      const auto v = skin.edge(right, std::pow(r[1], .8f));
      const vec3 at = skin.on(v, t);
      if (at.y > .15f)
        add(Clump::drops, at, skin.flow(v, t) * .85f + off(r[2], in(r[3], .2f, .9f), r[4], .5f), t, .3f + .44f * std::sqrt(at.y), in(r[5], .08f, .28f), r[6]);
    }
  }
  // Thirty tonnes fall on the water. The crown leaves to both sides, highest beside the chest.
  const vec3 a(1.2f, .05f, -23.4f), b(-8.8f, .05f, -25.9f), along = glm::normalize(b - a), aside(-along.z, 0, along.x);
  const auto strong = [](float k) { return std::exp(-std::pow((k - .60f) / .27f, 2.f)); };
  const auto place = [](float share) { // Most of it leaves beside the chest.
    const float x = 2 * share - 1;
    return .60f + (x < 0 ? -.66f : .48f) * std::pow(std::abs(x), 1.35f);
  };
  // Speed of the water beside the place k of the body. Every handful has its own.
  const auto crown = [&](float k, float side, float share, float lean, float turn) {
    const float steep = tau / 360 * in(lean, side < 0 ? 24 : 42, side < 0 ? 62 : 80), fast = (2.0f + 9.4f * strong(k)) * in(share, .35f, side < 0 ? .84f - .30f * smooth(.45f, .85f, k) : 1.12f); // It leaves flatter to the front.
    const vec3 out = glm::normalize(aside * side + along * (in(turn, -.7f, .7f) + 1.1f * (k - .5f)));
    return out * fast * std::cos(steep) + vec3(0, fast * std::sin(steep), 0);
  };
  const auto edge = [&](float k, float side) { return glm::mix(a, b, k) + aside * side * ((side < 0 ? 2.1f : 1.3f) * std::sqrt(std::max(1 - std::pow((k - .5f) / .66f, 2.f), .05f)) + .2f); }; // The body lies nearer to the camera than this line.
  for (unsigned i = 0; i < 150; ++i) {
    const auto r = dice(8, i);
    const float k = place(r[0]), side = i % 2 ? 1.f : -1.f, late = r[1] * r[2];
    burst(400 + i, edge(k, side) + off(r[3], .5f, r[4], .4f), crown(k, side, r[5] * (1 - .5f * late), r[6], r[7]), Leap::slap - .04f - .10f * strong(k) + .55f * late, in(r[8], .75f, 1.7f));
  }
  for (unsigned i = 0; i < 460; ++i) { // Its foot is thick and white. It pushes outward and stays low.
    const auto r = dice(13, i);
    const float k = place(r[0]), side = i % 2 ? 1.f : -1.f, up = in(r[1], .8f, 3.6f) * (.30f + (side < 0 ? .5f : .85f) * strong(k)), late = r[2] * r[2];
    add(Clump::rag, edge(k, side) + aside * side * in(r[3], -.7f, .4f), aside * side * in(r[4], .8f, 3.8f) + along * (in(r[5], -.7f, .7f) + 2 * (k - .5f)) + vec3(0, up, 0), Leap::slap - .06f + .95f * late, up / 4.9f + .55f,
        in(r[6], .8f, 2.0f), r[7]);
  }
  for (unsigned i = 0; i < 330; ++i) { // Drops of every speed fill the air between them.
    const auto r = dice(9, i);
    const float k = in(r[0], -.08f, 1.1f), side = i % 2 ? 1.f : -1.f, late = r[1] * r[1];
    const vec3 way = crown(k, side, r[2], r[3], r[4]) * (1 - .45f * late);
    add(Clump::drops, edge(k, side), way, Leap::slap - .06f + .6f * late, std::max(way.y, .5f) / 4.7f + .3f, in(r[5], .3f, 1.3f), r[6]);
  }
  for (unsigned i = 0; i < 130; ++i) { // Fine mist sinks behind it like a curtain that grows thin towards both ends.
    const auto r = dice(12, i);
    const float x = 2 * r[0] - 1, k = .52f + (x < 0 ? -.85f : .85f) * (1 - std::sqrt(1 - std::abs(x))), side = i % 4 ? 1.f : -1.f;
    const vec3 way = crown(k, side, r[1], r[2], r[3]);
    add(Clump::mist, edge(k, side) + way * in(r[4], .05f, .40f), way * in(r[5], .25f, .75f), Leap::slap + in(r[6], .10f, .9f), in(r[7], 1.5f, 3.2f), in(r[8], 1.1f, 2.4f), r[9]);
  }
  // The hollow closes and throws up a second, slower burst.
  for (unsigned i = 0; i < 46; ++i) {
    const auto r = dice(10, i);
    const float k = in(r[0], .1f, .95f), up = in(r[1], 1.8f, 6.6f) * (.4f + .6f * strong(k));
    burst(600 + i, glm::mix(a, b, k), aside * in(r[2], -1.6f, 1.6f) + along * in(r[3], -.9f, .9f) + vec3(0, up, 0), in(r[4], 10.4f, 10.95f), in(r[5], .6f, 1.3f));
  }
  // The blow: two holes side by side, a dense jet that the cold air stops within a few metres.
  const int head = skin.joint("Head");
  for (unsigned i = 0; i < 230; ++i) {
    const auto r = dice(11, i);
    const float t = 13.72f + 1.05f * std::pow(r[0], 1.4f), side = i % 2 ? 1.f : -1.f;
    const vec3 p(3.95f, .92f, .10f * side), at = skin.at(head, p, t);
    const vec3 way = glm::normalize(vec3(.10f * side, 1, 0) + off(r[1], .5f, r[2], .16f));
    if (i % 4)
      add(Clump::mist, at, way * in(r[3], 4.5f, 10.5f), t, in(r[4], 1.8f, 4.2f), in(r[5], .45f, 1.05f), r[6]);
    else
      add(Clump::drops, at, way * in(r[3], 3.f, 7.5f), t, in(r[4], .8f, 1.5f), in(r[5], .12f, .35f), r[6]);
  }
  // Water falls in strands from the rear edges of the lifted flukes.
  for (const bool other : {false, true}) {
    const float s = other ? -1.f : 1.f;
    const int near = skin.joint(other ? "FlukeR1" : "FlukeL1"), tip = skin.joint(other ? "FlukeR2" : "FlukeL2");
    for (unsigned strand = 0; strand < 15; ++strand) {
      const unsigned group = 20 + strand + (other ? 15 : 0);
      const auto whole = dice(group, 0);
      const float k = std::pow(in(whole[0], .02f, 1.f), .8f), rich = in(whole[1], .35f, 1.f);
      const vec3 q(glm::mix(-7.55f, -8.55f, k), -.04f - .14f * k, -s * (.25f + 2.0f * k));
      float t = 16.7f + .3f * whole[2];
      for (unsigned i = 1; t < 17.25f; ++i) { // At the loop point the tail stands dry against the sky.
        const auto r = dice(group, i);
        const vec3 at = skin.at(k > .4f ? tip : near, q, t);
        if (at.y > .2f)
          add(r[0] < .85f ? Clump::threads : Clump::drops, at + off(r[1], .5f, r[2], .03f), skin.speed(k > .4f ? tip : near, q, t) * .8f + off(r[3], .5f, r[4], .1f), t,
              .32f + .45f * std::sqrt(at.y), in(r[5], .08f, .20f) * (.6f + .6f * rich), r[6]);
        t += in(r[7], .022f, .05f) / rich * (1 + 1.4f * smooth(16.9f, 17.25f, t));
      }
    }
  }
  return out;
}
} // namespace meridian
