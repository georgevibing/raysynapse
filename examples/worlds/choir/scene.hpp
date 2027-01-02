// SPDX-License-Identifier: MIT
// The Drowned Choir. A flooded cathedral where a gilded planetarium rises out of the water.
#pragma once
#include "layout.hpp"
#include "light.hpp"
#include "pieces.hpp"
#include "timeline.hpp"
#include "world.hpp"

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/materials/environment.hpp>

namespace choir {
using worlds::Pose, worlds::Tier, worlds::View;

enum Shader : int { solidShader, lightShader };
inline const std::vector<std::string> shaders{"choir_solid", "choir_light"};

constexpr float pool = 100; // What light.slang takes for the water. The time is added to it.

// Per-draw policy of the renderer.
struct Sight : render::ScenePolicy {
  struct Look {
    mat4 world{1};
    vec4 parameters{0};
    bool visible = true, shadow = false;
    float ease = 0; // How much coarser the shape may be from 18 m on: 0 walls and the planetarium, 1 pillars, 2 leaves.
    render::BakedLight light{};
  };
  std::vector<Look> looks;
  const render::Scene *scene = nullptr;
  const std::vector<std::vector<Pieces::Simpler>> *simpler = nullptr;
  std::size_t still = 0; // Draws before this one never move.
  float detail = .6f; // Pixels that a simpler shape may be off.
  vec3 eye{0};
  float metre = 1000; // Pixels that a metre covers one metre away.
  mutable std::vector<std::uint8_t> drawn;
  mutable render::ErrorScale scale;

  void begin(const render::FrameView &frame, const render::Frustum &) const {
    scale = render::ErrorScale(frame.viewProjection, vec2(frame.screen));
  }
  const mat4 &world(const render::Scene &, unsigned id) const { return looks[id].world; }
  void configure(unsigned id, const render::Material &, render::DrawStyle &style) const {
    const auto &look = looks[id];
    style.visible = look.visible;
    style.parameters = look.parameters;
    style.castsShadow = look.shadow;
    style.baked = look.light;
    if (const auto &levels = (*simpler)[id]; !levels.empty()) {
      const auto &draw = scene->draws[id];
      double unit, most = detail;
      if (look.ease > 0) {
        const vec3 near = glm::clamp(id < still ? eye : vec3(glm::inverse(look.world) * vec4(eye, 1)), vec3(draw.minimum), vec3(draw.maximum));
        const float away = glm::distance(vec3(look.world * vec4(near, 1)), eye);
        unit = metre / std::max(away, .1f), most *= 1 + look.ease * glm::clamp((away - 8) / 10, 0.f, 1.f);
      } else // Walls keep the light of their corners, so they change late.
        unit = scale.pixels(look.world, .5f * (draw.minimum + draw.maximum), .5f * glm::length(draw.maximum - draw.minimum));
      std::size_t best = 0;
      while (best < levels.size() && levels[best].error * unit <= most)
        ++best;
      std::size_t level = std::min<std::size_t>(drawn[id], best);
      while (level < best && levels[level].error * unit <= .9 * most)
        ++level;
      drawn[id] = std::uint8_t(level);
      if (level)
        style.firstIndex = levels[level - 1].firstIndex, style.indexCount = levels[level - 1].indexCount;
    }
  }
};

class Choir final : public worlds::World {
  const worlds::Content content;
  std::vector<float> kind; // Material kind, passed to the shaders in parameters.w.
  Pieces pieces;
  RoomLight room;
  materials::Environment surround;
  materials::Probes probes;
  Sight sight;
  std::size_t fixedDraws = 0, hull = 0;
  std::uint32_t baked = 0; // Vertices with light of their own.
  gpu::FrameStats::Totals seen{}; // What the camera drew in the last frame.
  bool lit = false;
  Tier tier = Tier::high;

  struct Copy {
    std::uint32_t first = 0, size = 0;
  };
  static constexpr unsigned links = 9, flames = lanterns + 22, ringStreams = 26, streams = ringStreams + 22, birds = 7;
  Copy lamp, chain, base, ring[3], cradle, planet, shutter, flame, stream, bird, dust;
  struct Wheel {
    Copy copy;
    vec3 at;
    float turns, start;
    bool upright;
  };
  std::vector<Wheel> wheels;

