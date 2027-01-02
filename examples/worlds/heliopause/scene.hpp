// SPDX-License-Identifier: MIT
// Heliopause. A desert, a machine ring and the eclipse that stands in it.
#pragma once
#include "dust.hpp"
#include "gate.hpp"
#include "land.hpp"

#include <raysynapse/render/lights.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/stage/stage.hpp>

#include <array>
#include <optional>

namespace heliopause {
using worlds::Tier, worlds::View;

// The Stage policy, except that the sky casts no shadow. It counts the triangles in the view.
struct Sight : stage::Policy {
  const render::Scene &scene;
  unsigned &triangles;
  Tier tier;
  float time;
  mutable std::optional<render::Frustum> view;
  Sight(const stage::Policy &base, const render::Scene &s, unsigned &count, Tier t, float at) : stage::Policy(base), scene(s), triangles(count), tier(t), time(at) {}
  void begin(const render::FrameView &frame, const render::Frustum &frustum) const {
    stage::Policy::begin(frame, frustum);
    view = frustum;
    triangles = 0;
  }
  void configure(unsigned id, const render::Material &m, render::DrawStyle &style) const {
    stage::Policy::configure(id, m, style);
    if (m.unlit || m.name == shadowless)
      style.castsShadow = false;
    const auto &draw = scene.draws[id];
    // Grains take no time while none is in the air. Medium has fewer than High, and Low fewer again.
    for (const auto &g : grainGroups)
      if (m.name == g.name) {
        style.castsShadow = false;
        style.visible &= time >= g.from && time < g.to && tier >= g.least;
      }
    if (m.name == streamName)
      style.visible &= time > 3 && time < 13.9f;
    if (m.name == waveName)
      style.visible &= time > 8.1f && time < 17.6f;
    if (style.visible && view->intersects(render::worldBounds(draw.minimum, draw.maximum, world(scene, id))))
      triangles += (style.indexCount ? style.indexCount : draw.indexCount) / 3;
  }
};

class Heliopause final : public worlds::World {
  enum Shader : int { skyShader, sandShader, metalShader, stoneShader, dustShader, cableShader };
  stage::Stage stage;
  materials::Environment light = Land::environment();
  std::optional<Land> land;
  std::optional<Gate> ring;
  std::optional<Dust> dust;
  std::vector<render::lights::Light> lamps;
  Tier tier = Tier::high, made = Tier::high; // The tier in use, and the tier that the device was created for.
  gpu::TemporalState active;
  unsigned triangles = 0;

public:
  explicit Heliopause(const worlds::Content &content) {
    const Maps maps(content);
    land.emplace(stage, content, maps, skyShader, sandShader);
    ring.emplace(stage, content, GateShaders{metalShader, stoneShader});
    dust.emplace(stage, maps, *land, dustShader, cableShader);
  }

  // Bright clouds behind the camera light the front of the gate and the land. When the disc covers
  // the sun they go out and the rail takes over, as sixteen lights around the opening. The black hole
  // adds a little of its own. The lamps of the gate light the plates beside them.
  void shine(const Beat &b) {
    lamps.clear();
    lamps.push_back({.position = {-70, 46, 80}, .range = 420, .intensity = glm::mix(vec3(30000, 16500, 8000), vec3(1150, 1400, 2300), b.total), .radius = 6});
    if (b.total > .01f)
      lamps.push_back({.position = {50, 70, 70}, .range = 420, .intensity = vec3(300, 360, 1000) * b.total, .radius = 9});
    if (b.open > .01f)
      lamps.push_back({.position = gate + vec3(0, -4.5f, 5), .range = 36, .intensity = vec3(.62f, .72f, .95f) * (1250 * b.open), .radius = 3});
    if (b.charge > .01f)
      for (int i = 0; i < 16; ++i) {
        const float a = (float(i) + .5f) * pi / 8;
        const vec3 at = gate + vec3(9.7f * std::cos(a), 9.7f * std::sin(a), 1.2f);
        if (at.y > .2f)
          lamps.push_back({.position = at, .range = 24, .intensity = glm::mix(vec3(1, .62f, .34f), vec3(.40f, .72f, 1.25f), b.cold) * (150 * b.charge + 260 * b.burst), .radius = .5f});
      }
    ring->light(lamps, b, tier == Tier::high ? 1.f : tier == Tier::medium ? .4f : 0.f);
  }

