// SPDX-License-Identifier: MIT
// Blue Meridian. A fjord at night below a ringed planet, where a humpback whale leaps.
#pragma once
#include "light.hpp"
#include "sea.hpp"
#include "spray.hpp"

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>

namespace meridian {
using worlds::Pose, worlds::Tier, worlds::View;

// A browser needs seconds to compile a surface shader, a small one as long as a larger one. So surfaces that need nearly
// the same share one, and each brings its kind along.
enum Shader : int { landShader, solidShader, skyShader, seaShader, veilShader };
inline const std::vector<std::string> shaders{"fjord_land", "fjord_solid", "fjord_sky", "fjord_sea", "fjord_veil"};
enum Kind : int { builtKind = 0, whaleKind = 1, waterKind = 0, iceKind = 1, sprayKind = 0, auroraKind = 1 };
// parameters.w of a material. Sight adds the time of the frame, see takeKind in shaders/air.slang.
constexpr vec4 kind(Kind k) { return {0, 0, 0, 32.f * float(k)}; }

// Every shader of the fjord needs the eye and the time. The sky and the water cast no shadow.
struct Sight : stage::Policy {
  vec4 eye;
  Sight(const stage::Policy &base, vec4 e) : stage::Policy(base), eye(e) {}
  void configure(unsigned id, const render::Material &m, render::DrawStyle &style) const {
    stage::Policy::configure(id, m, style);
    style.parameters = eye + vec4(0, 0, 0, m.parameters.w);
    if (m.unlit || m.blend || (m.shader == seaShader && m.parameters.w == kind(waterKind).w))
      style.castsShadow = false;
  }
};

class Fjord final : public worlds::World {
  stage::Stage stage{{}, stage::Skin::gpu};
  worlds::Content files;
  // The surroundings for soft light and for what the water cannot find on the screen: sky, mountains and glacier as
  // author/surroundings.py has put them together from views of this scene.
  materials::Environment light;
  render::Scene sheets;
  stage::Model land, ice, dome, sea, lights, body, splash, house, blades, ship;
  stage::Object sky, curtains, animal, rotor, boat;
  std::vector<render::lights::Light> lamps;
  Tier tier = Tier::high, built = Tier::high; // The requested tier, and the tier that the device was created for.
  gpu::TemporalState active;
  double now = 0;
  mutable bool bare = false; // Plain light without a finish, to bake the surroundings from.
  std::optional<Body> joints;

