// SPDX-License-Identifier: MIT
// Puts the pieces of pieces.glb together. Copies that stand still are joined into one mesh for each
// material and bay, so every corner can keep its own baked light. Copies that move share one mesh.
#pragma once
#include <raysynapse/render/error-scale.hpp>
#include <raysynapse/render/renderer.hpp>
#include <raysynapse/render/scene.hpp>

#include <algorithm>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace choir {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat3, glm::mat4;

// Where a copy stands. seed varies its colour and its joints.
struct Place {
  std::string_view piece;
  mat4 at{1};
  float seed = 0;
};

class Pieces {
  struct Level {
    std::vector<std::uint32_t> indices;
    float error;
  };
  struct Part {
    std::uint32_t material;
    std::vector<render::Vertex> vertices;
    std::vector<Level> levels; // The first has every triangle.
  };
  std::map<std::string, std::vector<Part>, std::less<>> parts;

public:
  // Simpler versions for the draw with the same index, from fine to coarse. Indices address the scene.
  struct Simpler {
    std::uint32_t firstIndex, indexCount;
    float error;
  };
  render::Scene scene;
  std::vector<std::vector<Simpler>> simpler;
  std::uint32_t fixedVertices = 0; // Baked light covers the vertices before this one.

  explicit Pieces(render::Scene source) {
    source.updateWorld();
    std::vector<std::vector<Level>> levels(source.draws.size());
    for (std::size_t d = 0; d < source.draws.size(); ++d) {
      const auto &draw = source.draws[d];
      levels[d].push_back({{source.indices.begin() + draw.firstIndex, source.indices.begin() + draw.firstIndex + draw.indexCount}, 0});
    }
    for (const auto &l : source.levels)
      levels[l.draw].push_back({{source.levelIndices.begin() + l.firstIndex, source.levelIndices.begin() + l.firstIndex + l.indexCount}, l.error});
    std::vector<std::uint32_t> local(source.vertices.size(), UINT32_MAX);
    for (std::size_t d = 0; d < source.draws.size(); ++d) {
      const auto &node = source.nodes[source.draws[d].node];
      Part part{source.draws[d].material, {}, std::move(levels[d])};
      const mat3 turn(node.world);
      std::vector<std::uint32_t> used;
      for (auto &level : part.levels)
        for (auto &i : level.indices) {
          if (local[i] == UINT32_MAX) {
            local[i] = std::uint32_t(part.vertices.size());
            used.push_back(i);
            auto v = source.vertices[i];
            v.position = vec3(node.world * vec4(v.position, 1));
            v.normal = glm::normalize(turn * v.normal);
            v.tangent = vec4(turn * vec3(v.tangent), v.tangent.w);
            part.vertices.push_back(v);
          }
          i = local[i];
        }
      for (const auto i : used)
        local[i] = UINT32_MAX;
      parts[name(source, source.draws[d].node)].push_back(std::move(part));
    }
    scene.materials = std::move(source.materials);
    scene.textures = std::move(source.textures);
    scene.nodes.push_back({.name = "choir"});
  }
  [[nodiscard]] std::uint32_t material(std::string_view wanted) const {
    const auto found = std::ranges::find(scene.materials, wanted, &render::Material::name);
    if (found == scene.materials.end())
      throw std::runtime_error("pieces.glb has no material " + std::string(wanted) + ". Run author/build.py again");
    return std::uint32_t(found - scene.materials.begin());
  }
  // Joins copies that stand still into one draw for each material.
  void join(std::span<const Place> places) {
    std::map<std::uint32_t, std::vector<std::pair<const Place *, const Part *>>> sorted;
    for (const auto &place : places)
      for (const auto &part : find(place.piece))
        sorted[part.material].push_back({&place, &part});
    for (const auto &[material, copies] : sorted) {
      const auto base = std::uint32_t(scene.vertices.size());
      std::vector<std::uint32_t> starts;
      for (const auto &[place, part] : copies) {
        starts.push_back(std::uint32_t(scene.vertices.size()));
        const mat3 turn(place->at), upright = glm::transpose(glm::inverse(turn));
        const float hand = glm::determinant(turn) < 0 ? -1.f : 1.f;
        // The upper half of the glass atlas holds four tall lights. Every bay shows them in another order.
        const float order = scene.materials[material].name == "Glass" ? std::floor(place->seed * 3.999f) * .25f : 0;
        for (auto v : part->vertices) {
          v.position = vec3(place->at * vec4(v.position, 1));
          v.normal = glm::normalize(upright * v.normal);
          v.tangent = vec4(glm::normalize(turn * vec3(v.tangent)), v.tangent.w * hand);
          v.color.a = .5f + .5f * place->seed;
          if (order > 0 && v.uv.y < .5f)
            v.uv.x = glm::fract(v.uv.x + order);
          scene.vertices.push_back(v);
        }
      }
      render::Draw draw{0, material, 0, 0, vec3(1e9f), vec3(-1e9f)};
      for (auto i = base; i < scene.vertices.size(); ++i) {
        draw.minimum = glm::min(draw.minimum, vec3(scene.vertices[i].position));
        draw.maximum = glm::max(draw.maximum, vec3(scene.vertices[i].position));
      }
      std::vector<Simpler> made;
      for (const float limit : {0.f, .006f, .018f, .05f, .14f}) {
        Simpler level{std::uint32_t(scene.indices.size()), 0, limit};
        for (std::size_t c = 0; c < copies.size(); ++c) {
          const auto &[place, part] = copies[c];
          const float scale = std::cbrt(std::abs(glm::determinant(mat3(place->at))));
          const Level *pick = &part->levels.front();
          for (const auto &l : part->levels)
            if (l.error * scale <= limit)
              pick = &l;
          const bool mirrored = glm::determinant(mat3(place->at)) < 0;
          for (std::size_t i = 0; i < pick->indices.size(); i += 3) {
            scene.indices.push_back(starts[c] + pick->indices[i]);
            scene.indices.push_back(starts[c] + pick->indices[i + (mirrored ? 2 : 1)]);
            scene.indices.push_back(starts[c] + pick->indices[i + (mirrored ? 1 : 2)]);
          }
        }
        level.indexCount = std::uint32_t(scene.indices.size()) - level.firstIndex;
        if (made.empty())
          draw.firstIndex = level.firstIndex, draw.indexCount = level.indexCount;
        else if (level.indexCount > .85f * float(made.back().indexCount)) {
          scene.indices.resize(level.firstIndex);
          continue;
        }
        made.push_back(level);
      }
      made.erase(made.begin());
      scene.draws.push_back(draw);
      simpler.push_back(std::move(made));
    }
    fixedVertices = std::uint32_t(scene.vertices.size());
  }
  // Adds count copies that move. Returns the first draw. Each copy has size(piece) draws in a row.
  std::uint32_t copies(std::string_view piece, std::uint32_t count) {
    const auto first = std::uint32_t(scene.draws.size());
    std::vector<render::Draw> draws;
    std::vector<std::vector<Simpler>> levels;
    for (const auto &part : find(piece)) {
      const auto base = std::uint32_t(scene.vertices.size());
      render::Draw draw{0, part.material, std::uint32_t(scene.indices.size()), std::uint32_t(part.levels.front().indices.size()), vec3(1e9f), vec3(-1e9f)};
      for (const auto &v : part.vertices) {
        scene.vertices.push_back(v);
        draw.minimum = glm::min(draw.minimum, vec3(v.position));
        draw.maximum = glm::max(draw.maximum, vec3(v.position));
      }
      std::vector<Simpler> made;
      for (const auto &l : part.levels) {
        made.push_back({std::uint32_t(scene.indices.size()), std::uint32_t(l.indices.size()), l.error});
        for (const auto i : l.indices)
          scene.indices.push_back(base + i);
      }
      made.erase(made.begin());
      draws.push_back(draw);
      levels.push_back(std::move(made));
    }
    for (std::uint32_t i = 0; i < count; ++i) {
      scene.draws.insert(scene.draws.end(), draws.begin(), draws.end());
      simpler.insert(simpler.end(), levels.begin(), levels.end());
    }
    return first;
  }
  [[nodiscard]] std::uint32_t size(std::string_view piece) const { return std::uint32_t(find(piece).size()); }

private:
  static std::string name(const render::Scene &s, std::uint32_t node) {
    int n = int(node);
    while (s.nodes[std::size_t(n)].parent >= 0 && s.nodes[std::size_t(n)].name.empty())
      n = s.nodes[std::size_t(n)].parent;
    return s.nodes[std::size_t(n)].name;
  }
  [[nodiscard]] const std::vector<Part> &find(std::string_view piece) const {
    const auto found = parts.find(piece);
    if (found == parts.end())
      throw std::runtime_error("pieces.glb has no piece " + std::string(piece) + ". Run author/build.py again");
    return found->second;
  }
};
} // namespace choir
