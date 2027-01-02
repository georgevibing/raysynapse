// SPDX-License-Identifier: MIT
// The ground of Heliopause: a fine height grid around the gate inside a wide one with the mesas,
// both from author/land.py, and the sky dome that stays around the camera.
#pragma once
#include "timeline.hpp"

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/terrain.hpp>

#include <cstring>
#include <memory>

namespace heliopause {
using namespace raysynapse;

// The materials of maps.glb with their pictures.
struct Maps {
  render::Scene pack;
  explicit Maps(const worlds::Content &content) : pack(assets::loadScene(content.read("maps.pack"), {.sourceName = "maps.pack"})) {}
  // One material that owns its pictures.
  [[nodiscard]] std::pair<render::Material, std::vector<render::Texture>> take(std::string_view name) const {
    const auto found = std::ranges::find(pack.materials, name, &render::Material::name);
    if (found == pack.materials.end())
      throw std::runtime_error("maps.glb has no material " + std::string(name) + ". Run author/maps.mjs again");
    auto m = *found;
    std::vector<render::Texture> pictures;
    for (auto *map : {&m.albedo, &m.normal, &m.orm})
      if (*map >= 0) {
        pictures.push_back(pack.textures[std::size_t(*map)]);
        *map = int(pictures.size()) - 1;
      }
    return {std::move(m), std::move(pictures)};
  }
};

class Land {
  struct Grid {
    std::uint32_t columns, rows;
    float spacing, x, low, z, scale, unused;
    std::vector<std::uint16_t> codes;
    std::vector<std::uint8_t> weights;
  };
  std::unique_ptr<render::Terrain> grounds[2];
  std::unique_ptr<stage::TerrainModel> models[2];
  stage::Object dome;
  stage::Model sky;

  static Grid read(const std::vector<std::byte> &data, std::size_t &at) {
    Grid g{};
    const auto need = [&](std::size_t n) {
      if (at + n > data.size())
        throw std::runtime_error("land.bin is too short. Run author/land.py again");
    };
    need(32);
    std::memcpy(&g.columns, data.data() + at, 32);
    at += 32;
    if (g.columns < 3 || g.rows < 3 || g.columns > 4097 || g.rows > 4097 || !(g.columns & g.rows & 1u))
      throw std::runtime_error("land.bin has a size that this version cannot read. Run author/land.py again");
    // The masks have every second point of the heights.
    const std::size_t n = std::size_t(g.columns) * g.rows, wide = g.columns / 2 + 1, high = g.rows / 2 + 1, m = wide * high;
    need(2 * n + 4 * m);
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(data.data()) + at;
    g.codes.resize(n), g.weights.resize(4 * n);
    for (std::size_t r = 0; r < g.rows; ++r) {
      std::uint16_t code = 0;
      for (std::size_t i = r * g.columns; i < (r + 1) * g.columns; ++i)
        g.codes[i] = code = std::uint16_t(code + (bytes[i] << 8 | bytes[n + i]));
    }
    std::vector<std::uint8_t> mask(4 * m);
    for (std::size_t k = 0; k < 4; ++k)
      for (std::size_t r = 0; r < high; ++r) {
        std::uint8_t sum = 0;
        for (std::size_t c = 0; c < wide; ++c)
          mask[4 * (r * wide + c) + k] = sum = std::uint8_t(sum + bytes[2 * n + k * m + r * wide + c]);
      }
    for (std::size_t r = 0; r < g.rows; ++r)
      for (std::size_t c = 0; c < g.columns; ++c)
        for (std::size_t k = 0; k < 4; ++k) {
          const auto from = [&](std::size_t row, std::size_t column) { return unsigned(mask[4 * (row * wide + column) + k]); };
          const std::size_t a = r / 2, b = (r + 1) / 2, x = c / 2, y = (c + 1) / 2;
          g.weights[4 * (r * g.columns + c) + k] = std::uint8_t((from(a, x) + from(a, y) + from(b, x) + from(b, y) + 2) / 4);
        }
    at += 2 * n + 4 * m;
    return g;
  }

public:
  Land(stage::Stage &stage, const worlds::Content &content, const Maps &maps, int skyShader, int sandShader) {
    const auto data = content.read("land.bin");
    if (data.size() < 4 || std::memcmp(data.data(), "LAND", 4) != 0)
      throw std::runtime_error("land.bin is not a height file of author/land.py");
    std::size_t at = 4;
    for (int i = 0; i < 2; ++i) {
      const auto g = read(data, at);
      render::Heights h{g.columns, g.rows, g.spacing, {g.x, g.low, g.z}};
      h.codes = g.codes, h.metresPerCode = g.scale, h.weights = g.weights;
      grounds[i] = std::make_unique<render::Terrain>(h, render::TerrainSettings{.chunk = 32, .pixelError = 2, .chunks = i ? 110u : 150u});
      auto [material, pictures] = maps.take("Land");
      material.name = i ? "Plain" : "Dunes", material.shader = sandShader;
      models[i] = std::make_unique<stage::TerrainModel>(stage, *grounds[i], material, std::move(pictures), material.name);
    }
    render::MeshBuilder ball;
    auto [material, pictures] = maps.take("Sky");
    material.shader = skyShader, material.unlit = true, material.doubleSided = true;
    (void)ball.mesh(render::sphere(1, 48, 24), ball.material({.name = "Sky"}));
    auto scene = ball.finish();
    // The way to the other side is a disc in the ring. sky.slang puts it there and opens it from the rim, so
    // both share one program: colour red = 0, uv = (0 at the rim and 1 in the middle, turn).
    constexpr std::uint32_t sides = 128;
    const auto first = std::uint32_t(scene.vertices.size());
    for (std::uint32_t k = 0; k <= sides; ++k)
      for (const float in : {0.f, 1.f}) {
        const float turn = float(k) / sides, r = .5f * (1 - in);
        scene.vertices.push_back({{r * std::cos(2 * pi * turn), r * std::sin(2 * pi * turn), 0}, {0, 0, 1}, {in, turn}, vec4(1, 0, 0, 1), {0, 0, 0, 1}});
      }
    for (std::uint32_t k = 0; k < sides; ++k)
      for (const auto j : {0u, 2u, 3u, 0u, 3u, 1u})
        scene.indices.push_back(first + 2 * k + j);
    scene.draws.front().indexCount = std::uint32_t(scene.indices.size());
    scene.materials.front() = std::move(material);
    scene.textures = std::move(pictures);
    sky = stage.load(std::move(scene), "sky");
    dome = stage.spawn(sky);
  }