  static unsigned cascades(Tier t) { return t == Tier::high ? 3 : t == Tier::medium ? 2 : 1; }
  static render::Scene open(const worlds::Content &c) { return assets::loadScene(c.read("pieces.pack"), {.sourceName = "pieces.pack"}); }
  Copy add(std::string_view piece, std::uint32_t count = 1) { return {pieces.copies(piece, count), pieces.size(piece)}; }
  void put(const Copy &c, const mat4 &world, unsigned which = 0, bool visible = true) {
    for (std::uint32_t i = 0; i < c.size; ++i) {
      auto &look = sight.looks[c.first + which * c.size + i];
      look.world = world, look.visible = visible;
    }
  }

public:
  explicit Choir(const worlds::Content &c) : content(c), pieces(open(c)) {
    dress();
    std::vector<bool> walls, casts;
    for (const auto &group : layout()) {
      pieces.join(group);
      const auto first = group.front().piece;
      walls.resize(pieces.scene.draws.size(), first == "vault" || first == "broken" || first == "bay" || first == "side" || first == "west" || first == "floor");
      casts.resize(pieces.scene.draws.size(), first == "broken");
    }
    fixedDraws = pieces.scene.draws.size();
    baked = pieces.fixedVertices;
    // The pool is drawn after everything below the surface and blends over it.
    const Place sheet{"water"};
    pieces.join(std::span(&sheet, 1));
    // A dark box around everything keeps the sun out. It has one hole.
    hull = pieces.scene.draws.size();
    const Place around{"hull"};
    const auto corners = pieces.scene.vertices.size();
    pieces.join(std::span(&around, 1));
    const auto hullEnd = pieces.scene.draws.size();
    // Behind the altar the roof of the box is close to the arch of the rose window, and sun would leak through at
    // Low. Raise that edge. The part with the hole stays in place.
    for (auto i = corners; i < pieces.scene.vertices.size(); ++i)
      if (auto &p = pieces.scene.vertices[i].position; p.y > 16 && p.z < -1.9f)
        p.y += 4;
    for (auto i = hull; i < hullEnd; ++i)
      pieces.scene.draws[i].maximum.y += 4;

    lamp = add("lantern", lanterns), chain = add("chain", lanterns * links);
    base = add("base"), ring[0] = add("ring0"), ring[1] = add("ring1"), ring[2] = add("ring2");
    cradle = add("cradle"), planet = add("planet"), shutter = add("shutter");
    struct Set {
      const char *piece;
      vec3 at;
      float turns, start;
      bool upright;
    };
    static constexpr Set sets[]{
        {"wheel0", {-1.15f, 2.42f, .55f}, 2, 0, false},   {"wheel1", {.55f, 2.44f, -1.35f}, -3, .1f, false}, {"wheel1", {1.0f, 2.14f, .95f}, 3, 0, false},
        {"wheel0", {0, 1.98f, 0}, -2, .2f, false},        {"wheel2", {1.55f, 1.98f, -.15f}, 5, .05f, false}, {"wheel1", {-.75f, 2.10f, -1.2f}, 3, 0, false},
        {"wheel2", {-1.75f, 1.76f, -.35f}, -5, 0, false}, {"wheel2", {.15f, 1.76f, 1.75f}, -5, .1f, false},  {"wheel3", {-1.45f, 1.48f, 1.35f}, 7, 0, false},
        {"wheel3", {1.72f, 1.42f, .85f}, -7, .2f, false}, {"wheel2", {1.4f, 1.55f, -1.2f}, 5, .1f, false},   {"wheel1", {-.2f, 1.55f, -1.95f}, -3, 0, false},
        {"wheel0", {-.62f, 1.62f, 2.02f}, 2, 0, true},    {"wheel1", {.95f, 1.52f, 2.02f}, -3, .07f, true},  {"wheel1", {-2.0f, 1.55f, 1.05f}, 3, .1f, true}};
    for (const auto &s : sets)
      wheels.push_back({add(s.piece), s.at, s.turns, s.start, s.upright});
    flame = add("flame", flames), stream = add("stream", streams), bird = add("dove", birds), dust = add("dust"), add("sky");

    auto &scene = pieces.scene;
    sight.scene = &scene, sight.simpler = &pieces.simpler, sight.still = hullEnd;
    sight.looks.resize(scene.draws.size()), sight.drawn.resize(scene.draws.size());
    for (std::size_t i = 0; i < fixedDraws; ++i) {
      const float k = kind[scene.draws[i].material];
      sight.looks[i].ease = k == 4 || k == 6 ? 2.f : walls[i] && (k < 2 || k == 20) ? 0.f : 1.f;
    }
    for (std::size_t i = 0; i < fixedDraws; ++i)
      sight.looks[i].shadow = casts[i];
    for (std::uint32_t i = 0; i < lanterns * lamp.size; ++i)
      sight.looks[lamp.first + i].ease = 1;
    for (std::uint32_t i = 0; i < lanterns * links * chain.size; ++i)
      sight.looks[chain.first + i].ease = 2;
    for (auto i = hull; i < hullEnd; ++i)
      sight.looks[i].shadow = true, sight.looks[i].light = {.bounce = 0, .lamps = {0, 0, 0, 0}, .sky = 0};
    for (const auto &part : {base, ring[0], ring[1], ring[2], cradle, shutter})
      for (std::uint32_t i = 0; i < part.size; ++i)
        sight.looks[part.first + i].shadow = true;

    if (c.has("light.bin"))
      lit = room.read(c.read("light.bin"), scene, fixedDraws, baked);
    scene.baked.resize(scene.vertices.size());
    for (std::uint32_t i = 0; i < baked; ++i) {
      auto &light = scene.baked[i];
      if (lit)
        light.bounce = room.bounce[i], light.lamps = room.lamps[i];
      else
        light = render::bakeLight(vec3(.10f, .11f, .12f));
      light.sky = 0;
    }
    if (!lit)
      room.panorama.assign(RoomLight::wide * RoomLight::high, vec3(.12f));
    surround = lit ? std::move(room.surround) : materials::bakeEnvironment(RoomLight::wide, RoomLight::high, room.panorama, RoomLight::sharp, 64);
    probes = materials::bakeProbes({.lower = {-12.2f, -1.3f, -1.2f}, .upper = {12.2f, 15.8f, 56.2f}, .center = {0, 3.4f, 13}, .fade = 1, .inset = 2},
                                   [&](vec3, vec3 way) {
                                     const float u = std::atan2(way.z, way.x) / tau + .5f, v = std::acos(glm::clamp(way.y, -1.f, 1.f)) / glm::pi<float>();
                                     const auto x = std::min(unsigned(u * RoomLight::wide), RoomLight::wide - 1), y = std::min(unsigned(v * RoomLight::high), RoomLight::high - 1);
                                     // A window close to the edge would fill the water with its glare.
                                     const vec3 c = room.panorama[y * RoomLight::wide + x];
                                     return c * std::min(1.f, .42f / std::max(1e-4f, glm::dot(c, vec3(.2126f, .7152f, .0722f))));
                                   }, 256);
  }