  render::Scene &scene() override { return stage.scene(); }

  gpu::Quality quality(Tier t) override {
    made = t;
    gpu::Quality q{.photometric = true};
    q.shaders = {"heliopause_sky", "heliopause_sand", "heliopause_metal", "heliopause_stone", "heliopause_dust", "heliopause_cable"};
    q.fixedMaterials = true; // One shader per material, so the browser compiles only what is drawn.
    q.environment = &light;
    q.outputPass = true;
    q.bloomPyramid = true;
    q.temporalScale = t == Tier::high ? gpu::TemporalScale::native : gpu::TemporalScale::percent67;
    q.fogTile = t == Tier::high ? 8 : t == Tier::medium ? 16 : 0;
    q.fogSlices = t == Tier::high ? 96 : 64;
    q.sunCascades = t == Tier::high ? 4 : t == Tier::medium ? 3 : 2;
    q.pageSize = t == Tier::high ? 1024 : 512;
    q.sunDistance = 260;
    return q;
  }

  bool select(gpu::Pipeline &, Tier t) override {
    tier = t;
    stage.detail(t == Tier::low ? 1.5f : 1.f);
    return t == made; // Fog cells and shadow pages belong to the device.
  }

  void draw(gpu::Pipeline &pipeline, const View &view) override {
    const Beat b = beat(view.time);
    land->update(stage, view, b);
    ring->update(stage, b, view.camera.eye);
    dust->update(stage, view, b, ring->turned());
    (void)stage.sync(pipeline);
    shine(b);
    pipeline.setLights(lamps);

    const float day = 1 - b.total;
    gpu::Lighting sun;
    sun.clear = {0, 0, 0, 1};
    sun.direction = heading(axis, rise);
    sun.radiance = glm::mix(vec3(.03f, .05f, .12f), vec3(9.0f, 4.2f, 1.40f), day);
    sun.exposure = 1;
    gpu::Effects fx;
    fx.finish.filmic = true;
    fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
    fx.finish.bloom = .16f;
    fx.finish.contrast = 1.16f;
    fx.indirect = 0;
    fx.samples = 1;
    fx.continuousLighting = true;
    fx.environmentScale = glm::mix(.9f, .07f, b.total); // The sky dims with the sun.
    if (tier != Tier::low) { // The shaders of the land have haze of their own.
      fx.fog.albedo = glm::mix(vec3(.95f, .64f, .40f), vec3(.40f, .66f, .95f), b.total);
      fx.fog.anisotropy = .62f;
      fx.fog.layerExtinction = .0024f + .0014f * b.swell;
      fx.fog.layerHeight = -.6f;
      fx.fog.layerFalloff = 1.5f;
      // Dust hangs in the opening and before it. It shows the shafts of light, and the sky stays clear.
      const vec3 out = -heading(axis, rise);
      fx.fog.volumes[0] = {gpu::FogShape::sphere, gate + out * 7.f, vec3(17), .0004f - .00035f * b.open + .0019f * day, 9};
      fx.fog.volumes[1] = {gpu::FogShape::sphere, vec3(gate.x, -1, gate.z) + out * vec3(30, 0, 30), vec3(26), .0002f + .0010f * day, 16};
      fx.fog.volumeCount = 2;
      fx.fog.distance = 520;
      fx.fog.ambientScale = .22f;
    }
    pipeline.draw({.camera = view.camera, .width = view.width, .height = view.height, .time = b.t,
                   .sampling = render::Sampling::temporal, .cut = view.cut},
                  sun, fx, Sight(stage.policy(), stage.scene(), triangles, tier, b.t));
    active = pipeline.temporalState();
  }

  std::string state() const override {
    constexpr std::array names{"single", "stock", "shared", "supersampled"};
    return std::string(",\"smoothing\":\"") + names[std::size_t(active.technique)] + "\",\"triangles\":" + std::to_string(triangles) + ",\"fog\":\"" + (tier == Tier::low ? "none" : "volume") +
           "\",\"lights\":" + std::to_string(lamps.size());
  }

  worlds::Pose camera(double t, float aspect) const override { return route(t, aspect); }
  worlds::Pose shot(double t, float aspect, std::string_view name) const override { return heliopause::shot(t, aspect, name); }
};

inline std::unique_ptr<worlds::World> make(const worlds::Content &content) { return std::make_unique<Heliopause>(content); }
} // namespace heliopause
