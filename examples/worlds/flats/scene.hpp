// SPDX-License-Identifier: MIT
// Salt Flats. A driver and a car on a turntable at sunset. The table turns once in 18 seconds and the
// camera turns with it, so the sun and the sky go once round a face, hair, eyes, cloth, steel and paint.
// Everything draws with stock materials. The settings are in dress() and quality().
#pragma once
#include "../world.hpp"
#include "light.hpp"

#include <raysynapse/materials/environment.hpp>
#include <raysynapse/materials/sky.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace flats {
using namespace raysynapse;
using glm::vec3, glm::mat4;
using worlds::Pose, worlds::Tier, worlds::View;
constexpr float turn = 2 * std::numbers::pi_v<float>;

// The sun stands at +X in the picture of the sky. author/sky.py lights the salt with the same numbers.
constexpr vec3 sunlight{8.8f, 4.95f, 2.35f};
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

// The film: six shots with real lenses, on the table like the route. The table turns below the evening, so the
// shots against the light work out where the sun stands and keep it in the picture.
constexpr vec3 eyes{1.462f, 1.651f, 1.06f}, head{1.42f, 1.66f, .96f}, headlight{.12f, .80f, 1.93f};
constexpr float ignition = 10.7f; // The second when the lamps come on.

// From the table towards the sun, or towards a place `aside` radians after it.
inline vec3 sunFrom(float t, float aside = 0) {
  const float angle = turn * t / float(worlds::loop) + aside;
  return {std::cos(rise) * std::cos(angle), std::sin(rise), std::cos(rise) * std::sin(angle)};
}

struct Script {
  std::vector<camera::Key> wake, race, swell, ignite, pull, leave;
  std::vector<camera::Shot> shots;

  // Keys between two seconds of the film, close enough together to follow the sun.
  template <class Make> static std::vector<camera::Key> follow(float from, float to, Make &&make) {
    constexpr int steps = 8;
    std::vector<camera::Key> keys;
    for (int i = 0; i <= steps; ++i) {
      const float u = float(i) / steps;
      camera::Key key = make(from + (to - from) * u, u);
      key.at = (to - from) * u;
      keys.push_back(key);
    }
    return keys;
  }

  Script() {
    // 0 s. The eyes open while the sun comes round to the face.
    wake = {{.at = 0, .eye = {1.735f, 1.660f, 1.52f}, .target = {1.462f, 1.655f, 1.05f}, .focal = 110, .stop = 4, .focus = eyes},
            {.at = 2.8f, .eye = {1.675f, 1.657f, 1.48f}, .target = {1.462f, 1.654f, 1.05f}, .focal = 125, .stop = 4, .focus = eyes}};
    // 2.8 s. Low and fast along the car, until the sun comes out from behind its nose.
    race = {{.at = 0, .eye = {-2.35f, .30f, -4.6f}, .target = {-1.35f, .72f, 0}, .roll = -.05f, .focal = 24, .stop = 4},
            {.at = 1.4f, .eye = {-2.12f, .36f, -1.7f}, .target = {-1.75f, .74f, 2.4f}, .focal = 24, .stop = 4},
            {.at = 3, .eye = {-2.02f, .62f, 1.5f}, .target = {-2.75f, 1.18f, 5.4f}, .roll = .05f, .focal = 24, .stop = 4}};
    // 5.8 s. Back and closer at once. The head keeps its size while the sun behind it grows.
    swell = follow(5.8f, 9.4f, [](float t, float u) {
      const float go = glm::smoothstep(0.f, 1.f, u), away = glm::mix(.85f, 4.8f, go), aside = glm::radians(glm::mix(10.f, 1.9f, go));
      const vec3 look = sunFrom(t, aside), left = glm::normalize(vec3(look.z, 0, -look.x));
      return camera::Key{.eye = head - look * away, .target = head + left * .09f, .focal = 27.f * away, .stop = 2.8f, .focus = head};
    });
    // 9.4 s. Close to a dark lamp. It comes on, and the camera flies back until both beams lie on the water.
    ignite = {{.at = 0, .eye = {.60f, .93f, 3.22f}, .target = {.075f, .785f, 1.93f}, .focal = 70, .stop = 2.8f, .focus = headlight},
              {.at = 1.62f, .eye = {.44f, .90f, 3.02f}, .target = {.085f, .79f, 1.93f}, .focal = 70, .stop = 2.8f, .focus = headlight},
              {.at = 2.35f, .eye = {-.12f, .52f, 5.9f}, .target = {-.42f, .74f, 1.6f}, .focal = 38, .stop = 2.8f, .focus = headlight},
              {.at = 2.9f, .eye = {-.30f, .46f, 6.7f}, .target = {-.48f, .76f, 1.6f}, .focal = 36, .stop = 2.8f, .focus = headlight}};
    // 12.3 s. From the headlight to the driver behind it.
    pull = {{.at = 0, .eye = {-.44f, .84f, 3.36f}, .target = {.60f, 1.02f, 1.35f}, .focal = 46, .stop = 1.8f, .focus = headlight},
            {.at = .7f, .eye = {-.42f, .86f, 3.34f}, .target = {.64f, 1.06f, 1.35f}, .focal = 46, .stop = 1.8f, .focus = headlight},
            {.at = 2.2f, .eye = {-.34f, .94f, 3.28f}, .target = {.78f, 1.20f, 1.30f}, .focal = 46, .stop = 1.8f, .focus = eyes}};
    // 14.5 s. Away over the brine and up, with the sun ahead.
    leave = follow(14.5f, 18, [](float t, float u) {
      const float go = 1 - (1 - u) * (1 - u) * (1 - .35f * u);
      vec3 eye = vec3(.15f, 0, .5f) - sunFrom(t, glm::radians(glm::mix(-6.f, 9.f, u))) * glm::mix(4.6f, 16.f, go);
      eye.y = glm::mix(.32f, 4.4f, go * go);
      return camera::Key{.eye = eye, .target = {.15f, glm::mix(.95f, 2.6f, go), .4f}, .focal = 24, .stop = 5.6f};
    });
    leave.back().rest = true;
    shots = {{.keys = wake, .handheld = .25f}, {.keys = race, .handheld = .5f}, {.keys = swell}, {.keys = ignite, .handheld = .15f}, {pull}, {leave}}; // 18 seconds.
  }
};