  render::Scene &scene() override { return pieces.scene; }

  gpu::Quality quality(Tier t) override {
    tier = t;
    gpu::Quality q{.photometric = true};
    q.shaders = shaders;
    q.fixedMaterials = true; // One shader per material, so the browser compiles only what is drawn.
    q.environment = &surround;
    q.bakedLight = true;
    q.outputPass = true;
    q.bloomPyramid = true;
    q.probeEnvironment = &surround;
    q.screenReflections = t != Tier::low;
    q.sunCascades = cascades(t);
    q.sunDistance = 60;
    q.shadowPages = q.sunCascades + 6; // One lamp that shines to all sides.
    q.pageSize = 1024;
    q.fogTile = 8; // Wider cells smear the beams between the bars of the roof, most of all in a small picture.
    q.fogSlices = t == Tier::high ? 112 : t == Tier::medium ? 80 : 48;
    q.temporalScale = gpu::TemporalScale::native;
    return q;
  }
  // Mist, shadows and reflections belong to the device, so another tier needs a new one.
  bool select(gpu::Pipeline &, Tier t) override {
    const bool same = t == tier;
    tier = t;
    sight.detail = t == Tier::high ? .6f : t == Tier::medium ? .8f : 1.2f;
    return same;
  }

  void draw(gpu::Pipeline &pipeline, const View &view) override {
    const Moment m(view.time);
    const auto &draws = pieces.scene.draws;
    sight.eye = view.camera.eye, sight.metre = float(view.height) / (2 * std::tan(view.camera.fovY / 2));
    const float day = 1 - .45f * m.eclipse;
    for (std::size_t i = 0; i < draws.size(); ++i)
      sight.looks[i].parameters = kind[draws[i].material] == pool
                                      ? vec4(view.camera.eye, pool + m.t)
                                      : vec4(m.angle, m.charge, day, kind[draws[i].material]);
    auto all = lamps(m);
    for (unsigned i = 0; i < lanterns; ++i) {
      const mat4 hang = lanternAt(i, m);
      const float drop = lanternDrop(i);
      const mat4 body = glm::translate(hang, vec3(0, -drop, 0)) * glm::rotate(mat4(1), chance(i) * 6, vec3(0, 1, 0));
      put(lamp, body, i);
      put(flame, glm::scale(glm::translate(body, vec3(0, -.80f, 0)), vec3(1.4f)), i);
      for (std::uint32_t j = 0; j < lamp.size; ++j)
        if (pieces.scene.materials[draws[lamp.first + j].material].name == "Pane")
          sight.looks[lamp.first + i * lamp.size + j].parameters.y = flicker(m, i);
      sight.looks[flame.first + i].parameters.y = flicker(m, i);
      for (unsigned k = 0; k < links; ++k)
        put(chain, glm::translate(hang, vec3(0, -drop + float(k + 1), 0)), i * links + k);
    }
    for (unsigned i = lanterns; i < flames; ++i) { // On the altar.
      const unsigned k = (i - lanterns) % 11;
      static constexpr float tall[]{.13f, .20f, .10f, .26f, .17f, .31f, .22f, .12f, .24f, .15f, .09f};
      const float side = i < lanterns + 11 ? -.62f : .62f, way = i < lanterns + 11 ? 1.f : -1.f;
      put(flame, at({side + way * (float(k) - 5) * .064f, 2.45f + tall[k], 1.55f}), i);
      sight.looks[flame.first + i].parameters.y = flicker(m, i) * .8f;
    }
    // The planetarium.
    const mat4 stand = glm::scale(glm::translate(mat4(1), orreryPlace + vec3(0, m.height, 0)), vec3(grown));
    const auto turned = rings(m);
    put(base, stand);
    for (int i = 0; i < 3; ++i)
      put(ring[i], turned[std::size_t(i)]);
    const mat4 globe = stand * glm::translate(mat4(1), heart / grown) * glm::rotate(mat4(1), -.30f, vec3(0, 0, 1));
    put(cradle, globe);
    for (const auto &part : {planet, shutter})
      put(part, globe * glm::rotate(mat4(1), m.angle, vec3(0, 1, 0)));
    for (const auto &w : wheels) {
      mat4 place = glm::translate(stand, w.at);
      if (w.upright)
        place = place * glm::rotate(mat4(1), std::atan2(w.at.x, w.at.z), vec3(0, 1, 0)) * glm::rotate(mat4(1), glm::half_pi<float>(), vec3(1, 0, 0));
      put(w.copy, place * glm::rotate(mat4(1), w.turns * m.angle + w.start, vec3(0, 1, 0)));
    }
    // Water leaves the rings while they rise.
    const float wet = std::max(hold(m.t, 2.9f, 4.4f, 9.0f, 11.6f), .35f * hold(m.t, 12.4f, 13.5f, 14.5f, 16.5f));
    for (unsigned i = 0; i < streams; ++i) {
      static constexpr float radii[]{2.62f, 2.11f, 1.39f};
      const auto r = std::size_t(i % 3);
      const float a = tau * chance(i * 13 + 1);
      vec3 from(turned[r] * vec4(radii[r] * std::cos(a), -.08f, radii[r] * std::sin(a), 1));
      if (i >= ringStreams) { // Over the edge of the table.
        const float b = tau * (float(i - ringStreams) + .6f * chance(i + 7)) / float(streams - ringStreams);
        from = orreryPlace + vec3(4.24f * std::cos(b), m.height + .60f, 4.24f * std::sin(b));
      }
      const float strong = wet * step(.25f, .55f, chance(i * 5 + 2) * .6f + .4f * wet) * step(.05f, .4f, from.y);
      const float wide = i < ringStreams ? 1.4f + 1.4f * chance(i) : .35f + .35f * chance(i); // Threads from the table.
      put(stream, glm::scale(glm::translate(mat4(1), from), vec3(wide, std::max(from.y, .01f), wide)), i, strong > .01f);
      sight.looks[stream.first + i].parameters = {m.angle, strong, from.y, 2};
    }
    // Birds circle in the light below the hole.
    for (unsigned i = 0; i < birds; ++i) {
      const float own = float(i) * 1.7f, a = m.angle * (i % 2 ? -1.f : 1.f) + own, r = 1.9f + 1.5f * chance(i + 60);
      const vec3 middle(.4f + chance(i + 80), 8.6f + 2.6f * chance(i + 70), 11.5f + 3 * chance(i + 90));
      const auto path = [&](float q) { return middle + vec3(r * std::cos(q), .5f * std::sin(2 * q + own), 1.4f * r * std::sin(q)); };
      const vec3 here = path(a), way = glm::normalize(path(a + (i % 2 ? -.05f : .05f)) - here);
      const vec3 side = glm::normalize(glm::cross(way, vec3(0, 1, 0)) + vec3(0, .25f, 0)), up = glm::cross(side, way);
      put(bird, mat4(vec4(side, 0), vec4(up, 0), vec4(-way, 0), vec4(here, 1)), i);
      sight.looks[bird.first + i].parameters = {m.angle, std::fmod(m.angle * 60 + own * 3, tau), 0, 4};
    }

    // The lamp in the planet. A shutter that turns with the planet cuts its light into rays. While it is out
    // it waits below the floor, so its shadows are not drawn again.
    if (m.charge > 0)
      all.push_back({.position = orreryPlace + heart + vec3(0, m.height, 0), .range = 10.5f, .intensity = vec3(1350, 556, 90) * (m.charge + .5f * m.toll), .radius = .9f});
    else
      all.push_back({.position = {0, -5, 12}, .range = .01f, .radius = .9f});
    pipeline.setLights(all);
    auto shadows = render::shadows::Options::sun(cascades(tier), 60);
    shadows.divisions = 1, shadows.lights = {std::uint32_t(all.size() - 1)};
    pipeline.setShadowPages(shadows);

    gpu::Lighting light;
    light.clear = {.8f, .9f, 1, 1};
    light.ambient = vec3(0, .115f, .130f) * day; // Only the air takes it. Stone has its own light from light.bin.
    light.direction = glm::normalize(toSun);
    light.radiance = vec3(66, 90, 98) * (1 - .88f * m.eclipse); // The planet takes over from the sun.
    light.exposure = 1.5f;
    gpu::Effects fx;
    fx.finish.filmic = true;
    fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
    fx.finish.bloom = .20f;
    fx.finish.contrast = 1.24f;
    fx.finish.saturation = 1.05f;
    fx.indirect = 0;
    fx.samples = 1;
    fx.continuousLighting = true;
    fx.reflections = 1;
    fx.environmentScale = 1;
    if (tier != Tier::low)
      fx.screenReflections = {.maxRoughness = .35f, .maxDistance = 60, .maxThickness = .8f, .edgeFade = .08f, .quality = tier == Tier::high ? gpu::ReflectionQuality::high : gpu::ReflectionQuality::medium};
    fx.fog.extinction = .0075f; // Each row of pillars stands paler in the haze.
    fx.fog.layerExtinction = .006f;
    fx.fog.layerHeight = .15f;
    fx.fog.layerFalloff = 1.1f;
    fx.fog.albedo = {.64f, .86f, .92f};
    fx.fog.anisotropy = .2f;
    // Dust hangs thicker under the hole. Seen from inside the shaft it would be a white sheet, so it thins as
    // the eye comes near. The guided route stays outside, where the value is constant and the fog keeps its history.
    const vec3 along = glm::normalize(toSun), away = vec3(view.camera.eye) - opening;
    const float clear = glm::mix(.22f, 1.f, glm::smoothstep(3.f, 8.f, glm::length(away - along * glm::dot(away, along))));
    static constexpr vec3 dusty[]{{12.6f, 3.8f, .030f}, {8.8f, 4.6f, .020f}, {4.6f, 4.4f, .012f}}; // Height, radius, extinction.
    for (const vec3 d : dusty)
      fx.fog.volumes[fx.fog.volumeCount++] = {gpu::FogShape::sphere, opening - toSun * (opening.y - d.x), vec3(d.y), d.z * clear, .6f * d.y};
    fx.fog.distance = 48;
    fx.fog.volumes[fx.fog.volumeCount++] = {gpu::FogShape::sphere, orreryPlace + heart, vec3(3.8f), .070f * clear, 2.4f}; // The rays of the planet need some too.
    fx.fog.volumes[fx.fog.volumeCount++] = {gpu::FogShape::box, opening - toSun * opening.y + vec3(0, .2f, 0), {2.4f, .6f, 2.6f}, .11f, .5f}; // Spray where the beam meets the water.
    fx.fog.ambientScale = .5f;
    fx.probes = probes;
    auto camera = view.camera;
    camera.nearClip = .12f, camera.farClip = 90;
    pipeline.draw({.camera = camera, .width = view.width, .height = view.height, .time = m.t,
                   .sampling = render::Sampling::temporal, .cut = view.cut}, light, fx, sight, nullptr, &seen);
  }

