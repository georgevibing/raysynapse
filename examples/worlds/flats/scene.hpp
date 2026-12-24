// SPDX-License-Identifier: MIT
// Salt Flats. A driver and a car on a turntable at sunset. The table turns once in 18 seconds and the
// camera turns with it, so the sun and the sky go once round a face, hair, eyes, cloth, steel and paint.
// Everything draws with stock materials. The settings are in dress() and quality().
#pragma once
#include "../world.hpp"

#include <engine/materials/environment.hpp>
#include <engine/materials/sky.hpp>
#include <engine/render/mesh.hpp>
#include <engine/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace flats {
using namespace engine;
using glm::vec3, glm::mat4;
using worlds::Pose, worlds::Tier, worlds::View;
constexpr float turn = 2 * std::numbers::pi_v<float>;

// The sun stands at +X in the picture of the sky. author/sky.py lights the salt with the same numbers.
constexpr vec3 sunlight{5.2f, 2.75f, 1.25f};
constexpr float rise = glm::radians(9.f);
constexpr float table = .14f; // Height of the turntable in metres.
const vec3 driverAt{1.42f, table, .95f}, carAt{-.62f, table, -.2f};

inline mat4 tableAt(double t) { return glm::rotate(mat4(1), turn * float(t / worlds::loop), vec3(0, 1, 0)); }

// The camera's way on the table. It is closed, so the end of the loop meets its start.
struct Key {
  float t;
  vec3 eye, target;
  float fov;
};
constexpr std::array<Key, 7> keys{{
    {0, {2.24f, 1.62f, 1.98f}, {1.40f, 1.655f, .97f}, 21},
    {3.4f, {1.72f, 1.60f, 2.24f}, {1.40f, 1.655f, .96f}, 20},
    {6.2f, {1.36f, 1.30f, 3.30f}, {.55f, 1.12f, .80f}, 31},
    {9.0f, {.10f, .86f, 4.10f}, {-.35f, .74f, 1.0f}, 34},
    {11.6f, {2.9f, 1.05f, 4.7f}, {.05f, .86f, .1f}, 36},
    {14.2f, {4.9f, 1.42f, 3.3f}, {.35f, .98f, .25f}, 33},
    {16.3f, {3.25f, 1.60f, 2.35f}, {1.25f, 1.48f, .92f}, 26},
}};

inline Pose route(double at, float aspect) {
  const float t = float(at);
  std::size_t i = keys.size() - 1;
  for (std::size_t k = 0; k + 1 < keys.size(); ++k)
    if (t >= keys[k].t && t < keys[k + 1].t)
      i = k;
  const auto key = [](std::ptrdiff_t k) {
    const auto n = std::ptrdiff_t(keys.size());
    Key out = keys[std::size_t((k % n + n) % n)];
    out.t += float(worlds::loop) * float(k < 0 ? -1 : k / n);
    return out;
  };
  const auto k = std::ptrdiff_t(i);
  const Key a = key(k - 1), b = key(k), c = key(k + 1), d = key(k + 2);
  const float u = (t - b.t) / (c.t - b.t);
  // A cubic through the keys whose speed at each key is that of its two neighbours.
  const auto blend = [&](auto p, auto q, auto r, auto s) {
    const auto m = (r - p) * ((c.t - b.t) / (c.t - a.t)), n = (s - q) * ((c.t - b.t) / (d.t - b.t));
    const float u2 = u * u, u3 = u2 * u;
    return q * (2 * u3 - 3 * u2 + 1) + m * (u3 - 2 * u2 + u) + r * (3 * u2 - 2 * u3) + n * (u3 - u2);
  };
  Pose pose;
  pose.eye = blend(a.eye, b.eye, c.eye, d.eye);
  pose.target = blend(a.target, b.target, c.target, d.target);
  pose.fov = blend(a.fov, b.fov, c.fov, d.fov);
  if (aspect < 1.6f) // A narrow window sees more above and below.
    pose.fov = glm::degrees(2 * std::atan(std::tan(glm::radians(pose.fov) / 2) * std::min(1.9f, 1.6f / aspect)));
  pose.speed = 1.5f;
  return pose;
}
inline Pose onTable(Pose pose, double t) {
  const mat4 m = tableAt(t);
  pose.eye = vec3(m * glm::vec4(pose.eye, 1));
  pose.target = vec3(m * glm::vec4(pose.target, 1));
  return pose;
}

