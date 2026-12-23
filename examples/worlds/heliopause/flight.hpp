// SPDX-License-Identifier: MIT
// Sand on its way into the ring: strips for the streams, single grains and stones. The shaders dust.slang
// and cable.slang work out where each of them is at time t. Here only their places are chosen.
#pragma once
#include "land.hpp"

#include <functional>
#include <random>

namespace heliopause {

using Any = std::function<float(float, float)>;

// A bent line over the ground, as groundWay in shaders/flight.slang.
inline vec2 groundWay(vec2 from, vec2 to, float k) {
  const vec2 d = to - from;
  return from + d * k + vec2(-d.y, d.x) * (.20f * std::sin(pi * k) * (1 - .35f * k));
}
// Where the way from a place on the land meets the lower edge of the opening.
inline vec2 lipOf(vec2 from) {
  const float a = std::atan2(from.x, from.y - 2);
  return {6.4f * std::sin(std::clamp(.95f * a + .10f, -1.3f, 1.3f)), 2.4f};
}

// How much light reaches p past the dunes, 0 to 1. way = one metre over the ground and the climb on it.
inline float reached(const Land &land, vec3 p, vec3 way, float metres) {
  float clear = 1;
  for (float s = .5f; s < metres; s += .5f)
    clear = std::min(clear, p.y + way.y * s - land.height(p.x + way.x * s, p.z + way.z * s));
  return glm::smoothstep(-.35f, .1f, clear);
}
// The same for the low sun in x and for the ring in z, as dust.slang reads it from the tangent.
inline vec4 lightAt(const Land &land, vec3 p) {
  static const vec3 sun = beat(15).sun;
  const float away = std::max(glm::length(vec2(p.x, p.z)), 1.f);
  return {reached(land, p, sun / glm::length(vec2(sun.x, sun.z)), 40), 0, reached(land, p, {-p.x / away, (8 - p.y) / away, -p.z / away}, away - 4), 1};
}

// A strip along a line. side is half its width as a vector.
struct Strip {
  std::vector<vec3> points, sides;
  void add(vec3 p, vec3 side) { points.push_back(p), sides.push_back(side); }
  // uv = (share of the length, 0 to 1 across), colour = 4 / 8, seed, strength, kind + length / 100.
  void write(render::Scene &out, const Land &land, float seed, float strength, int kind) const {
    float length = 0;
    std::vector<float> at{0};
    for (std::size_t i = 1; i < points.size(); ++i)
      at.push_back(length += glm::distance(points[i], points[i - 1]));
    const auto first = std::uint32_t(out.vertices.size());
    const vec4 color{.5f, seed, strength, float(kind) + std::min(length, 99.f) / 100};
    for (std::size_t i = 0; i < points.size(); ++i)
      for (const float across : {0.f, 1.f})
        out.vertices.push_back({points[i], sides[i], {at[i] / length, across}, lightAt(land, points[i]), color});
    for (std::uint32_t i = 0; i + 1 < points.size(); ++i)
      for (const auto j : {0u, 1u, 3u, 0u, 3u, 2u})
        out.indices.push_back(first + 2 * i + j);
  }
};

// Half the width of a strip at a point, laid on the slope of the ground.
inline vec3 lie(const Land &land, vec2 p, vec2 way, float half) {
  const vec2 s = glm::normalize(vec2(way.y, -way.x)) * half;
  return {s.x, .5f * (land.height(p.x + s.x, p.y + s.y) - land.height(p.x - s.x, p.y - s.y)), s.y};
}

// Joins rows of points into quads.
inline void join(render::Scene &out, std::uint32_t first, int rows, std::uint32_t across) {
  for (std::uint32_t k = 0; k < std::uint32_t(rows); ++k)
    for (std::uint32_t at = 0; at + 1 < across; ++at)
      for (const auto j : {0u, 1u, across + 1, 0u, across + 1, across})
        out.indices.push_back(first + k * across + at + j);
}
// A band on the ground. Five points across follow it, so that it cuts into no slope. line gives the middle
// and half the width as a vector for a share of the length. A band that is over the ground clears sharp brinks too.
inline void lay(render::Scene &out, const Land &land, int count, float up, bool over, vec4 color, const std::function<std::pair<vec2, vec2>(float)> &line) {
  const auto first = std::uint32_t(out.vertices.size());
  for (int k = 0; k <= count; ++k) {
    const float share = float(k) / float(count);
    const auto [p, side] = line(share);
    const vec2 step = over ? (line(share + .5f / float(count)).first - p) : vec2(0), aside = over ? side * .25f : vec2(0);
    for (int i = 0; i < 5; ++i) {
      const vec2 q = p + side * (float(i) / 2 - 1);
      vec3 at(q.x, land.height(q.x, q.y), q.y);
      for (const vec2 by : {step, -step, aside, -aside, step + aside, step - aside, aside - step, -step - aside})
        at.y = std::max(at.y, land.height(q.x + by.x, q.y + by.y));
      at.y += up;
      out.vertices.push_back({at, {side.x, 0, side.y}, {share, float(i) / 4}, lightAt(land, at), color});
    }
  }
  join(out, first, count, 5);
}

// Kind 1: thin sheets that the wind drives over the ground. Where it falls away behind a brink they sail on.
inline void sheets(render::Scene &out, const Land &land, const Any &any) {
  const vec2 wind = glm::normalize(vec2(.18f, 1));
  for (int i = 0; i < 74; ++i) {
    const float x = any(-34, 44), z = any(-22, 58), half = any(1.0f, 3.2f), bend = any(-.05f, .05f), seed = any(0, 1), strength = any(.5f, 1.f);
    const int count = 12 + int(any(0, 9));
    Strip s;
    vec2 p(x, z), way = wind;
    float y = land.height(x, z);
    for (int k = 0; k < count; ++k) {
      y = std::max(land.height(p.x, p.y), y - .16f * 1.3f);
      const vec3 side = lie(land, p, way, half * (.6f + .4f * float(k) / float(count)));
      const float free = std::clamp(y - land.height(p.x, p.y), 0.f, 1.f);
      s.add({p.x, y + .16f, p.y}, side * vec3(1, 1 - free, 1));
      way = glm::normalize(way + vec2(bend, 0));
      p += way * 1.3f;
    }
    s.write(out, land, seed, strength, 1);
  }
}

// Kinds 2 and 5: streams into the opening. Kind 3: their end, a spiral to the hole. dust.slang works out the spiral,
// because the hole seems to stand elsewhere when the camera moves.
inline void streams(render::Scene &out, const Land &land, const Any &any) {
  for (int i = 0; i < 54; ++i) {
    // Every other one is a wide band over the ground, the rest are the strands of the spiral.
    const bool band = i % 2 == 0;
    const float a = any(-1.35f, 1.25f), r = 8 + 34 * std::pow(any(0, 1), 1.1f), half = band ? any(1.4f, 4.2f) : any(.35f, 1.25f), seed = any(0, 1), strength = any(.5f, 1.f), lift = any(.1f, .8f);
    const vec2 from(r * std::sin(a), 2 + r * std::cos(a)), to = lipOf(from);
    const int count = std::clamp(int(glm::distance(from, to) / 1.1f), 8, 40);
    if (band) {
      // One part lies on the ground.
      const float metres = std::min(glm::distance(from, to), 99.f) / 100, high = any(1.1f, 2.1f);
      lay(out, land, count, .16f, false, {.5f, seed, strength, 2 + metres}, [&](float share) {
        const vec2 p = groundWay(from, to, share), way = groundWay(from, to, share + .01f) - p;
        return std::pair(p, glm::normalize(vec2(way.y, -way.x)) * (half * (1.15f - .65f * share)));
      });
      // The other part stands on its middle line like a low curtain.
      const auto first = std::uint32_t(out.vertices.size());
      for (int k = 0; k <= count; ++k) {
        const float share = float(k) / float(count);
        const vec2 p = groundWay(from, to, share), way = glm::normalize(groundWay(from, to, share + .01f) - p);
        for (const float up : {0.f, 1.f}) {
          const float above = up * (high + lift * share);
          out.vertices.push_back({{p.x, land.height(p.x, p.y) - .1f + above, p.y}, {way.y, 0, -way.x}, {share, up}, vec4(1, above, 0, 1), {.5f, seed, strength, 5 + metres}});
        }
      }
      join(out, first, count, 2);
    } else {
      // position = start of the spiral, normal = (place 0 to 1, turns, half the width).
      const vec3 start(to.x, land.height(to.x, to.y) + .14f + lift, to.y);
      const float turns = any(2.6f, 4.4f);
      constexpr std::uint32_t steps = 34;
      const auto first = std::uint32_t(out.vertices.size());
      for (std::uint32_t k = 0; k <= steps; ++k)
        for (const float across : {0.f, 1.f}) {
          const float m = float(k) / steps;
          out.vertices.push_back({start, {m, turns, half * .42f}, {m, across}, vec4(1, 0, 1, 1), {.5f, seed, strength, 3.24f}});
        }
      for (std::uint32_t k = 0; k < steps; ++k)
        for (const auto j : {0u, 1u, 3u, 0u, 3u, 2u})
          out.indices.push_back(first + 2 * k + j);
    }
  }
}

// Kind 4: streaks that run out with the front of the wave.
inline void burst(render::Scene &out, const Land &land, const Any &any) {
  for (int i = 0; i < 46; ++i) {
    const float a = any(-1.5f, 1.5f), half = any(1.2f, 3.0f), seed = any(0, 1), strength = any(.5f, 1.f), bend = any(-.004f, .004f);
    lay(out, land, 30, .18f, true, {.5f, seed, strength, 4.525f}, [&](float share) {
      const float r = 6 + 52.5f * share, turn = a + bend * r;
      return std::pair(vec2(0, 2) + vec2(std::sin(turn), std::cos(turn)) * r, vec2(std::cos(turn), -std::sin(turn)) * (half * (.35f + r / 30)));
    });
  }
}

// Single grains, each a small square that cable.slang draws out along its way.
//   position = where it lies, normal = (x, z where its way ends, height it reaches), tangent = height of the
//   ground at 1/4, 1/2, 3/4 and the end of that way, colour = two seeds, size in metres, kind + .25 for one that shines.
// Kinds: 2 flies into the ring, 3 hops while the ring charges and then hangs above the ground, 4 runs with
// the wave.
class Grains {
  render::Scene scene;
  const Land &land;
  const Any &any;
  bool bright = false;

public:
  Grains(const Land &l, const Any &a) : land(l), any(a) { scene.nodes.push_back({"Grains"}); }