  Pose camera(double t, float aspect) const override { return route(float(t), aspect); }
  Pose shot(double t, float aspect, std::string_view variant) const override {
    const float a = float(t) * turn, narrow = std::clamp((1.72f - aspect) / 1.05f, 0.f, 1.f);
    if (variant == "1") {
      const float orbit = .40f * std::sin(a - .21f); // Stays between the piers.
      return {{10.2f * std::sin(orbit), 3.9f - 1.5f * std::sin(a), 12 + 10.2f * std::cos(orbit)}, {0, 4.2f, 12}, 56 + 34 * narrow, 4.25f};
    }
    if (variant == "2")
      return {{2.79f + .63f * std::sin(a), .88f + .21f * std::cos(a), 25.5f + 3.2f * std::sin(a)}, {0, 3.4f, 12}, 47 + 28 * narrow, 4.25f};
    return variant.empty() ? camera(t, aspect) : World::shot(t, aspect, variant);
  }
  std::string state() const override {
    return std::string(",\"mist\":\"") + (tier == Tier::high ? "fine" : tier == Tier::medium ? "medium" : "coarse") + "\",\"reflections\":\"" + (tier == Tier::low ? "room" : "screen") + "\",\"lightBaked\":" + (lit ? "true" : "false") + ",\"draws\":" + std::to_string(pieces.scene.draws.size()) +
           ",\"calls\":" + std::to_string(seen.opaque.calls + seen.transparent.calls) + ",\"triangles\":" + std::to_string(seen.opaque.triangles + seen.transparent.triangles);
  }
#ifndef __EMSCRIPTEN__
  void author(const std::filesystem::path &folder) override {
    const auto bytes = content.read("tint.bin");
    std::vector<std::uint8_t> tint(bytes.size());
    std::memcpy(tint.data(), bytes.data(), bytes.size());
    Tracer tracer(pieces.scene, baked, fixedDraws, hull, pieces.material("Glass"), std::move(tint));
    tracer.run().write(folder / "light.bin", pieces.scene, fixedDraws);
  }
#endif

private:
  void dress() {
    struct Dress {
      std::string_view name;
      int shader;
      float kind;
    };
    static constexpr Dress table[]{{"Stone", solidShader, 0}, {"Ashlar", solidShader, 1}, {"Wood", solidShader, 2}, {"Iron", solidShader, 3},
                                   {"Leaf", solidShader, 4}, {"Fern", solidShader, 6}, {"Wax", solidShader, 5}, {"Dark", solidShader, 3},
                                   {"Glass", solidShader, 20}, {"Brass", solidShader, 10}, {"Engraved", solidShader, 11}, {"Gem", solidShader, 12},
                                   {"Ocean", solidShader, 13}, {"Bronze", solidShader, 14}, {"Water", lightShader, pool}, {"Flame", lightShader, 0},
                                   {"Pane", lightShader, 1}, {"Stream", lightShader, 2}, {"Dust", lightShader, 3}, {"Feather", lightShader, 4}, {"Sky", lightShader, 5}};
    for (auto &m : pieces.scene.materials) {
      const auto found = std::ranges::find(table, m.name, &Dress::name);
      if (found == std::end(table))
        throw std::runtime_error("The choir has no shader for material " + m.name);
      m.shader = found->shader;
      kind.push_back(found->kind);
      if (found->kind == pool)
        m.blend = true, m.base = vec4(1), m.roughness = 1, m.metallic = 0;
      if (m.name == "Stream")
        m.blend = true;
      if (m.name == "Flame")
        m.displacement = .05f;
      if (m.name == "Feather" || m.name == "Dust")
        m.displacement = .5f;
      if (m.shader == solidShader && found->kind < 9 && found->kind != 3)
        m.metallic = 0;
    }
  }
};

inline std::unique_ptr<worlds::World> make(const worlds::Content &content) { return std::make_unique<Choir>(content); }
} // namespace choir