  // Gives the materials that carry the name of a material in the source its maps and factors. MeshBuilder does not take
  // the packed formats.
  static render::Scene dress(render::Scene &&mesh, const render::Scene &source) {
    for (auto &m : mesh.materials) {
      const auto found = std::ranges::find_if(source.materials, [&](const auto &x) { return m.name.starts_with(x.name); });
      if (found == source.materials.end())
        continue;
      const auto take = [&](int from, int &to) {
        if (from >= 0)
          to = int(mesh.textures.size()), mesh.textures.push_back(source.textures[std::size_t(from)]);
      };
      take(found->albedo, m.albedo), take(found->normal, m.normal), take(found->orm, m.orm);
      m.roughness = found->roughness, m.metallic = found->metallic;
    }
    return std::move(mesh);
  }
  // Rooms and lamps shine by themselves, the rest of the station is the stock surface behind the air of the fjord.
  void finish(stage::Model model) {
    for (auto &m : stage.materials(model)) {
      m.shader = solidShader, m.parameters = kind(builtKind);
      if (m.name == "Glow")
        m.unlit = true, m.emissive = vec3(1);
    }
  }

public:
  explicit Fjord(const worlds::Content &content)
      : files(content), light(baked::unpack(content.read("light.bin"))), sheets(assets::loadScene(content.read("sheets.pack"), {.sourceName = "sheets.pack"})) {
    land = stage.load(content.read("land.pack"), "land");
    for (auto &m : stage.materials(land))
      m.shader = landShader;
    (void)stage.spawn(land);
    ice = stage.load(content.read("ice.pack"), "ice");
    for (auto &m : stage.materials(ice))
      m.shader = seaShader, m.parameters = kind(iceKind), m.displacement = 2;
    (void)stage.spawn(ice);
    {
      render::MeshBuilder m;
      (void)m.mesh(waterGrid(300), m.material({.name = "Water", .shader = seaShader, .parameters = kind(waterKind), .displacement = 1.8f}));
      sea = stage.load(dress(m.finish(), sheets), "sea");
      (void)stage.spawn(sea);
    }
    {
      render::MeshBuilder m;
      (void)m.mesh(render::sphere(860, 64, 32), m.material({.name = "Sky", .doubleSided = true, .unlit = true, .shader = skyShader}));
      dome = stage.load(dress(m.finish(), sheets), "sky");
      sky = stage.spawn(dome);
    }
    {
      render::MeshBuilder m;
      const auto look = m.material({.name = "Aurora", .blend = true, .doubleSided = true, .unlit = true, .shader = veilShader, .parameters = kind(auroraKind), .displacement = 30});
      static constexpr std::array<Fold, 11> main{{{-86, 33, 56, .2f}, {-64, 30, 54, .8f}, {-48, 25.6f, 50, 1}, {-38, 23.2f, 47, 1}, {-32.8f, 21.4f, 45, .95f}, {-26.9f, 20.3f, 43, 1},
                                                  {-20.5f, 19.4f, 41, .95f}, {-15.7f, 19.1f, 39, 1}, {-10.7f, 16.6f, 34, .95f}, {-5.5f, 14.0f, 28, .8f}, {.4f, 10.6f, 21, .1f}}};
      static constexpr std::array<Fold, 6> second{{{-23, 30, 50, .0f}, {-18.6f, 26.2f, 48, 1}, {-15.9f, 24.4f, 46, 1}, {-13.1f, 24.0f, 44, .9f}, {-9.7f, 22.8f, 40, .5f}, {-7, 21, 36, 0}}};
      static constexpr std::array<Fold, 4> third{{{-60, 17, 34, .0f}, {-42, 15, 31, .35f}, {-24, 11, 25, .3f}, {-9, 7, 17, 0}}};
      (void)m.mesh(curtain(third, 830, 80, .7f), look);
      (void)m.mesh(curtain(main, 815, 220, 0), look);
      (void)m.mesh(curtain(second, 800, 90, .37f), look);
      lights = stage.load(dress(m.finish(), sheets), "aurora");
      curtains = stage.spawn(lights);
    }
    {
      body = stage.load(content.read("whale.pack"), "whale");
      for (auto &m : stage.materials(body))
        m.shader = solidShader, m.parameters = kind(whaleKind);
      animal = stage.spawn(body);
      joints.emplace(stage.rig(body));
    }
    {
      render::MeshBuilder m;
      const Spray parts = spray(Skin(*stage.rig(body), *joints));
      (void)m.mesh(parts.water, m.material({.name = "Spray", .cutoff = .01f, .doubleSided = true, .shader = veilShader, .parameters = kind(sprayKind), .displacement = 24}));
      (void)m.mesh(parts.mist, m.material({.name = "Spray mist", .blend = true, .doubleSided = true, .shader = veilShader, .parameters = kind(sprayKind), .displacement = 24}));
      splash = stage.load(dress(m.finish(), sheets), "spray");
      (void)stage.spawn(splash);
    }
    {
      const auto read = [&](const char *name) { return assets::loadScene(content.read(name), {.sourceName = name}); };
      const auto source = read("station.pack");
      house = stage.load(content.read("station.pack"), "station");
      blades = stage.load(dress(read("rotor.pack"), source), "rotor");
      ship = stage.load(dress(read("boat.pack"), source), "boat");
      for (const auto model : {house, blades, ship})
        finish(model);
      (void)stage.move(stage.spawn(house), platform());
      rotor = stage.spawn(blades), boat = stage.spawn(ship);
      const auto lamp = [&](vec3 at, vec3 colour, float range) { lamps.push_back({.position = vec3(platform() * vec4(at, 1)), .range = range, .intensity = colour, .radius = .1f}); };
      constexpr vec3 warm(1, .55f, .22f);
      for (const float x : {-13.9f, -4.5f, 3.5f, 13.9f})
        lamp({x, 2.3f, 5.6f}, warm * 20.f, 90); // Far enough for long gold strips on the water.
      lamp({9.4f, -2.7f, 5.7f}, warm * 16.f, 14);
      for (const float x : {-10.2f, -2.f, 5.6f}) // Light from the windows falls on the deck.
        lamp({x, 1.9f, 1.5f}, warm * 6.f, 9);
      lamp({-6.6f, 9.8f, -2.6f}, vec3(1, .03f, .02f) * 9.f, 14);
    }
  }

  // Position of the station. Its long side runs along x and its front faces the camera.
  static mat4 platform() { return glm::translate(mat4(1), {-48, 5.3f, -85}) * glm::rotate(mat4(1), .515f, vec3(0, 1, 0)); }

  render::Scene &scene() override { return stage.scene(); }

  // High draws every pixel, traces reflections on the screen finely and shades contacts. Medium draws two thirds of the
  // pixels and traces coarsely. Low reflects the baked panorama of the sky and the land only.
  gpu::Quality quality(Tier t) override {
    built = t;
    gpu::Quality q{.photometric = true};
    q.shaders = shaders;
    q.fixedMaterials = true; // One shader per material, so the browser compiles only what is drawn.
    q.environment = &light;
    q.skinning = stage.skinning();
    q.outputPass = true;
    q.bloomPyramid = true;
    q.screenReflections = t != Tier::low;
    q.ambientOcclusion = true; // Only High shades contacts. The others keep the same large programs, so a change of level does not wait for new ones.
    q.sunCascades = t == Tier::low ? 2 : 3;
    q.sunDistance = 120;
    q.pageSize = t == Tier::high ? 1024 : 512;
    q.temporalScale = t == Tier::high ? gpu::TemporalScale::native : gpu::TemporalScale::percent67;
    return q;
  }
  bool select(gpu::Pipeline &, Tier t) override {
    tier = t;
    return t == built;
  }