  void grain(vec2 from, vec2 to, float high, float size, int kind) {
    vec4 ground;
    for (int k = 0; k < 4; ++k) {
      const float share = float(k + 1) / 4;
      const vec2 p = kind == 2 ? groundWay(from, to, share) : glm::mix(from, to, share);
      ground[k] = land.height(p.x, p.y);
    }
    const float one = any(0, 1), two = any(0, 1);
    const auto first = std::uint32_t(scene.vertices.size());
    for (const vec2 corner : {vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 1)})
      scene.vertices.push_back({{from.x, land.height(from.x, from.y), from.y}, {to.x, to.y, high}, corner, ground, {one, two, size, float(kind) + (bright ? .25f : 0.f)}});
    for (const auto j : {0u, 1u, 2u, 0u, 2u, 3u})
      scene.indices.push_back(first + j);
  }
  // Kind 5 hangs like kind 3 and turns, kind 6 is a pebble that stays. position = where it lies, normal =
  // corner of the stone, uv = height it reaches and pace towards the ring, colour = two seeds, size, kind.
  void stone(vec2 at, float high, float size, int kind) {
    const float one = any(0, 1), two = any(0, 1), pace = any(.1f, .8f), a = any(-1, 1), b = any(-1, 1), c = any(-1, 1), x = any(.7f, 1.2f), y = any(.5f, .8f), z = any(.6f, 1.f);
    const auto ball = kind == 6 ? render::sphere(1, 4, 2) : render::sphere(1, 9, 6);
    const auto first = std::uint32_t(scene.vertices.size());
    const vec3 cut = glm::normalize(vec3(a, b, c) + vec3(.01f));
    for (const auto &v : ball.vertices) {
      // Some lumps and two flat breaks make it a stone.
      vec3 p = v.position;
      p *= 1 + .16f * std::sin(p.x * 4.1f + one * 40) * std::sin(p.y * 3.7f + two * 30) + .10f * std::sin(p.z * 5.3f + one * 17);
      p -= cut * std::max(glm::dot(p, cut) - .55f, 0.f);
      p += cut * std::max(-glm::dot(p, cut) - .62f, 0.f);
      scene.vertices.push_back({{at.x, land.height(at.x, at.y), at.y}, p * vec3(x, y, z), {high, pace}, vec4(1, 0, 0, 1), {one, two, size, float(kind)}});
    }
    for (const auto j : ball.indices)
      scene.indices.push_back(first + j);
  }

