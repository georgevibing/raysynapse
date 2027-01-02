// SPDX-License-Identifier: MIT
// What stands around the visitor: the building, the slopes below it and the sky. One picture of
// mountains and clouds is the sky, lights the game and shows in brass, glass and polished stone.
#pragma once
#include "host/world.hpp"

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/terrain-layers.hpp>
#include <raysynapse/stage/terrain.hpp>

#include <cmath>
#include <map>
#include <optional>
#include <random>

namespace meridian {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

// The sky picture keeps snow and clouds below its white. All light in the game is darker by as
// much, and the exposure takes it back.
constexpr float headroom = 3.2f;
// The court lies at 0. A ramp in the portico climbs to the hall and the terrace behind it.
constexpr float hall = .42f;
inline float floorAt(float z) { return hall * std::clamp((2.3f - z) / 1.8f, 0.f, 1.f); }

// The Stage policy, except that the sky casts no shadow. The low sun grazes the pennants, and folds
// that shade each other would show the steps of the shadow maps. A plain sheet behind each of them,
// which only the sun can see, casts its shadow instead.
struct Sight : stage::Policy {
  explicit Sight(const stage::Policy &base) : stage::Policy(base) {}
  void configure(unsigned id, const render::Material &m, render::DrawStyle &style) const {
    stage::Policy::configure(id, m, style);
    if (m.unlit || m.name == "Pennant" || m.name == "Braid")
      style.castsShadow = false;
    if (m.name == "Shade")
      style.castsShadow = true;
  }
};

// The small copy of the sky that lights the game.
struct Panorama {
  static constexpr int height = 64, width = 2 * height;
  std::vector<vec3> pixels = std::vector<vec3>(std::size_t(width * height), vec3(.06f));
  static std::size_t index(vec3 way) {
    const float u = std::atan2(way.z, way.x) / glm::two_pi<float>() + .5f;
    const int x = std::clamp(int(u * width), 0, width - 1);
    const int y = std::clamp(int(std::acos(std::clamp(way.y, -1.f, 1.f)) / glm::pi<float>() * height), 0, height - 1);
    return std::size_t(y * width + x);
  }
  [[nodiscard]] vec3 at(vec3 way) const { return pixels[index(way)]; }
  [[nodiscard]] materials::Environment bake() const { return materials::bakeEnvironment(width, height, pixels, 64, 64); }
};

class Scenery {
  static constexpr int side = 129;
  static constexpr float step = 1.6f;
  std::vector<float> heights;
  std::vector<std::uint8_t> weights;
  std::unique_ptr<render::Terrain> slopes;
  std::unique_ptr<stage::TerrainModel> land;
  render::TerrainLayers layers;
  stage::Model skyModel, building;
  stage::Object dome;
  std::vector<stage::Model> loaded;

  static float hash(int x, int z) {
    auto h = std::uint32_t(x) * 374761393u + std::uint32_t(z) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffu) / 65535.f;
  }
  static float noise(vec2 p) {
    const vec2 c = glm::floor(p), f = p - c, s = f * f * (3.f - 2.f * f);
    const int x = int(c.x), z = int(c.y);
    return glm::mix(glm::mix(hash(x, z), hash(x + 1, z), s.x),
                    glm::mix(hash(x, z + 1), hash(x + 1, z + 1), s.x), s.y);
  }
  static float rough(vec2 p) {
    float sum = 0, weight = .5f;
    for (int i = 0; i < 4; ++i, weight *= .5f, p = p * 2.03f + 17.3f)
      sum += weight * (noise(p) - .5f);
    return sum * 2;
  }
  // Metres from the walls of the building.
  static float beyond(vec2 p) {
    return glm::length(glm::max(glm::abs(p - vec2(0, -.8f)) - vec2(8.6f, 26.2f), vec2(0)));
  }

public:
  // The ground falls away under the walls. A few shoulders rise again and carry the trees.
  static float ground(vec2 p) {
    const float d = beyond(p);
    float h = -2.7f - .20f * d - .0006f * d * d;
    constexpr std::array<vec4, 6> shoulders{{{-60, -52, 9.5f, 22},
                                             {66, -30, 8.0f, 20},
                                             {44, 30, 7.5f, 18},
                                             {-44, 34, 7.0f, 18},
                                             {10, -92, 8.0f, 22},
                                             {-20, 80, 12.0f, 26}}};
    for (const auto &s : shoulders)
      h += s.z * std::exp(-glm::dot(p - vec2(s), p - vec2(s)) / (s.w * s.w));
    const float near = glm::smoothstep(0.f, 12.f, d);
    return h + near * (5.4f * rough(p * .040f) + 1.1f * std::abs(rough(p * .17f)));
  }