  [[nodiscard]] float height(float x, float z) const {
    const auto h = grounds[0]->height(x, z);
    return h ? *h : 0.f;
  }

  void update(stage::Stage &stage, const worlds::View &view, const Beat &beat) {
    for (const auto &m : models)
      (void)m->update(view.camera, view.height);
    for (auto &m : stage.materials(sky))
      m.parameters = {beat.t, beat.total, beat.apart, std::asin(beat.sun.y)};
    for (const auto &model : models)
      for (auto &m : stage.materials(model->model()))
        m.parameters = {view.camera.eye, beat.t};
    (void)stage.move(dome, glm::scale(glm::translate(mat4(1), view.camera.eye), vec3(850)));
  }

  // Light from the whole sky before the eclipse: gold around the sun, dim brown behind.
  static materials::Environment environment() {
    constexpr int height = 64, width = 2 * height;
    std::vector<vec3> pixels(std::size_t(width * height));
    const vec3 sun = heading(axis, .05f);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        const float a = (float(x) + .5f) / width * 2 * pi - pi, e = pi / 2 - (float(y) + .5f) / height * pi;
        const vec3 d(std::cos(a) * std::cos(e), std::sin(e), std::sin(a) * std::cos(e));
        const float away = std::acos(std::clamp(glm::dot(d, sun), -1.f, 1.f));
        const float glow = std::exp(-away / .5f), low = std::exp(-std::abs(e) / .22f);
        vec3 c = vec3(.20f, .085f, .040f) + vec3(1.5f, .72f, .20f) * glow + vec3(.50f, .20f, .055f) * low;
        if (e < 0)
          c = glm::mix(c, vec3(.105f, .036f, .015f), smooth(0, .10f, -e));
        pixels[std::size_t(y * width + x)] = c;
      }
    return materials::bakeEnvironment(width, height, pixels, 64, 64);
  }
};
} // namespace heliopause