// The Stage policy, without what never casts a shadow and what never mirrors.
struct Sight : stage::Policy {
  explicit Sight(const stage::Policy &base) : stage::Policy(base) {}
  void configure(unsigned id, const render::Material &m, render::DrawStyle &style) const {
    stage::Policy::configure(id, m, style);
    if (m.name == "brine" || m.name == "range")
      style.castsShadow = false;
    if (m.name != "brine") // The paint, the glass and the table mirror the baked sky.
      style.reflects = false;
  }
};

// The brine stands at a height of zero, all the way to the mountains.
constexpr gpu::ReflectionPlane brine[]{{.center = {0, 0, 0}, .halfExtent = {860, 860}, .maxRoughness = .2f}};

class Flats final : public worlds::World {
  stage::Stage stage;
  materials::Panorama evening;
  materials::SkyPicture picture;
  materials::Environment light;
  stage::Model driver, car, trim, set;
  stage::Object person, vehicle, details, stand;
  std::vector<animation::Transform> rest, pose;
  std::array<int, 15> joints{}; // By name, in the order of act().
  gpu::TemporalState active;
  std::string skinBy = "none";
  Tier tier = Tier::high, made = Tier::high;
  Script script;
  mutable camera::Film film{script.shots};
  std::array<vec3, 3> glow{}; // Of the lamps, the strips and the tail lamps.
  stage::Model flare;
  std::array<stage::Object, 2> flares{}; // What the lens makes of the headlights in the film. Cards that face the camera.
  vec3 glare{};
  gpu::FocusTechnique blurred{};

  render::Material &find(stage::Model model, std::string_view name) {
    if (auto *m = stage.material(model, name))
      return *m;
    throw std::runtime_error("Salt Flats has no material called " + std::string(name) + ". Build its content again");
  }

  static constexpr std::array<const char *, 3> lamps{"lamp", "strip", "tail"};
  // How bright the lamps are. In the film they start dark, flicker and jump on: first the strips, then the cells.
  static float lit(const View &view, bool strip) {
    if (!view.film)
      return 1;
    const float t = float(view.time) - ignition - (strip ? 0.f : .28f);
    if (t < 0)
      return 0;
    if (t < .20f)
      return t < .05f || t > .13f ? .55f : .06f;
    return 1 + 2.6f * std::exp(-(t - .20f) * 4.f);
  }
  // In the film the camera stops down for the dark lamp and opens again on the driver's face.
  static float exposed(const View &view) {
    const float t = float(view.time);
    return !view.film || t < 9.4f ? 1.f : glm::mix(.36f, 1.f, glm::smoothstep(12.7f, 14.2f, t));
  }