  // The next grains are the few that shine. Blended points fade in motion, because the history of the picture
  // follows what is behind them, so these are solid. More solid ones would tear the edges behind them.
  void shine(bool on) { bright = on; }
  void hang(int count) {
    for (int i = 0; i < count; ++i) {
      const float a = any(-1.4f, 1.4f), r = 3 + 36 * std::pow(any(0, 1), 1.25f), share = any(.1f, 1), size = .003f + .024f * std::pow(any(0, 1), 7.f);
      const vec2 from(r * std::sin(a), 2.5f + r * std::cos(a));
      grain(from, glm::mix(from, vec2(0, 2.5f), std::min(5.f / r, .5f)), share * share * (.8f + 4.4f * std::exp(-r / 13)), size, 3);
    }
  }
  void fly(int count) {
    for (int i = 0; i < count; ++i) {
      const float a = any(-1.35f, 1.2f), r = 7 + 44 * std::pow(any(0, 1), .85f), high = .2f + 3.4f * std::pow(any(0, 1), 2.2f), size = .003f + .022f * std::pow(any(0, 1), 7.f), x = any(-1.6f, 1.6f), z = any(-.6f, 1.4f);
      const vec2 from(r * std::sin(a), 2 + r * std::cos(a));
      grain(from, lipOf(from) + vec2(x, z), high, size, 2);
    }
  }
  void wave(int count) {
    for (int i = 0; i < count; ++i) {
      const float a = any(-1.45f, 1.45f), r = 14 + 42 * any(0, 1), share = any(0, 1), size = .003f + .024f * std::pow(any(0, 1), 7.f);
      const vec2 way(std::sin(a), std::cos(a));
      grain(vec2(0, 2) + way * 5.f, vec2(0, 2) + way * r, .4f + 3.2f * share * share, size, 4);
    }
  }
  void stones(int count) {
    for (int i = 0; i < count; ++i) {
      const float a = any(-1.3f, 1.3f), r = 4 + 24 * any(0, 1), size = .05f + .19f * std::pow(any(0, 1), 2.4f), high = any(.4f, 1) * (.6f + 4.6f * std::exp(-r / 10));
      stone({r * std::sin(a), 2.5f + r * std::cos(a)}, high, size, 5);
    }
  }
  // Crumbs where the camera comes close. They lie in loose groups.
  void pebbles(int groups) {
    for (int i = 0; i < groups; ++i) {
      const float x = any(-3, 34), z = any(27, 69), wide = any(.4f, 2.6f);
      const int count = 2 + int(any(0, 7));
      for (int k = 0; k < count; ++k) {
        const float a = any(-pi, pi), d = wide * any(0, 1), size = .016f + .055f * std::pow(any(0, 1), 3.f);
        stone({x + d * std::cos(a), z + d * std::sin(a)}, 0, size, 6);
      }
    }
  }

