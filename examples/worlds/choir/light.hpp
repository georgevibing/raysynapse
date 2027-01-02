// SPDX-License-Identifier: MIT
// Light that is worked out ahead of time: what bounces to each corner of the building, which lanterns
// reach it, and a picture of the room for reflections. worlds.exe --world choir --author FOLDER makes light.bin.
#pragma once
#include "layout.hpp"

#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/baked.hpp>

#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <numeric>
#include <thread>

namespace choir {
struct RoomLight {
  static constexpr unsigned wide = 256, high = 128;
  static constexpr unsigned sharp = 128;              // Side of one tile of the environment.
  static constexpr std::size_t across = 4 * sharp, down = 3 * sharp, packedSurround = across * down * 6;
  static constexpr std::uint32_t sign = 0x33474c43u; // Magic number, "CLG3" in ASCII.
  std::vector<std::uint32_t> bounce;                  // One for each fixed vertex.
  std::vector<std::array<std::uint8_t, 4>> lamps;
  std::vector<vec3> panorama;                         // Seen from the planetarium.
  materials::Environment surround;                    // The same for reflections, from polished to rough. A browser would need most of a second for it.

  // As std::lround, which is slow in a browser.
  static std::int32_t nearest(float v) { return std::int32_t(v + (v < 0 ? -.5f : .5f)); }