// The film: five shots with real lenses, on the table like the route. The eyes, the headlight and the
// front wheel are places in the models. A key without a focus is sharp at its target.
constexpr vec3 eyes{1.455f, 1.695f, 1.06f}, headlight{.12f, .80f, 1.93f}, rim{.32f, .50f, 1.15f};
constexpr std::array<camera::Key, 3> pull{{ // From the headlight to the driver behind it.
    {.at = 0, .eye = {-.55f, .98f, 3.25f}, .target = {.55f, 1.05f, 1.35f}, .focal = 46, .stop = 1.8f, .focus = headlight},
    {.at = 1.5f, .eye = {-.49f, 1.00f, 3.24f}, .target = {.62f, 1.10f, 1.35f}, .focal = 46, .stop = 1.8f, .focus = headlight},
    {.at = 4, .eye = {-.40f, 1.05f, 3.22f}, .target = {.76f, 1.22f, 1.30f}, .focal = 46, .stop = 1.8f, .focus = eyes},
}};
constexpr std::array<camera::Key, 2> close{{
    {.at = 0, .eye = {2.05f, 1.68f, 2.06f}, .target = {1.44f, 1.672f, 1.02f}, .focal = 85, .stop = 2, .focus = eyes},
    {.at = 4, .eye = {1.92f, 1.68f, 1.90f}, .target = {1.44f, 1.676f, 1.02f}, .focal = 85, .stop = 2, .focus = eyes},
}};
constexpr std::array<camera::Key, 2> behind{{
    {.at = 0, .eye = {2.55f, 1.78f, .02f}, .target = {1.36f, 1.60f, .90f}, .focal = 70, .stop = 2},
    {.at = 3.5f, .eye = {2.42f, 1.76f, -.12f}, .target = {1.34f, 1.60f, .88f}, .focal = 70, .stop = 2},
}};
constexpr std::array<camera::Key, 2> wheel{{ // Past the legs of the driver, close to the lens.
    {.at = 0, .eye = {2.75f, .52f, 1.45f}, .target = {.55f, .55f, 1.15f}, .focal = 50, .stop = 1.8f, .focus = rim},
    {.at = 3, .eye = {2.45f, .50f, 2.75f}, .target = {.45f, .56f, 1.20f}, .focal = 50, .stop = 1.8f, .focus = rim},
}};
constexpr std::array<camera::Key, 2> leave{{
    {.at = 0, .eye = {3.3f, .55f, 4.3f}, .target = {.35f, .95f, .35f}, .roll = .02f, .focal = 32, .stop = 4, .focus = eyes},
    {.at = 3.5f, .eye = {5.0f, 1.75f, 5.6f}, .target = {.25f, .85f, .2f}, .focal = 32, .stop = 4, .focus = eyes, .rest = true},
}};
constexpr std::array<camera::Shot, 5> shots{{{pull}, {close}, {behind}, {wheel}, {leave}}}; // 18 seconds.

// The Stage policy, except that the ground casts no shadow.
struct Sight : stage::Policy {
  explicit Sight(const stage::Policy &base) : stage::Policy(base) {}
  void configure(unsigned id, const render::Material &m, render::DrawStyle &style) const {
    stage::Policy::configure(id, m, style);
    if (m.name == "salt" || m.name == "hills" || m.name == "range")
      style.castsShadow = false;
  }
};

