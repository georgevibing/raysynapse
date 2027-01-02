// SPDX-License-Identifier: MIT
// The models from author/gate.py and author/props.py: the gate with a part that stands, the drive
// that turns and the vanes that turn against it, and what lies in the desert.
#pragma once
#include "timeline.hpp"

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/lights.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <span>
#include <tuple>

namespace heliopause {
using namespace raysynapse;

// The draws below one node of a pack as a scene of their own. Copies of a mesh follow each other,
// so that they are drawn together.
inline render::Scene branch(const render::Scene &all, std::string_view root) {
  render::Scene out;
  std::map<std::uint32_t, std::uint32_t> materials; // Only what these draws use comes along.
  std::map<int, int> pictures;
  const auto material = [&](std::uint32_t id) {
    const auto [at, fresh] = materials.try_emplace(id, std::uint32_t(out.materials.size()));
    if (fresh) {
      auto m = all.materials[id];
      for (auto *map : {&m.albedo, &m.normal, &m.orm})
        if (*map >= 0) {
          const auto [where, first] = pictures.try_emplace(*map, int(out.textures.size()));
          if (first)
            out.textures.push_back(all.textures[std::size_t(*map)]);
          *map = where->second;
        }
      out.materials.push_back(std::move(m));
    }
    return at->second;
  };
  const auto under = [&](int node) {
    for (; node >= 0; node = all.nodes[std::size_t(node)].parent)
      if (all.nodes[std::size_t(node)].name == root)
        return true;
    return false;
  };
  std::vector<std::uint32_t> order;
  for (std::uint32_t i = 0; i < all.draws.size(); ++i)
    if (under(int(all.draws[i].node)))
      order.push_back(i);
  if (order.empty())
    throw std::runtime_error("The model has nothing below the node " + std::string(root) + ". Run the author scripts again");
  std::ranges::stable_sort(order, {}, [&](std::uint32_t i) { return std::tuple(all.draws[i].material, all.draws[i].firstIndex); });
  std::map<std::uint32_t, std::uint32_t> ranges; // First index in the pack to first index here.
  std::vector<std::uint32_t> moved(all.vertices.size(), UINT32_MAX);
  const auto vertex = [&](std::uint32_t v) {
    if (moved[v] == UINT32_MAX) {
      moved[v] = std::uint32_t(out.vertices.size());
      out.vertices.push_back(all.vertices[v]);
    }
    return moved[v];
  };
  std::map<std::uint32_t, std::uint32_t> levels;
  for (const auto i : order) {
    auto draw = all.draws[i];
    const auto [at, fresh] = ranges.try_emplace(draw.firstIndex, std::uint32_t(out.indices.size()));
    if (fresh)
      for (std::uint32_t k = 0; k < draw.indexCount; ++k)
        out.indices.push_back(vertex(all.indices[draw.firstIndex + k]));
    draw.firstIndex = at->second;
    out.nodes.push_back({all.nodes[draw.node].name, -1, all.nodes[draw.node].world, all.nodes[draw.node].world});
    draw.node = std::uint32_t(out.nodes.size()) - 1;
    draw.material = material(draw.material);
    for (auto level : all.levels) {
      if (level.draw != i)
        continue;
      const auto [where, first] = levels.try_emplace(level.firstIndex, std::uint32_t(out.levelIndices.size()));
      if (first)
        for (std::uint32_t k = 0; k < level.indexCount; ++k)
          out.levelIndices.push_back(vertex(all.levelIndices[level.firstIndex + k]));
      level.firstIndex = where->second;
      level.draw = std::uint32_t(out.draws.size());
      out.levels.push_back(level);
    }
    out.draws.push_back(draw);
  }
  return out;
}

// A lamp of the models. It lights the plates beside it.
struct Lamp {
  vec3 position{0};
  float size = 0, tone = 0; // Longest side in metres and the tone that sets its rhythm in metal.slang.
  bool hub = false;
};

// Every closed piece of the lamp material is one lamp. The largest come first.
inline std::vector<Lamp> lampsOf(const render::Scene &scene) {
  std::vector<Lamp> out;
  for (const auto &draw : scene.draws) {
    if (scene.materials[draw.material].name != "Lamp")
      continue;
    std::map<std::uint32_t, std::uint32_t> above; // Union of the corners of each triangle.
    const auto root = [&](std::uint32_t v) {
      while (above.try_emplace(v, v).first->second != v)
        v = above[v] = above[above[v]];
      return v;
    };
    // Corners with the same place belong together, although their normals differ.
    std::map<std::tuple<int, int, int>, std::uint32_t> places;
    const auto place = [&](std::uint32_t v) {
      const vec3 p = scene.vertices[v].position * 500.f;
      return places.try_emplace({int(std::lround(p.x)), int(std::lround(p.y)), int(std::lround(p.z))}, v).first->second;
    };
    for (std::uint32_t k = 0; k + 2 < draw.indexCount; k += 3) {
      const auto a = place(scene.indices[draw.firstIndex + k]);
      for (const auto j : {1u, 2u})
        above[root(place(scene.indices[draw.firstIndex + k + j]))] = root(a);
    }
    std::map<std::uint32_t, std::pair<vec3, vec3>> boxes;
    for (const auto &entry : places) {
      const vec3 p = scene.vertices[entry.second].position;
      auto &box = boxes.try_emplace(root(entry.second), p, p).first->second;
      box = {glm::min(box.first, p), glm::max(box.second, p)};
    }
    const mat4 world = scene.nodes[draw.node].world;
    for (const auto &[id, box] : boxes) {
      const vec3 size = box.second - box.first;
      const auto color = scene.vertices[id].color;
      out.push_back({vec3(world * vec4((box.first + box.second) * .5f, 1)), std::max({size.x, size.y, size.z}), color.b, color.a > .1f});
    }
  }
  std::ranges::stable_sort(out, std::greater{}, &Lamp::size);
  return out;
}

struct GateShaders {
  int metal, stone;
};
inline constexpr std::string_view shadowless = "Shadowless"; // Name of a material whose draws cast no shadow.

class Gate {
  std::array<stage::Model, 4> models;
  std::array<std::vector<Lamp>, 4> lamps;
  stage::Object drive, vanes;
  float angle = 0; // Of the drive, in radians.
  int laps = 0, stone;

public:
  Gate(stage::Stage &stage, const worlds::Content &content, GateShaders shaders) : stone(shaders.stone) {
    const auto kit = assets::loadScene(content.read("kit.pack"), {.sourceName = "kit.pack"});
    constexpr std::array names{"Stand", "Drive", "Vanes", "Props"};
    for (std::size_t i = 0; i < names.size(); ++i) {
      auto part = branch(kit, names[i]);
      for (auto &m : part.materials) {
        m.shader = m.name == "Stone" || m.name == "Rock" ? shaders.stone : shaders.metal;
        m.base = vec4(1);
      }
      // The walkways in the opening cast no shadow. It would lie on the dunes as a picture of a railing.
      for (auto &draw : part.draws)
        if (part.nodes[draw.node].name.starts_with("Gantry") && part.materials[draw.material].name == "Metal") {
          auto open = part.materials[draw.material];
          open.name = shadowless;
          part.materials.push_back(std::move(open));
          draw.material = std::uint32_t(part.materials.size()) - 1;
        }
      lamps[i] = lampsOf(part);
      models[i] = stage.load(std::move(part), std::string("gate ") + names[i]);
      const auto object = stage.spawn(models[i], i < 3 ? glm::translate(mat4(1), gate) : mat4(1));
      if (i == 1 || i == 2)
        (i == 1 ? drive : vanes) = object;
    }
  }