  static std::uint32_t mark(std::span<const render::Vertex> v) {
    std::uint32_t h = 2166136261u;
    for (const auto &p : v)
      for (int i = 0; i < 3; ++i)
        h = (h ^ std::uint32_t(nearest(p.position[i] * 256))) * 16777619u;
    return h;
  }
  // Vertices in the same place that face the same way share one value. So do the leaves of a quarter
  // of a metre. Returns the group of each vertex, numbered in the order of the draws.
  static std::vector<std::uint32_t> groups(const render::Scene &s, std::size_t draws, std::uint32_t count, std::uint32_t &made) {
    std::vector<std::uint32_t> group(count, UINT32_MAX), slots(std::bit_ceil(std::size_t(count) * 2), UINT32_MAX);
    std::vector<std::uint64_t> keys;
    for (std::size_t d = 0; d < draws; ++d) {
      const auto &draw = s.draws[d];
      const auto &name = s.materials[draw.material].name;
      const bool leaves = name == "Leaf" || name == "Fern";
      const float cells = leaves ? 4.f : 40.f;
      for (std::uint32_t i = 0; i < draw.indexCount; ++i) {
        const auto v = s.indices[draw.firstIndex + i];
        if (group[v] != UINT32_MAX)
          continue;
        const auto &p = s.vertices[v];
        std::uint64_t key = leaves;
        for (int a = 0; a < 3; ++a)
          key = key << 13 | std::uint64_t(std::int64_t(std::floor(p.position[a] * cells)) + 2048 & 8191);
        for (int a = 0; a < 3; ++a)
          key = key << 3 | std::uint64_t(leaves ? 0 : nearest(p.normal[a] * 2) + 2);
        std::size_t at = std::size_t(key * 0x9E3779B97F4A7C15ull >> 20) & slots.size() - 1;
        while (slots[at] != UINT32_MAX && keys[slots[at]] != key)
          at = at + 1 & slots.size() - 1;
        if (slots[at] == UINT32_MAX)
          slots[at] = std::uint32_t(keys.size()), keys.push_back(key);
        group[v] = slots[at];
      }
    }
    made = std::uint32_t(keys.size());
    return group;
  }
  // Three bytes for a colour: brightness in 256 steps of 3 percent, and the shares of red and green.
  static std::array<std::uint8_t, 3> pack(vec3 c) {
    const float sum = c.r + c.g + c.b;
    if (sum < .004f)
      return {0, 42, 42};
    const auto part = [&](float v) { return std::uint8_t(std::lround(v / sum * 127)); };
    return {std::uint8_t(std::clamp(std::lround((std::log2(sum) + 8) * 20), 1l, 255l)), part(c.r), part(c.g)};
  }
  static vec3 unpack(std::uint8_t light, std::uint8_t red, std::uint8_t green) {
    const float sum = light ? std::exp2(float(light) / 20 - 8) : 0;
    const vec2 share = vec2(red, green) / 127.f;
    return sum * vec3(share, glm::max(0.f, 1 - share.x - share.y));
  }
  // Neighbours are nearly equal, so the file holds how the step to the next value changes from row to row.
  static void packSurround(const materials::Environment &e, std::vector<std::uint8_t> &out) {
    const std::size_t from = out.size(), half = packedSurround / 2;
    out.resize(from + packedSurround);
    for (std::size_t c = 0, i = from; c < 3; ++c) {
      const auto at = [&](std::size_t x, std::size_t y) { return std::min(e.rgba16f[4 * (y * across + x) + c] + 2u, 0x7bffu) >> 2 << 2; };
      const auto step = [&](std::size_t x, std::size_t y) { return at(x, y) - (x ? at(x - 1, y) : 0); };
      for (std::size_t y = 0; y < down; ++y)
        for (std::size_t x = 0; x < across; ++x, ++i) {
          const auto change = std::int16_t(std::uint16_t(step(x, y) - (y ? step(x, y - 1) : 0)));
          const auto v = std::uint16_t(change << 1 ^ change >> 15);
          out[i] = std::uint8_t(v), out[i + half] = std::uint8_t(v >> 8);
        }
    }
  }
  static materials::Environment unpackSurround(const std::uint8_t *in) {
    materials::Environment e{std::uint32_t(across), std::uint32_t(down), std::vector<std::uint16_t>(4 * across * down, 0x3c00)};
    const std::size_t half = packedSurround / 2;
    for (std::size_t c = 0, i = 0; c < 3; ++c) {
      std::array<std::uint16_t, across> step{};
      for (std::size_t y = 0; y < down; ++y) {
        std::uint16_t value = 0;
        for (std::size_t x = 0; x < across; ++x, ++i) {
          const std::uint32_t v = in[i] | std::uint32_t(in[i + half]) << 8;
          step[x] = std::uint16_t(step[x] + (v >> 1 ^ (0 - (v & 1))));
          value = std::uint16_t(value + step[x]);
          e.rgba16f[4 * (y * across + x) + c] = value;
        }
      }
    }
    return e;
  }
  // Bytes of the same meaning lie together, which packs better.
  void write(const std::filesystem::path &path, const render::Scene &s, std::size_t draws) const {
    std::uint32_t made = 0;
    const auto count = std::uint32_t(bounce.size());
    const auto group = groups(s, draws, count, made);
    std::vector<vec4> light(made, vec4(0)), lamp(made, vec4(0));
    for (std::uint32_t i = 0; i < count; ++i)
      if (group[i] != UINT32_MAX) {
        render::BakedLight b;
        b.bounce = bounce[i];
        light[group[i]] += vec4(render::bakedBounce(b), 1);
        lamp[group[i]] += vec4(lamps[i][0], lamps[i][1], lamps[i][2], lamps[i][3]);
      }
    std::vector<std::uint8_t> out(16);
    const std::uint32_t head[4]{sign, count, made, mark({s.vertices.data(), count})};
    std::memcpy(out.data(), head, sizeof head);
    for (std::size_t plane = 0; plane < 3; ++plane) {
      for (const auto &l : light)
        out.push_back(pack(vec3(l) / l.w)[plane]);
      for (const auto &c : panorama)
        out.push_back(pack(c)[plane]);
    }
    for (int pair = 0; pair < 2; ++pair)
      for (std::uint32_t g = 0; g < made; ++g) {
        const vec4 share = lamp[g] / light[g].w / 17.f;
        out.push_back(std::uint8_t(std::lround(share[2 * pair]) | std::lround(share[2 * pair + 1]) << 4));
      }
    std::vector<vec3> seen; // As the file brings it back.
    for (const auto &c : panorama) {
      const auto p = pack(c);
      seen.push_back(unpack(p[0], p[1], p[2]));
    }
    packSurround(materials::bakeEnvironment(wide, high, seen, sharp, 64), out);
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size()));
    std::printf("%s: %u vertices share %u values, %.1f MB\n", path.filename().string().c_str(), count, made, double(out.size()) / 1e6);
  }
  // False when the file belongs to another arrangement of the pieces.
  bool read(std::span<const std::byte> in, const render::Scene &s, std::size_t draws, std::uint32_t count) {
    std::uint32_t head[4]{}, made = 0;
    if (in.size() < sizeof head)
      return false;
    std::memcpy(head, in.data(), sizeof head);
    if (head[0] != sign || head[1] != count || head[3] != mark({s.vertices.data(), count}))
      return false;
    const auto group = groups(s, draws, count, made);
    const std::size_t sky = wide * high, plane = made + sky;
    if (made != head[2] || in.size() != sizeof head + 3 * plane + 2 * std::size_t(made) + packedSurround)
      return false;
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(in.data()) + sizeof head;
    const auto colour = [&](std::size_t i) { return unpack(bytes[i], bytes[plane + i], bytes[2 * plane + i]); };
    std::vector<std::uint32_t> light(made);
    for (std::uint32_t g = 0; g < made; ++g)
      light[g] = render::bakeLight(colour(g)).bounce;
    const auto *lamp = bytes + 3 * plane;
    bounce.assign(count, 0), lamps.assign(count, {});
    for (std::uint32_t i = 0; i < count; ++i)
      if (const auto g = group[i]; g != UINT32_MAX) {
        bounce[i] = light[g];
        const std::uint8_t a = lamp[g], b = lamp[made + g];
        lamps[i] = {std::uint8_t((a & 15) * 17), std::uint8_t((a >> 4) * 17), std::uint8_t((b & 15) * 17), std::uint8_t((b >> 4) * 17)};
      }
    panorama.resize(sky);
    for (std::size_t i = 0; i < sky; ++i)
      panorama[i] = colour(made + i);
    surround = unpackSurround(lamp + 2 * std::size_t(made));
    return true;
  }
};