  void clear(stage::Stage &stage) {
    land.reset();
    slopes.reset();
    for (const auto model : loaded)
      (void)stage.unload(model);
    loaded.clear();
  }

  void load(stage::Stage &stage, const std::filesystem::path &content, int layerShader) {
    clear(stage);
    const auto keep = [&](stage::Model m) { return loaded.emplace_back(m); };
    building = keep(stage.load(host::readFile(content / "models/site.pack"), "site"));
    if (auto *m = stage.material(building, "Shade"))
      m->blend = m->unlit = true, m->base = vec4(0);
    (void)stage.spawn(building);
    auto sky = assets::loadScene(host::readFile(content / "models/sky.pack"), {.sourceName = "sky.pack"});
    std::erase_if(sky.draws, [&](const auto &draw) { return sky.materials[draw.material].name == "Probe"; }); // See environment().
    sky.levels.clear();
    skyModel = keep(stage.load(std::move(sky), "sky"));
    for (auto &m : stage.materials(skyModel))
      m.unlit = true;
    dome = stage.spawn(skyModel);

    auto parts = assets::loadScene(host::readFile(content / "models/land.pack"), {.sourceName = "land.pack"});
    layers = {};
    for (const char *name : {"Grass", "Rock"}) {
      const auto found = std::ranges::find(parts.materials, name, &render::Material::name);
      if (found == parts.materials.end())
        throw std::runtime_error("models/land.glb has no material " + std::string(name) + ". Run land.py again.");
      auto m = *found;
      for (auto *map : {&m.albedo, &m.normal, &m.orm})
        if (*map >= 0) {
          layers.textures.push_back(parts.textures[std::size_t(*map)]);
          *map = int(layers.textures.size()) - 1;
        }
      layers.layers.push_back({std::move(m), name[0] == 'G' ? 5.f : 7.f});
    }
    heights.clear(), weights.clear();
    const float corner = -step * (side - 1) / 2;
    for (int j = 0; j < side; ++j)
      for (int i = 0; i < side; ++i) {
        const vec2 p = corner + step * vec2(i, j);
        const float h = ground(p);
        const vec2 slope(ground(p + vec2(1, 0)) - h, ground(p + vec2(0, 1)) - h);
        const float bare = glm::smoothstep(.42f, .72f, glm::length(slope) + .45f * rough(p * .11f));
        heights.push_back(h);
        const auto rock = std::uint8_t(255 * bare);
        for (const auto w : {std::uint8_t(255 - rock), rock, std::uint8_t(0), std::uint8_t(0)})
          weights.push_back(w);
      }
    render::Heights samples{side, side, step, {corner, 0, corner}, heights};
    samples.weights = weights;
    slopes = std::make_unique<render::Terrain>(samples, render::TerrainSettings{.chunk = 16, .pixelError = 2, .chunks = 96});
    land = std::make_unique<stage::TerrainModel>(
        stage, *slopes, render::Material{.name = "Slopes", .roughness = .95f, .shader = layerShader});
    plant(stage, parts, keep);
  }

  // One part of a file as a scene of its own, with only the pictures it uses.
  static render::Scene only(const render::Scene &all, std::uint32_t draw) {
    render::Scene one;
    one.nodes = all.nodes, one.vertices = all.vertices, one.indices = all.indices, one.levelIndices = all.levelIndices;
    one.draws = {all.draws[draw]}, one.materials = {all.materials[all.draws[draw].material]};
    one.draws[0].material = 0;
    for (auto level : all.levels)
      if (level.draw == draw)
        level.draw = 0, one.levels.push_back(level);
    for (auto *map : {&one.materials[0].albedo, &one.materials[0].normal, &one.materials[0].orm})
      if (*map >= 0) {
        one.textures.push_back(all.textures[std::size_t(*map)]);
        *map = int(one.textures.size()) - 1;
      }
    return one;
  }