  // The same rhythm as in metal.slang, without the flicker.
  static float rhythm(const Lamp &lamp, float t) {
    const float pick = glm::fract(lamp.tone * 37.7f);
    if (!lamp.hub && pick > .84f)
      return 0; // A broken lamp.
    return !lamp.hub && pick < .12f && glm::fract(t * 18 / loop + lamp.tone * 9) < .5f ? 0.f : 1.f;
  }

  // Adds a small light before each of the largest lamps, up to share of all of them.
  void light(std::vector<render::lights::Light> &out, const Beat &b, float share) const {
    for (std::size_t i = 0; i < lamps.size(); ++i) {
      const mat4 world = i == 3 ? mat4(1) : glm::translate(mat4(1), gate) * glm::rotate(mat4(1), i == 1 ? angle : 0.f, vec3(0, 0, 1));
      const auto count = std::size_t(float(lamps[i].size()) * share);
      for (const auto &lamp : std::span(lamps[i]).first(count)) {
        const float power = rhythm(lamp, b.t) * (lamp.hub ? .5f + b.charge : 1.f + .5f * b.total);
        // Only the front of the gate can be seen, so the light stands before the lamp.
        const vec3 at = vec3(world * vec4(lamp.position + vec3(0, 0, i == 3 ? 0.f : lamp.hub ? .55f : .38f), 1));
        if (power > 0 && at.y > -.5f)
          out.push_back({.position = at, .range = 3.4f, .intensity = glm::mix(vec3(1, .44f, .10f), vec3(.52f, .80f, 1.1f), b.cold) * (1.9f * power * std::clamp(lamp.size, .15f, .8f)), .radius = .08f});
      }
    }
  }

  [[nodiscard]] float turned() const { return angle; }

  void update(stage::Stage &stage, const Beat &b, vec3 eye) {
    const mat4 middle = glm::translate(mat4(1), gate);
    // A quarter turn brings every sector to a like one, so the loop closes. The drive still turns
    // on instead of jumping back: a jump would restart the smoothing of the picture.
    const float before = angle - float(laps) * pi / 2;
    if (std::abs(b.drive - before) > pi / 4)
      laps = (laps + (b.drive < before ? 1 : 7)) % 8;
    angle = b.drive + float(laps) * pi / 2;
    (void)stage.move(drive, middle * glm::rotate(mat4(1), angle, vec3(0, 0, 1)));
    // 64 vanes: eight of them pass while the drive makes its quarter turn.
    (void)stage.move(vanes, middle * glm::rotate(mat4(1), -angle * .5f, vec3(0, 0, 1)));
    for (std::size_t i = 0; i < models.size(); ++i)
      for (auto &m : stage.materials(models[i]))
        m.parameters = m.shader == stone ? vec4(eye, b.total) : vec4(b.t, b.total, b.charge, m.name == "Rail" ? 3 : m.name == "Lamp" ? 2 : i == 1 || i == 2 ? 1 : 0);
  }
};
} // namespace heliopause