#ifndef __EMSCRIPTEN__
// A small ray tracer on the processor. Light starts at the sun, the hole, the glass and the lamps.
class Tracer {
  struct Node {
    vec3 lower;
    std::uint32_t first;
    vec3 upper;
    std::uint32_t count;
  };
  struct Triangle {
    vec3 a, u, v;
    std::uint32_t index;
  };
  const render::Scene &scene;
  std::vector<Node> nodes;
  std::vector<Triangle> triangles;
  std::vector<std::uint8_t> tint;                 // 32 x 32 colours of the glass atlas.
  std::vector<std::uint32_t> corners, materials;  // Of each triangle.
  std::vector<vec3> direct, light, albedo;        // Of each vertex.
  std::vector<vec3> facing, begin;                // Where its rays start, and around which direction.
  std::uint32_t glass, fixed;

public:
  struct Hit {
    float t = 1e9f, u = 0, v = 0;
    std::uint32_t triangle = UINT32_MAX;
    bool back = false;
  };
  struct Strength {
    float glass = 7, glassSeen = 2.0f;
    vec3 sky{7.0f, 11.5f, 14.f}, sun{92, 85, 88};
  } power;

private:
  static float next(std::uint32_t &s) {
    s = s * 747796405u + 2891336453u;
    const std::uint32_t w = ((s >> ((s >> 28) + 4)) ^ s) * 277803737u;
    return float(((w >> 22) ^ w) >> 8) * (1.f / 16777216.f);
  }
  void build(std::uint32_t node, std::uint32_t first, std::uint32_t count) {
    vec3 lo(1e9f), hi(-1e9f), cl(1e9f), ch(-1e9f);
    const auto centre = [](const Triangle &t) { return t.a + (t.u + t.v) / 3.f; };
    for (auto i = first; i < first + count; ++i) {
      const auto &t = triangles[i];
      for (const vec3 p : {t.a, t.a + t.u, t.a + t.v})
        lo = glm::min(lo, p), hi = glm::max(hi, p);
      cl = glm::min(cl, centre(t)), ch = glm::max(ch, centre(t));
    }
    nodes[node] = {lo, first, hi, count};
    if (count <= 4)
      return;
    constexpr int bins = 16;
    float best = 1e30f;
    int axis = -1, cut = 0;
    for (int a = 0; a < 3; ++a) {
      const float width = ch[a] - cl[a];
      if (width < 1e-5f)
        continue;
      std::array<vec3, bins> bl, bh;
      std::array<std::uint32_t, bins> bc{};
      bl.fill(vec3(1e9f)), bh.fill(vec3(-1e9f));
      for (auto i = first; i < first + count; ++i) {
        const auto &t = triangles[i];
        const int b = std::min(bins - 1, int((centre(t)[a] - cl[a]) / width * bins));
        ++bc[std::size_t(b)];
        for (const vec3 p : {t.a, t.a + t.u, t.a + t.v})
          bl[std::size_t(b)] = glm::min(bl[std::size_t(b)], p), bh[std::size_t(b)] = glm::max(bh[std::size_t(b)], p);
      }
      const auto area = [](vec3 l, vec3 h) { const vec3 d = glm::max(h - l, vec3(0)); return d.x * d.y + d.y * d.z + d.z * d.x; };
      for (int c = 1; c < bins; ++c) {
        vec3 l0(1e9f), h0(-1e9f), l1(1e9f), h1(-1e9f);
        std::uint32_t n0 = 0, n1 = 0;
        for (int b = 0; b < bins; ++b)
          if (b < c)
            l0 = glm::min(l0, bl[std::size_t(b)]), h0 = glm::max(h0, bh[std::size_t(b)]), n0 += bc[std::size_t(b)];
          else
            l1 = glm::min(l1, bl[std::size_t(b)]), h1 = glm::max(h1, bh[std::size_t(b)]), n1 += bc[std::size_t(b)];
        const float cost = area(l0, h0) * float(n0) + area(l1, h1) * float(n1);
        if (n0 && n1 && cost < best)
          best = cost, axis = a, cut = c;
      }
    }
    if (axis < 0)
      return;
    const float width = ch[axis] - cl[axis];
    const auto middle = std::partition(triangles.begin() + first, triangles.begin() + first + count, [&](const Triangle &t) {
      return std::min(bins - 1, int((centre(t)[axis] - cl[axis]) / width * bins)) < cut;
    });
    const auto left = std::uint32_t(middle - triangles.begin()) - first;
    const auto child = std::uint32_t(nodes.size());
    nodes.resize(nodes.size() + 2);
    nodes[node].first = child, nodes[node].count = 0;
    build(child, first, left);
    build(child + 1, first + left, count - left);
  }

public:
  // The first draws carry the light. The one called hull only keeps the sky out.
  Tracer(const render::Scene &s, std::uint32_t fixedVertices, std::size_t draws, std::size_t hull, std::uint32_t glassMaterial, std::vector<std::uint8_t> colours)
      : scene(s), tint(std::move(colours)), glass(glassMaterial), fixed(fixedVertices) {
    for (std::size_t d = 0; d <= hull; d = d + 1 == draws ? hull : d + 1)
      for (std::uint32_t i = 0; i < s.draws[d].indexCount; i += 3) {
        const auto *c = &s.indices[s.draws[d].firstIndex + i];
        const vec3 a(s.vertices[c[0]].position), b(s.vertices[c[1]].position), e(s.vertices[c[2]].position);
        triangles.push_back({a, b - a, e - a, std::uint32_t(materials.size())});
        corners.insert(corners.end(), c, c + 3);
        materials.push_back(s.draws[d].material);
      }
    nodes.reserve(triangles.size());
    nodes.resize(1);
    build(0, 0, std::uint32_t(triangles.size()));
    // A corner looks where its large faces look, from a point a little inside the largest one. Its own normal
    // may lean into the next stone where an edge is rounded.
    facing.assign(fixed, vec3(0)), begin.assign(fixed, vec3(0));
    std::vector<float> largest(fixed, 0);
    for (const auto &t : triangles) {
      const vec3 n = glm::cross(t.u, t.v), middle = t.a + (t.u + t.v) / 3.f;
      const float area = glm::length(n);
      for (int k = 0; k < 3; ++k) {
        const auto v = corners[3 * std::size_t(t.index) + k];
        if (v >= fixed)
          continue;
        facing[v] += glm::dot(n, s.vertices[v].normal) < 0 ? -n : n;
        if (area > largest[v])
          largest[v] = area, begin[v] = middle;
      }
    }
    for (std::uint32_t v = 0; v < fixed; ++v) {
      const vec3 p = s.vertices[v].position, own = s.vertices[v].normal, to = begin[v] - p;
      facing[v] = glm::length(facing[v]) > 1e-9f ? glm::normalize(facing[v]) : own;
      const float far = glm::length(to);
      begin[v] = p + (far > 1e-5f ? to * (std::min(.05f, .2f * far) / far) : vec3(0)) + facing[v] * .012f;
    }
    albedo.assign(fixed, vec3(.44f, .42f, .38f));
    for (std::size_t t = 0; t < materials.size(); ++t) {
      const auto &name = s.materials[materials[t]].name;
      const vec3 c = name == "Wood" ? vec3(.07f, .05f, .04f) : name == "Leaf" || name == "Fern" ? vec3(.07f, .13f, .04f) : name == "Dark" || name == "Iron" ? vec3(.03f)
                     : name == "Glass" ? vec3(.05f) : name == "Wax" ? vec3(.7f, .6f, .45f) : vec3(.44f, .42f, .38f);
      for (int k = 0; k < 3; ++k) {
        const auto v = corners[3 * t + k];
        if (v >= fixed)
          continue;
        albedo[v] = c;
        if (s.vertices[v].position.y < .6f && c.x > .3f)
          albedo[v] = glm::mix(vec3(.10f, .14f, .06f), c, glm::clamp(s.vertices[v].position.y / .6f, 0.f, 1.f));
        if (s.vertices[v].position.y < -.05f)
          albedo[v] *= vec3(.35f, .75f, .75f) * std::exp(.5f * s.vertices[v].position.y);
      }
    }
  }
  Hit trace(vec3 o, vec3 d, float far = 1e9f, bool any = false) const {
    Hit hit;
    hit.t = far;
    const vec3 inv = 1.f / glm::mix(d, vec3(1e-9f), glm::lessThan(glm::abs(d), vec3(1e-9f)));
    std::uint32_t stack[64];
    int top = 0;
    stack[top++] = 0;
    const auto enter = [&](const Node &n) {
      const vec3 a = (n.lower - o) * inv, b = (n.upper - o) * inv;
      const vec3 lo = glm::min(a, b), hi = glm::max(a, b);
      const float t0 = std::max({lo.x, lo.y, lo.z, 0.f}), t1 = std::min({hi.x, hi.y, hi.z, hit.t});
      return t0 <= t1 ? t0 : 1e30f;
    };
    while (top) {
      const Node &n = nodes[stack[--top]];
      if (n.count) {
        for (auto i = n.first; i < n.first + n.count; ++i) {
          const auto &t = triangles[i];
          const vec3 p = glm::cross(d, t.v);
          const float det = glm::dot(t.u, p);
          if (std::abs(det) < 1e-12f)
            continue;
          const float f = 1 / det;
          const vec3 s = o - t.a;
          const float u = f * glm::dot(s, p);
          if (u < 0 || u > 1)
            continue;
          const vec3 q = glm::cross(s, t.u);
          const float v = f * glm::dot(d, q);
          if (v < 0 || u + v > 1)
            continue;
          const float w = f * glm::dot(t.v, q);
          if (w > 1e-4f && w < hit.t) {
            hit = {w, u, v, t.index, det < 0};
            if (any)
              return hit;
          }
        }
        continue;
      }
      const float a = enter(nodes[n.first]), b = enter(nodes[n.first + 1]);
      if (a < 1e29f && b < 1e29f) {
        stack[top++] = a < b ? n.first + 1 : n.first;
        stack[top++] = a < b ? n.first : n.first + 1;
      } else if (a < 1e29f)
        stack[top++] = n.first;
      else if (b < 1e29f)
        stack[top++] = n.first + 1;
    }
    return hit;
  }
  static void each(std::size_t count, const std::function<void(std::size_t)> &work) {
    std::atomic<std::size_t> next{0};
    std::vector<std::jthread> pool;
    for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency() / 2); ++i)
      pool.emplace_back([&] {
        for (std::size_t a; (a = next.fetch_add(256)) < count;)
          for (auto j = a; j < std::min(count, a + 256); ++j)
            work(j);
      });
  }
  // What leaves a hit point towards the ray. seen: as the camera sees it, not as it lights the room.
  vec3 radiance(const Hit &h, vec3 d, bool seen = false) const {
    if (h.triangle == UINT32_MAX)
      return d.y > .12f ? power.sky * (seen ? .8f : 1.f) : vec3(0);
    const auto *c = &corners[3 * std::size_t(h.triangle)];
    if (c[0] >= fixed)
      return vec3(0);
    const float w = 1 - h.u - h.v;
    if (materials[h.triangle] == glass) {
      if (h.back)
        return vec3(0);
      const vec2 uv = vec2(scene.vertices[c[0]].uv) * w + vec2(scene.vertices[c[1]].uv) * h.u + vec2(scene.vertices[c[2]].uv) * h.v;
      const int x = std::clamp(int(glm::fract(uv.x) * 32), 0, 31), y = std::clamp(int(glm::fract(uv.y) * 32), 0, 31);
      const auto *t = &tint[std::size_t(3 * (y * 32 + x))];
      const auto linear = [](std::uint8_t v) { return std::pow(float(v) / 255.f, 2.2f); };
      const vec3 paint(linear(t[0]), linear(t[1]), linear(t[2]));
      if (seen)
        return paint * power.glassSeen;
      // Much of the daylight comes through pale glass. Only a part of it takes the strong colours.
      return glm::mix(paint, glm::dot(paint, vec3(.3f, .5f, .2f)) * vec3(.76f, 1.0f, 1.26f), .42f) * power.glass;
    }
    if (h.back && scene.materials[materials[h.triangle]].name != "Leaf" && scene.materials[materials[h.triangle]].name != "Fern")
      return vec3(0);
    const auto one = [&](std::uint32_t v) { return albedo[v] * (direct[v] + light[v]); };
    return one(c[0]) * w + one(c[1]) * h.u + one(c[2]) * h.v;
  }
  RoomLight run() {
    RoomLight out;
    const auto lamp = choir::lamps(Moment(0));
    const vec3 sun = glm::normalize(toSun);
    direct.assign(fixed, vec3(0)), light.assign(fixed, vec3(0));
    out.lamps.assign(fixed, {});
    each(fixed, [&](std::size_t i) {
      const vec3 n = facing[i], p = begin[i];
      std::uint32_t seed = std::uint32_t(i) * 9781u + 17u;
      if (const float c = glm::dot(n, sun); c > 0) {
        int open = 0;
        for (int k = 0; k < 4; ++k)
          open += trace(p, glm::normalize(sun + .03f * vec3(next(seed) - .5f, next(seed) - .5f, next(seed) - .5f)), 1e9f, true).triangle == UINT32_MAX;
        direct[i] += power.sun * (c * float(open) / 4 / glm::pi<float>());
      }
      std::array<float, 4> share{}, nearest{1e9f, 1e9f, 1e9f, 1e9f};
      for (const auto &l : lamp) {
        const vec3 to = l.position - p;
        const float dist = glm::length(to);
        if (dist > l.range)
          continue;
        const float c = glm::dot(n, to) / dist;
        const auto channel = std::size_t(std::max(0, l.bakedLamp));
        if (c < -.25f)
          continue;
        int open = 0;
        for (int k = 0; k < 12; ++k) {
          const vec3 aim = l.position + .14f * vec3(next(seed) * 2 - 1, next(seed) * 2 - 1, next(seed) * 2 - 1);
          const float r = glm::distance(aim, p);
          open += trace(p, (aim - p) / r, r - .02f, true).triangle == UINT32_MAX;
        }
        const float seen = float(open) / 12;
        if (l.bakedLamp >= 0 && dist < nearest[channel])
          nearest[channel] = dist, share[channel] = seen;
        const float fall = glm::max(0.f, 1 - std::pow(dist / l.range, 4.f));
        direct[i] += l.intensity * (glm::max(0.f, c) * seen * fall * fall / (dist * dist + .05f) / glm::pi<float>());
      }
      for (int k = 0; k < 4; ++k)
        out.lamps[i][std::size_t(k)] = std::uint8_t(std::lround(share[std::size_t(k)] * 255));
    });
    for (int pass = 0; pass < 4; ++pass) {
      const int rays = pass == 3 ? 320 : 96;
      std::vector<vec3> gathered(fixed);
      each(fixed, [&](std::size_t i) {
        const vec3 n = facing[i], p = begin[i];
        const vec3 side = glm::normalize(std::abs(n.y) < .9f ? glm::cross(n, vec3(0, 1, 0)) : vec3(1, 0, 0)), up = glm::cross(side, n);
        std::uint32_t seed = std::uint32_t(i) * 7331u + 5u;
        const float shiftA = next(seed), shiftB = next(seed);
        vec3 sum(0);
        float used = 0;
        for (int k = 0; k < rays; ++k) {
          const float a = tau * glm::fract(float(k) * .618034f + shiftA), r2 = (float(k) + shiftB) / float(rays);
          const float r = std::sqrt(r2);
          const vec3 d = glm::normalize(side * (r * std::cos(a)) + up * (r * std::sin(a)) + n * std::sqrt(std::max(1e-4f, 1 - r2)));
          const auto h = trace(p, d);
          // A point inside another stone sees its back faces. It carries no information about the light outside.
          if (h.back && h.t < .25f)
            continue;
          sum += glm::min(radiance(h, d), vec3(24));
          ++used;
        }
        gathered[i] = used > float(rays) * .12f ? sum / used : vec3(-1);
      });
      // Corners that lie inside a stone take the light of their triangle's other corners.
      for (int round = 0; round < 6; ++round) {
        std::vector<vec3> sum(fixed, vec3(0));
        std::vector<float> weight(fixed, 0);
        for (std::size_t t = 0; t < materials.size(); ++t)
          for (int k = 0; k < 3; ++k)
            if (const auto v = corners[3 * t + k]; v < fixed && gathered[v].x < 0)
              for (int j = 1; j < 3; ++j)
                if (const auto w = corners[3 * t + (k + j) % 3]; gathered[w].x >= 0)
                  sum[v] += gathered[w], ++weight[v];
        for (std::size_t v = 0; v < fixed; ++v)
          if (weight[v] > 0)
            gathered[v] = sum[v] / weight[v];
      }
      for (auto &g : gathered)
        g = glm::max(g, vec3(0));
      light = std::move(gathered);
    }
    out.bounce.resize(fixed);
    for (std::size_t i = 0; i < fixed; ++i)
      out.bounce[i] = render::bakeLight(light[i]).bounce;
    // The room as the planetarium sees it, with the lamps as balls of light.
    out.panorama.resize(RoomLight::wide * RoomLight::high);
    each(out.panorama.size(), [&](std::size_t i) {
      std::uint32_t seed = std::uint32_t(i) * 131u + 3u;
      vec3 sum(0);
      const vec3 eye(0, 3.4f, 13);
      for (int k = 0; k < 24; ++k) {
        const float a = tau * ((float(i % RoomLight::wide) + next(seed)) / RoomLight::wide - .5f);
        const float b = glm::pi<float>() * (float(i / RoomLight::wide) + next(seed)) / RoomLight::high;
        const vec3 d(std::cos(a) * std::sin(b), std::cos(b), std::sin(a) * std::sin(b));
        const auto h = trace(eye, d);
        vec3 c = radiance(h, d, true);
        if (d.y < 0 && eye.y / -d.y < h.t) // The water mirrors a part of the room and is dark otherwise.
          c = c * .25f + vec3(.004f, .02f, .02f);
        for (const auto &l : lamp) {
          const vec3 to = l.position - eye;
          const float along = glm::dot(to, d);
          if (along > 0 && along < h.t + .5f && glm::length(to - d * along) < .20f)
            c = l.intensity * 1.6f;
        }
        sum += glm::min(c, vec3(14));
      }
      out.panorama[i] = sum / 24.f;
    });
    return out;
  }
};
#endif
} // namespace choir