  // Each kind of plant is a model of its own and its copies follow each other, so that
  // neighbours draw together.
  template <class Keep> void plant(stage::Stage &stage, const render::Scene &parts, const Keep &keep) {
    struct Spot {
      mat4 at;
      float tone;
    };
    std::map<std::string, std::vector<Spot>, std::less<>> kinds;
    const auto put = [&](std::string_view name, vec2 p, float size, float turn, float sink, float tone) {
      kinds[std::string(name)].push_back({glm::translate(mat4(1), vec3(p.x, ground(p) - sink, p.y)) *
                                              glm::rotate(mat4(1), turn, vec3(0, 1, 0)) * glm::scale(mat4(1), vec3(size)),
                                          tone});
    };
    std::mt19937 random(11);
    const auto any = [&](float a, float b) { return a + (b - a) * float(random() & 0xffffu) / 65535.f; };
    for (int j = -16; j <= 16; ++j)
      for (int i = -16; i <= 16; ++i) {
        const float down = any(-2.4f, 2.4f), across = any(-2.4f, 2.4f); // One by one, for the same trees on both players.
        const vec2 p = 5.6f * vec2(i, j) + vec2(across, down);
        const float d = beyond(p), grove = noise(p * .055f + 9.f) + .35f * noise(p * .19f);
        const float pick = any(0, 1), size = any(.72f, 1.25f), turn = any(0, 6.28f), tone = any(.78f, 1.f);
        if (d < 9)
          continue;
        const float steep = glm::length(vec2(ground(p + vec2(1, 0)), ground(p + vec2(0, 1))) - ground(p));
        // Only tree tops may show above the walls. The mountains stay open.
        const float room = 1.1f + .012f * d - ground(p);
        if (grove > .66f && steep < .75f)
          put(pick < .4f ? "ConiferTall" : pick < .75f ? "ConiferWide" : "ConiferSlim", p, std::min(size, room / 9.5f), turn, .2f, tone);
        else if (pick < .10f + .3f * steep)
          put("RockLarge", p, .45f + .8f * size, turn, .6f, tone);
        else if (pick < .34f)
          put(pick < .26f ? "Bush" : "RockSmall", p, 1.6f * size, turn, .1f, tone);
      }
    for (std::uint32_t i = 0; i < parts.draws.size(); ++i) {
      const auto found = kinds.find(parts.nodes[parts.draws[i].node].name);
      if (found == kinds.end())
        continue;
      const auto model = keep(stage.load(only(parts, i), found->first));
      for (const auto &[at, tone] : found->second)
        (void)stage.tint(stage.spawn(model, at), vec3(tone, tone, tone * .97f));
    }
  }

  // The renderer lights the game with a small copy of the same sky. The build keeps it in the
  // vertex colours of the part Probe.
  static Panorama environment(const std::filesystem::path &content) {
    const auto sky = assets::loadScene(host::readFile(content / "models/sky.pack"), {.sourceName = "sky.pack"});
    Panorama out;
    for (const auto &draw : sky.draws) {
      if (sky.materials[draw.material].name != "Probe")
        continue;
      for (std::uint32_t i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
        const auto &v = sky.vertices[sky.indices[i]];
        out.pixels[Panorama::index(glm::normalize(v.position))] = vec3(v.color);
      }
    }
    return out;
  }

  [[nodiscard]] stage::Model site() const { return building; }
  // After every new renderer.
  void prepare(stage::Stage &stage, gpu::Pipeline &pipeline) const {
    const auto *ground = stage.material(land->model(), "Slopes");
    (void)pipeline.setTerrainLayers(unsigned(ground - stage.scene().materials.data()), layers, *slopes);
  }
  // The sky stays centred on the camera, so its edge never comes closer. light below 1 dims it for
  // an eye that is adapted to a dark room.
  void update(stage::Stage &stage, const render::Perspective &camera, unsigned height, float light) {
    for (auto &m : stage.materials(skyModel))
      m.base = vec4(vec3(light), 1);
    (void)stage.move(dome, glm::scale(glm::translate(mat4(1), camera.eye), vec3(reach)));
    (void)land->update(camera, height);
  }
  static constexpr float reach = 420;
};
} // namespace meridian