  // Everything since the last call becomes one group.
  void close(std::string_view name, int shader, bool soft) {
    const auto first = scene.draws.empty() ? 0u : scene.draws.back().firstIndex + scene.draws.back().indexCount;
    render::Material m{.name = std::string(name), .shader = shader, .displacement = 60};
    m.doubleSided = true, m.blend = soft, m.unlit = soft;
    scene.materials.push_back(std::move(m));
    scene.draws.push_back({0, std::uint32_t(scene.materials.size()) - 1, first, std::uint32_t(scene.indices.size()) - first, {-50, -3, -4}, {50, 6, 60}});
  }
  render::Scene take() { return std::move(scene); }
};

// The groups. scene.hpp draws each of them only while something of it is in the air: from and to in seconds.
struct GrainGroup {
  std::string_view name;
  float from, to;
  worlds::Tier least; // The lowest quality that has it.
};
constexpr std::array grainGroups{
    GrainGroup{"Grains that hang", 4.3f, 14.9f, worlds::Tier::low},
    GrainGroup{"Other grains that hang", 4.3f, 14.9f, worlds::Tier::medium},
    GrainGroup{"Grains that fly", 5.3f, 14.9f, worlds::Tier::low},
    GrainGroup{"Other grains that fly", 5.3f, 14.9f, worlds::Tier::medium},
    GrainGroup{"Grains in the wave", 8.1f, 10.9f, worlds::Tier::low},
    GrainGroup{"Other grains in the wave", 8.1f, 10.9f, worlds::Tier::medium},
    GrainGroup{"More grains that hang", 4.3f, 14.9f, worlds::Tier::high},
    GrainGroup{"More grains that fly", 5.3f, 14.9f, worlds::Tier::high},
    GrainGroup{"More grains in the wave", 8.1f, 10.9f, worlds::Tier::high},
    GrainGroup{"Stones", 7.8f, 17.1f, worlds::Tier::low},
    GrainGroup{"Shining grains that hang", 4.3f, 14.9f, worlds::Tier::low},
    GrainGroup{"Shining grains that fly", 5.3f, 14.9f, worlds::Tier::low},
    GrainGroup{"Shining grains in the wave", 8.1f, 10.9f, worlds::Tier::low},
    GrainGroup{"Pebbles", 0, 18, worlds::Tier::medium}};
inline render::Scene grains(const Land &land, int shader, const Any &any) {
  Grains g(land, any);
  std::size_t next = 0;
  const auto close = [&](bool soft) { g.close(grainGroups[next++].name, shader, soft); };
  for (int half = 0; half < 2; ++half)
    g.hang(750), close(true);
  for (int half = 0; half < 2; ++half)
    g.fly(1100), close(true);
  for (int half = 0; half < 2; ++half)
    g.wave(350), close(true);
  g.hang(5000), close(true);
  g.fly(9000), close(true);
  g.wave(1300), close(true);
  g.stones(64), close(false);
  g.shine(true);
  g.hang(500), close(false);
  g.fly(1100), close(false);
  g.wave(480), close(false);
  g.shine(false);
  g.pebbles(120), close(false);
  return g.take();
}
} // namespace heliopause