  // Material settings that the models do not contain. A game sets the same fields. See docs/skin.md, eyes.md, hair.md
  // and surfaces.md.
  void dress() {
    auto &face = find(driver, "face");
    face.coat = .22f; // Oil on the skin.
    face.lobes = {.coatRoughness = .34f, .coatNormalMap = face.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    (void)stage.bakeThickness(driver, "face"); // For the ears.
    auto &lids = find(driver, "lids"); // The skin round the eyes, with their wet edges.
    lids.coat = .05f;
    lids.lobes = {.coatRoughness = .30f, .coatNormalMap = lids.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    auto &limb = find(driver, "limb");
    limb.coat = .15f;
    limb.lobes = {.coatRoughness = .35f, .coatNormalMap = limb.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
    auto &eye = find(driver, "eye");
    eye.roughness = .09f; // Wet.
    eye.lobes = {.ior = 1.336f, .iris = .30f, .pupilPainted = .30f, .pupil = .34f, .limbus = .13f};
    (void)stage.fitCornea(driver, "eye");
    auto &hair = find(driver, "hair");
    hair.roughness = 1;
    hair.lobes = {.ior = 1.55f, .hair = .003f, .hairAcross = .3f};
    for (const char *name : {"lash", "brow"})
      find(driver, name).reflection = .2f;
    find(driver, "shade").reflection = 0;
    find(driver, "cloth").lobes = {.sheenColour = vec3(.10f, .10f, .11f), .sheenRoughness = .5f};

    auto &paint = find(car, "Paint 1");
    paint.base = {.36f, .005f, .006f, 1};
    paint.metallic = .82f, paint.roughness = .30f, paint.normalScale = .28f, paint.coat = 1;
    paint.lobes.coatRoughness = .015f;
    auto &trim = find(car, "Paint 2");
    trim.metallic = .5f, trim.roughness = .4f, trim.coat = 1;
    trim.lobes.coatRoughness = .06f;
    auto &glass = find(car, "Glass");
    glass.base = {.80f, .86f, .84f, 1};
    glass.roughness = .03f;
    find(car, "Rim2").roughness = .16f;

    for (const char *name : {"Headlight", "Brakelight"}) { // Dark glass. The lamps in trim.glb shine behind it.
      auto &lens = find(car, name);
      lens.base = {.010f, .011f, .013f, 1}, lens.emissive = vec3(0), lens.roughness = .05f;
    }

    find(set, "steel").lobes.anisotropy = .82f;
    find(set, "brine").lobes.ior = 1.36f;
  }

public:
  explicit Flats(const worlds::Content &content) {
    evening = materials::loadRadianceHdr(content.path("evening.hdr"));
    picture = materials::makeSkyPicture(evening);
    light = content.has("light.env") ? materials::decodeEnvironment(content.read("light.env"), "light.env") : bakeLight(evening);
    set = stage.load(content.read("set.pack"), "set");
    car = stage.load(content.read("car.pack"), "car");
    trim = stage.load(content.read("trim.pack"), "trim");
    flare = stage.load(content.read("flare.pack"), "flare");
    driver = stage.load(content.read("driver.pack"), "driver");
    dress();
    for (std::size_t i = 0; i < glow.size(); ++i)
      glow[i] = find(trim, lamps[i]).emissive;
    glare = find(flare, "flare").emissive;
    find(flare, "flare").reflection = 0;
    stand = stage.spawn(set);
    vehicle = stage.spawn(car);
    details = stage.spawn(trim);
    for (auto &card : flares)
      card = stage.spawn(flare);
    person = stage.spawn(driver);
    // Everything takes the sun, on layer 1. Layer 2 takes the headlights and 4 the board for the driver.
    stage.layers(stand, 1 | 2), stage.layers(person, 1 | 2 | 4);
    const auto *rig = stage.rig(driver);
    if (!rig)
      throw std::runtime_error("The driver has no joints. Build the content of Salt Flats again");
    for (const auto &bone : rig->bones)
      rest.push_back(bone.rest);
    constexpr std::array<std::string_view, 15> names{"chest", "neck", "head", "eye.L", "eye.R", "lid.L", "lid.R", "lash.L", "lash.R", "under.L", "under.R", "brow.L", "brow.R", "fold.L", "fold.R"};
    for (std::size_t i = 0; i < names.size(); ++i) {
      const auto found = std::ranges::find(rig->bones, names[i], &animation::Bone::name);
      if (found == rig->bones.end())
        throw std::runtime_error("The driver has no joint called " + std::string(names[i]));
      joints[i] = int(found - rig->bones.begin());
    }
  }

  void author(const std::filesystem::path &output) override {
    auto baked = bakeLight(evening);
    for (auto &half : baked.rgba16f) // Steps of 0.4 %. Finer ones are noise that no screen shows, and half of the download.
      half = std::uint16_t((half + 2) & ~3);
    const auto bytes = materials::encodeEnvironment(baked);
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
    q.sunDistance = 16; // The table and the shadows on it. Nearer means finer.
    q.screenReflections = true;
    if (t != Tier::low)
      q.reflectionPlanes = brine;
    q.fogTile = t == Tier::high ? 8 : 16;
    return q;
  }
  bool select(gpu::Pipeline &, Tier t) override {
    tier = t;
    return t == made;
  }

  // Breath, a slow look towards the sun and back, small jumps of the eyes and four blinks.
  // How far the lids are shut while the driver wakes: a tremble, half open, a heavy sink back, then open.
  static float waking(float t) {
    constexpr std::array<glm::vec2, 8> keys{{{0, 1}, {.55f, 1}, {.68f, .87f}, {.80f, .97f}, {1.15f, .50f}, {1.43f, .80f}, {1.95f, .13f}, {2.9f, .02f}}};
    const auto next = std::ranges::find_if(keys, [&](glm::vec2 key) { return key.x > t; });
    if (next == keys.begin() || next == keys.end())
      return next == keys.end() ? 0.f : 1.f;
    const auto last = next - 1;
    const float u = (t - last->x) / (next->x - last->x), eased = glm::smoothstep(0.f, 1.f, next->y < last->y ? std::pow(u, .8f) : u);
    const float shut = glm::mix(last->y, next->y, eased);
    return shut + .05f * shut * (1 - shut) * std::sin(47 * t) * std::sin(11 * t); // A small tremble.
  }

  void act(float t, bool filmed) {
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
      if (filmed && at < 3)
        continue; // Still waking.
      const float d = t - at;
      shut = std::max(shut, d < 0 ? glm::smoothstep(-.09f, 0.f, d) : 1 - glm::smoothstep(.03f, .19f, d));
    }
    // The film begins with the eyes closed. They come up with the lids and narrow in the low sun.
    const float wake = filmed ? 1 - glm::smoothstep(.95f, 1.95f, t) : 0;
    const float squint = filmed ? glm::smoothstep(1.4f, 1.95f, t) * (1 - glm::smoothstep(2.3f, 4.f, t)) : 0;
    const float effort = filmed ? glm::smoothstep(.6f, 1.75f, t) * (1 - glm::smoothstep(1.9f, 2.7f, t)) : 0;
    bend(2, x, 2.2f * wake);
    for (int side = 0; side < 2; ++side) {
      const float lid = filmed ? std::max(shut, waking(t - .04f * float(side))) : shut;
      const float down = gaze.y + 6 * wake * (1 - lid) - 4 * lid; // An eye rolls up a little under its lid.
      const float closed = 38 * lid + .5f * down * (1 - lid); // The full turn of author/eyes.mjs.
      bend(3 + side, y, gaze.x + 9), bend(3 + side, x, down);
      bend(5 + side, x, closed), bend(13 + side, x, .5f * closed), bend(7 + side, x, closed + 14 * lid);
      bend(9 + side, x, -2.5f * lid - 2.2f * squint);
      bend(11 + side, x, .8f * lid + 1.2f * squint - 2.6f * effort);
    }
  }

  void draw(gpu::Pipeline &pipeline, const View &view) override {
    const float t = float(view.time);
    const mat4 round = tableAt(view.time);
    const auto motion = view.cut ? stage::Motion::teleport : stage::Motion::continuous;
    stage.move(vehicle, glm::translate(round, carAt), motion);
    stage.move(details, glm::translate(round, carAt), motion);
    stage.move(person, glm::rotate(glm::translate(round, driverAt), glm::radians(22.f), vec3(0, 1, 0)), motion);
    act(t, view.film);
    const float cells = lit(view, false), strips = lit(view, true);
    for (std::size_t i = 0; i < glow.size(); ++i)
      find(trim, lamps[i]).emissive = glow[i] * (i == 0 ? cells : strips);
    float seen = 0;
    for (int side = 0; side < 2; ++side) {
      const vec3 lamp(round * glm::vec4(carAt + vec3(side ? .69f : -.69f, .655f, 2.17f), 1)), ahead(round * glm::vec4(0, 0, 1, 0));
      const vec3 way = view.camera.eye - lamp, back = glm::normalize(way), right = glm::normalize(glm::cross(view.camera.up, back));
      const float far = glm::length(way), near = std::min(.5f * far, 1.3f), size = .66f * std::pow(far, .8f) * (far - near) / far; // Before all of the car.
      seen = std::max(seen, glm::smoothstep(.25f, .95f, glm::dot(back, ahead)));
      stage.move(flares[std::size_t(side)], mat4(glm::vec4(right * size, 0), glm::vec4(glm::cross(back, right) * size, 0), glm::vec4(back * size, 0), glm::vec4(lamp + back * near, 1)), stage::Motion::teleport);
      (void)stage.show(flares[std::size_t(side)], view.film && cells > 0);
    }
    find(flare, "flare").emissive = glare * seen * std::min(cells, 2.4f);
    // In the film the pupils close as the sun reaches them.
    find(driver, "eye").lobes.pupil = view.film ? glm::mix(.56f, .31f, glm::smoothstep(1.35f, 2.45f, t)) : .34f;
    if (auto *player = stage.player(person); !player || !player->drive(pose))
      throw std::runtime_error("The driver refused a pose");
    stage.update(view.seconds);
    (void)stage.sync(pipeline);

    // The beams of the headlights, dipped a little.
    std::array<render::lights::Light, 3> beams{};
    for (int side = 0; side < 2; ++side) {
      auto &beam = beams[std::size_t(side)];
      beam.position = vec3(round * glm::vec4(carAt + vec3(side ? .66f : -.66f, .64f, 2.30f), 1));
      beam.direction = glm::normalize(vec3(round * glm::vec4(side ? .10f : -.10f, -.13f, 1, 0)));
      beam.range = 26, beam.intensity = vec3(26, 28, 32) * cells * (view.film ? 14.f : 1.f), beam.radius = .05f, beam.layers = 2; // Not the car's own paint.
      beam.inner = glm::radians(9.f), beam.outer = glm::radians(27.f);
    }
    // A white reflector board beside the camera. It lights only the driver.
    auto &board = beams[2];
    board.position = vec3(round * glm::vec4(3.4f, 1.5f, 2.3f, 1));
    board.range = 6, board.intensity = vec3(2.9f, 2.5f, 2.25f), board.radius = .3f, board.layers = 4;
    pipeline.setLights(beams);

    gpu::Lighting sun;
    sun.direction = {std::cos(rise), std::sin(rise), 0};
    sun.radiance = sunlight;
    sun.ambient = vec3(0);
    sun.exposure = exposed(view);
    gpu::Effects fx;
    fx.indirect = 0;
    fx.samples = 1;
    fx.continuousLighting = true;
    fx.filterNormals = true;
    fx.guardHistory = true;
    fx.finish.filmic = true;
    fx.finish.contrast = 1.16f;
    fx.finish.saturation = 1.05f;
    fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
    fx.finish.bloom = .06f + (view.film ? .05f * cells : 0.f);
    fx.reflections = 1;
    fx.screenReflections = {.maxRoughness = .21f, .maxDistance = 12, .maxThickness = .25f, // The brine. The table is too rough to show it.
                            .quality = tier == Tier::high ? gpu::ReflectionQuality::high : gpu::ReflectionQuality::medium};
    // Evening haze. It lies low, so the mountains stand in it and the sky stays clear.
    fx.fog.albedo = {.97f, .95f, .95f};
    fx.fog.anisotropy = .6f;
    fx.fog.layerExtinction = .0016f, fx.fog.layerFalloff = 11;
    fx.fog.distance = 900;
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