class Flats final : public worlds::World {
  stage::Stage stage;
  materials::Panorama evening;
  materials::SkyPicture picture;
  materials::Environment light;
  stage::Model driver, car, set;
  stage::Object person, vehicle, stand;
  std::vector<animation::Transform> rest, pose;
  std::array<int, 7> joints{}; // chest, neck, head, eyes and lids, by name.
  gpu::TemporalState active;
  std::string skinBy = "none";
  Tier tier = Tier::high, made = Tier::high;
  mutable camera::Film film{shots};
  gpu::FocusTechnique blurred{};

  render::Material &find(stage::Model model, std::string_view name) {
    if (auto *m = stage.material(model, name))
      return *m;
    throw std::runtime_error("Salt Flats has no material called " + std::string(name) + ". Build its content again");
  }

  // What the models leave open. A game sets the same fields. See docs/skin.md, eyes.md, hair.md and surfaces.md.
  void dress() {
    auto &face = find(driver, "face");
    face.coat = .22f; // Oil on the skin.
    face.lobes = {.coatRoughness = .34f, .coatNormalMap = face.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    (void)stage.bakeThickness(driver, "face"); // For the ears.
    auto &limb = find(driver, "limb");
    limb.coat = .15f;
    limb.lobes = {.coatRoughness = .35f, .coatNormalMap = limb.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    auto &eye = find(driver, "eye");
    eye.roughness = 1;
    eye.lobes = {.ior = 1.336f, .iris = .236f, .pupil = .32f};
    (void)stage.fitCornea(driver, "eye");
    auto &hair = find(driver, "hair");
    hair.roughness = 1;
    hair.lobes = {.ior = 1.55f, .hair = .003f, .hairAcross = .3f};
    for (const char *name : {"lash", "brow"})
      find(driver, name).reflection = .2f;
    find(driver, "cloth").lobes = {.sheenColour = vec3(.10f, .10f, .11f), .sheenRoughness = .5f};

    auto &paint = find(car, "Paint 1");
    paint.base = {.45f, .009f, .008f, 1};
    paint.metallic = .7f, paint.roughness = .45f, paint.coat = 1;
    paint.lobes.coatRoughness = .02f;
    auto &trim = find(car, "Paint 2");
    trim.metallic = .5f, trim.roughness = .4f, trim.coat = 1;
    trim.lobes.coatRoughness = .06f;
    auto &glass = find(car, "Glass");
    glass.base = {.80f, .86f, .84f, 1};
    glass.roughness = .03f;
    find(car, "Rim2").roughness = .16f;

    auto &steel = find(set, "steel");
    steel.lobes.anisotropy = .82f;
  }

public:
  explicit Flats(const worlds::Content &content) {
    evening = materials::loadRadianceHdr(content.path("evening.hdr"));
    picture = materials::makeSkyPicture(evening);
    light = content.has("light.env") ? materials::decodeEnvironment(content.read("light.env"), "light.env") : bake();
    set = stage.load(content.read("set.pack"), "set");
    car = stage.load(content.read("car.pack"), "car");
    driver = stage.load(content.read("driver.pack"), "driver");
    dress();
    stand = stage.spawn(set);
    vehicle = stage.spawn(car);
    person = stage.spawn(driver);
    const auto *rig = stage.rig(driver);
    if (!rig)
      throw std::runtime_error("The driver has no joints. Build the content of Salt Flats again");
    for (const auto &bone : rig->bones)
      rest.push_back(bone.rest);
    constexpr std::array<std::string_view, 7> names{"chest", "neck", "head", "eye.L", "eye.R", "lid.L", "lid.R"};
    for (std::size_t i = 0; i < names.size(); ++i) {
      const auto found = std::ranges::find(rig->bones, names[i], &animation::Bone::name);
      if (found == rig->bones.end())
        throw std::runtime_error("The driver has no joint called " + std::string(names[i]));
      joints[i] = int(found - rig->bones.begin());
    }
  }

  // The sun is a light of its own, so the baked light holds the sky without it. From the car one looks down
  // on the turntable, not on salt. Its dark floor and bright rims are what the paint and the glass reflect.
  [[nodiscard]] materials::Environment bake() const {
    constexpr float eye = .55f, edge = 3.24f, rim = 2.73f, inner = 1.008f, outer = 1.132f; // Metres, as in author/set.py.
    auto sky = evening.pixels;
    const auto width = evening.width, height = evening.height;
    const auto picture = sky;
    for (std::uint32_t y = 0; y < height; ++y) {
      const float up = std::cos((float(y) + .5f) / float(height) * std::numbers::pi_v<float>);
      const float away = up < 0 ? eye * std::sqrt(1 - up * up) / -up : 1e9f; // Where this look meets the table.
      for (std::uint32_t x = 0; x < width; ++x) {
        auto &p = sky[y * width + x];
        const bool bare = (away > rim && away < edge) || (away > inner && away < outer);
        if (bare) // Bare metal shows the sky above.
          p = .55f * picture[(height - 1 - y) * width + x];
        else if (away < edge)
          p *= std::lerp(.05f, .11f, glm::smoothstep(.8f, 3.f, away)); // Darker in the shade of the car.
        p = glm::min(p, vec3(4, 3, 2.4f));
      }
    }
    return materials::bakeEnvironment(width, height, sky, 128, 256);
  }
  void author(const std::filesystem::path &output) override {
    const auto bytes = materials::encodeEnvironment(bake());
    std::ofstream(output / "light.env", std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
  }

  render::Scene &scene() override { return stage.scene(); }

  gpu::Quality quality(Tier t) override {
    made = t;
    gpu::Quality q{.photometric = true};
    q.environment = &light;
    q.sky = &picture;
    q.outputPass = q.bloomPyramid = q.focusBlur = q.ambientOcclusion = q.lobes = true;
    q.scatterBlur = t != Tier::low; // Without it the shadow on skin still has a soft edge.
    q.temporalScale = t == Tier::high ? gpu::TemporalScale::native : gpu::TemporalScale::percent67;
    q.sunCascades = t == Tier::high ? 4 : 3;
    q.pageSize = 1024;
    q.sunDistance = 13; // The table and the shadows on it. Nearer means finer.
    return q;
  }
  bool select(gpu::Pipeline &, Tier t) override {
    tier = t;
    return t == made;
  }

  // Breath, a slow look towards the sun and back, small jumps of the eyes and four blinks.
  void act(float t) {
    pose = rest;
    const auto bend = [&](int joint, vec3 axis, float degrees) {
      auto &r = pose[std::size_t(joints[std::size_t(joint)])].rotation;
      r = glm::normalize(r * glm::angleAxis(glm::radians(degrees), axis));
    };
    const vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
    const float w = turn * t / float(worlds::loop);
    const float look = 13 * std::sin(w + .5f) + 4 * std::sin(2 * w + 1.3f), nod = 2.2f * std::sin(w - .8f) + 1.1f * std::sin(3 * w);
    bend(0, x, .55f * std::sin(5 * w));
    bend(1, y, .35f * look), bend(1, x, .4f * nod);
    bend(2, y, .65f * look), bend(2, x, .6f * nod), bend(2, z, 1.6f * std::sin(w + 2));
    // The eyes stay ahead of the head and jump between a few places.
    constexpr std::array<glm::vec2, 9> places{{{0, 0}, {5, 1}, {2, -2}, {-6, 0}, {-2, 1}, {4, -1}, {8, 0}, {1, 1}, {-3, -1}}};
    const float step = t / float(worlds::loop) * float(places.size());
    const auto now = std::size_t(step) % places.size();
    const auto gaze = glm::mix(places[(now + places.size() - 1) % places.size()], places[now], glm::smoothstep(0.f, 1.f, (step - std::floor(step)) * 2.f / .05f));
    float shut = 0;
    for (const float at : {2.3f, 6.7f, 11.1f, 15.4f}) {
      const float d = t - at;
      shut = std::max(shut, d < 0 ? glm::smoothstep(-.09f, 0.f, d) : 1 - glm::smoothstep(.03f, .19f, d));
    }
    for (int side = 0; side < 2; ++side) {
      bend(3 + side, y, gaze.x + 9), bend(3 + side, x, gaze.y);
      bend(5 + side, x, 34 * shut + .5f * gaze.y);
    }
  }

  void draw(gpu::Pipeline &pipeline, const View &view) override {
    const float t = float(view.time);
    const mat4 round = tableAt(view.time);
    const auto motion = view.cut ? stage::Motion::teleport : stage::Motion::continuous;
    stage.move(vehicle, glm::translate(round, carAt), motion);
    stage.move(person, glm::rotate(glm::translate(round, driverAt), glm::radians(22.f), vec3(0, 1, 0)), motion);
    act(t);
    if (auto *player = stage.player(person); !player || !player->drive(pose))
      throw std::runtime_error("The driver refused a pose");
    stage.update(view.seconds);
    (void)stage.sync(pipeline);

    gpu::Lighting sun;
    sun.direction = {std::cos(rise), std::sin(rise), 0};
    sun.radiance = sunlight;
    sun.ambient = vec3(0);
    sun.exposure = 1;
    gpu::Effects fx;
    fx.indirect = 0;
    fx.samples = 1;
    fx.continuousLighting = true;
    fx.filterNormals = true;
    fx.guardHistory = true;
    fx.finish.filmic = true;
    fx.finish.contrast = 1.08f;
    fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
    fx.finish.bloom = .08f;
    fx.ambientOcclusion = {.enabled = true, .radius = .5f, .strength = .9f,
                           .quality = tier == Tier::high ? gpu::OcclusionQuality::high : gpu::OcclusionQuality::medium};
    fx.scatterBlur = tier != Tier::low;
    fx.finish.blur(view.blur);
    pipeline.draw({.camera = view.camera, .width = view.width, .height = view.height, .time = t,
                   .sampling = render::Sampling::temporal, .cut = view.cut},
                  sun, fx, Sight(stage.policy()));
    active = pipeline.temporalState();
    blurred = pipeline.focusBlur();
    skinBy = std::array{"none", "edge", "blur"}[std::size_t(pipeline.scatterMode())];
  }

  std::string state() const override {
    constexpr std::array names{"single", "stock", "shared", "supersampled"};
    return std::string(",\"smoothing\":\"") + names[std::size_t(active.technique)] + "\",\"skin\":\"" + skinBy + "\",\"focus\":\"" +
           std::array{"none", "compact", "layered"}[std::size_t(blurred)] + "\"";
  }

  Pose camera(double t, float aspect) const override { return onTable(route(t, aspect), t); }
  // film cuts between the shots above. face, eye, hair, paint and wide stay in one place on the table. The film and the checks use them.
  Pose shot(double t, float aspect, std::string_view name) const override {
    if (name.empty())
      return camera(t, aspect);
    if (name == "film") return worlds::filmed(film, t, tableAt(t));
    if (name == "face") return onTable({{2.02f, 1.62f, 1.92f}, {1.42f, 1.66f, .97f}, 20, 1}, t);
    if (name == "eye") return onTable({{1.70f, 1.70f, 1.46f}, {1.45f, 1.695f, 1.05f}, 14, .5f}, t);
    if (name == "hair") return onTable({{2.35f, 1.75f, .30f}, {1.42f, 1.62f, .88f}, 24, 1}, t);
    if (name == "paint") return onTable({{.75f, 1.05f, 3.1f}, {-.3f, .68f, 1.2f}, 34, 1}, t);
    if (name == "wide") return onTable({{4.6f, 1.25f, 4.2f}, {.2f, .86f, .1f}, 34, 2}, t);
    throw std::invalid_argument("Salt Flats has the cameras film, face, eye, hair, paint and wide. Received " + std::string(name));
  }
};

inline std::unique_ptr<worlds::World> make(const worlds::Content &content) { return std::make_unique<Flats>(content); }
} // namespace flats