  void draw(gpu::Pipeline &pipeline, const View &view) override {
    const float t = float(view.time);
    now = view.time;
    const vec3 eye = view.camera.eye;
    const auto here = glm::translate(mat4(1), eye);
    (void)stage.move(sky, here);
    (void)stage.move(curtains, here);
    (void)stage.move(animal, whale(t).place());
    (void)stage.player(animal)->drive(joints->pose(t));
    // Six turns of the blades in one loop. The boat rides on the same waves as the water.
    (void)stage.move(rotor, platform() * glm::translate(mat4(1), {12.6f, 9.55f, -1.72f}) * glm::rotate(mat4(1), -tau * 6 * t / loop, vec3(0, 0, 1)));
    const vec2 berth(-29.5f, -72.5f);
    const vec3 w = swell(berth, t);
    (void)stage.move(boat, glm::translate(mat4(1), {berth.x, w.y, berth.y}) * glm::rotate(mat4(1), .42f, vec3(0, 1, 0)) *
                               glm::rotate(mat4(1), 1.6f * w.x, vec3(0, 0, 1)) * glm::rotate(mat4(1), -2.4f * w.z, vec3(1, 0, 0)));
    pipeline.setLights(lamps);
    (void)stage.update(0);
    (void)stage.sync(pipeline);
    gpu::Lighting key;
    key.clear = {.003f, .006f, .012f, 1};
    key.direction = glm::normalize(vec3(.66f, .50f, .56f));
    key.radiance = vec3(.12f, .47f, 1.0f) * 4.8f;
    gpu::Effects fx;
    fx.finish.filmic = true;
    fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
    fx.finish.bloom = .28f;
    fx.finish.contrast = 1.3f;
    fx.finish.saturation = 1.12f;
    fx.finish.sharpen = .45f;
    fx.indirect = 0;
    fx.samples = 1;
    fx.continuousLighting = true;
    fx.reflections = 1;
    fx.environmentScale = 1.25f;
    // The screen gives the near things. Mountains, glacier and sky come from the baked surroundings.
    if (tier != Tier::low)
      fx.screenReflections = {.maxRoughness = .55f, .maxDistance = 170, .maxThickness = 3, .edgeFade = .12f, .quality = tier == Tier::high ? gpu::ReflectionQuality::high : gpu::ReflectionQuality::medium};
    if (tier == Tier::high)
      fx.ambientOcclusion = {.enabled = true, .radius = 1.2f, .strength = .85f};
    if (bare)
      fx.finish = {}, fx.reflections = 0;
    auto camera = view.camera;
    camera.nearClip = .2f;
    camera.farClip = 1700;
    pipeline.draw({.camera = camera, .width = view.width, .height = view.height, .time = t,
                   .sampling = render::Sampling::temporal, .cut = view.cut}, key, fx, Sight(stage.policy(), vec4(eye, t)));
    active = pipeline.temporalState();
  }

  Pose camera(double t, float aspect) const override { return route(float(t), aspect); }
  Pose shot(double t, float aspect, std::string_view variant) const override {
    if (variant.empty())
      return route(float(t), aspect);
    if (variant == "head")
      return beside(float(t), aspect);
    if (variant == "shore")
      return ashore(float(t), aspect);
    if (variant.starts_with("around") && variant.size() == 7)
      return bare = true, around(variant[6] - '0');
    throw std::invalid_argument("Blue Meridian has the cameras head and shore, not " + std::string(variant));
  }
  std::string state() const override {
    constexpr std::array names{"single", "stock", "shared", "supersampled"};
    const Whale w = whale(float(now));
    return std::string(",\"smoothing\":\"") + names[std::size_t(active.technique)] + "\",\"reflections\":\"" +
           (tier == Tier::low ? "panorama" : tier == Tier::medium ? "screen, medium" : "screen, high") + "\",\"contactShade\":" + (tier == Tier::high ? "true" : "false") +
           ",\"lights\":" + std::to_string(lamps.size()) + ",\"whale\":[" + std::to_string(w.at.x) + "," + std::to_string(w.at.y) + "," + std::to_string(w.at.z) + "]";
  }
#ifndef __EMSCRIPTEN__
  // around.bin to light.bin, see light.hpp.
  void author(const std::filesystem::path &folder) override {
    const auto packed = baked::pack(files.read("around.bin"));
    std::ofstream out(folder / "light.bin", std::ios::binary);
    if (!out.write(reinterpret_cast<const char *>(packed.data()), std::streamsize(packed.size())))
      throw std::runtime_error("Cannot write light.bin");
  }
#endif
};

inline std::unique_ptr<worlds::World> make(const worlds::Content &content) { return std::make_unique<Fjord>(content); }
} // namespace meridian
