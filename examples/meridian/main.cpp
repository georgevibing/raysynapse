// SPDX-License-Identifier: MIT
#include "host/game.hpp"
#include "host/hud.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "moves.hpp"
#include "raster.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <engine/stage/terrain.hpp>

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4;
using Key = host::Key;

class Meridian final : public host::Game {
  gpu::Config config;
  std::filesystem::path content;
  host::World world;
  // A heightfield rises between the authored cliff and the distant Blender
  // skyline.
  static std::vector<float> ridgeHeights() {
    std::vector<float> heights;
    for (int j = -64; j <= 64; ++j)
      for (int i = -64; i <= 64; ++i) {
        const float x = i * 1.5f, z = j * 1.5f;
        const float r = std::hypot(x, z);
        const float spine = std::exp(-std::pow((r - 44.f) / 12.f, 2.f));
        const float crags = 3.1f * std::sin(.14f * x + .17f * z) +
                            2.4f * std::sin(.22f * z - .09f * x) +
                            1.25f * std::cos(.55f * z) * std::sin(.32f * x);
        heights.push_back(-11.f + spine * (9.f + crags));
      }
    return heights;
  }
  const std::vector<float> heights = ridgeHeights();
  render::Terrain slopes{{129, 129, 1.5f, {-96, 0, -96}, heights},
                         {.chunk = 16, .pixelError = 2, .chunks = 64}};
  std::unique_ptr<stage::TerrainModel> land;
  materials::Environment sky = host::makeSky();
  host::Overlay hud;
  host::FreeFlight flight;
  raster::Controls controls;
  std::array<Moves, 3> graphs;
  std::array<host::Model, 2> keepers;
  stage::UpdateReport animation;
  vec3 position{0};
  float heading = 0, time = 0, orbit = 0, pitch = 0;
  bool beacon = false, wind = false;
  using Clock = std::chrono::steady_clock;
  Clock::time_point start{};
  unsigned tick = 0;
  bool scripted = false;
  std::unique_ptr<gpu::Pipeline> pipeline;

  void surfaces() {
    for (auto &m : world.stage.scene().materials) {
      if (m.name == "Pennant") {
        m.shader = wind && raster::flags ? 0 : -1;
        m.displacement = m.shader == 0 ? .16f : 0.f;
      }
      if (!raster::glass)
        continue;
      if (m.name == "Crystal")
        m.lobes.transmission = .86f, m.lobes.thickness = .23f;
      if (m.name == "Brass")
        m.lobes.anisotropy = .72f;
      if (m.name == "Velvet")
        m.lobes.sheenColour = {.66f, .18f, .09f}, m.lobes.sheenRoughness = .53f;
    }
  }

  void company() {
    for (std::size_t i = 0; i < keepers.size(); ++i) {
      auto &k = keepers[i];
      if (world.stage.alive(k.object))
        continue;
      k = world.models.front();
      k.object = world.stage.spawn(k.model, k.fit);
      (void)world.stage.tint(k.object,
                             i ? vec3(.54f, .8f, 1) : vec3(1, .48f, .33f));
    }
  }

  render::Perspective follow(float aspect) const {
    const vec3 back(std::sin(orbit), 0, std::cos(orbit));
    // Keep the eye on the player's side of the door jambs and the brass rings.
    // Pull the boom in before a sideways step puts the camera inside a wall.
    const float lateral = glm::smoothstep(.38f, 1.53f, std::abs(position.x));
    const float z = position.z;
    const float jamb = std::min(std::abs(z), std::abs(z + 16.5f));
    const float clearance = glm::dot(back, vec3(position.x, 0, z + 10)) < 0
                                ? glm::length(vec2(position.x, z + 10)) - 1.94f
                                : 4.1f;
    const float reach =
        std::min(glm::mix(4.1f, std::max(1.45f, jamb - 1.16f), lateral),
                 std::clamp(clearance, 1.45f, 4.1f));
    const auto eye =
        position + reach * back + vec3(0, 1.08f + .249f * reach, 0);
    const float tilt = .078f + .086f * (4.1f - reach) - pitch;
    return {eye,
            -std::cos(tilt) * back - vec3(0, std::sin(tilt), 0),
            .95f + .12f * (4.1f - reach),
            aspect,
            .08f,
            245.f};
  }

  void lights() {
    auto sources = world.level->lights();
    std::vector<render::lights::Light> lamps(sources.begin(), sources.end());
    if (beacon)
      lamps.push_back({{0, 3.3f, -8.86f}, 9.f, {102, 36, 7}, .68f});
    pipeline->setLights(lamps);
    if constexpr (raster::returns) {
      const std::array<gpu::IndirectSurface, 3> walls{
          {{{0, 3.3f, -9.22f},
            {.77f, 0, 0},
            {0, .77f, 0},
            {},
            beacon ? vec3(9, 3, .6f) : vec3(1, .32f, .06f)},
           {{0, 0, -8}, {6, 0, 0}, {0, 0, -8}, {.035f, .058f, .081f}},
           {{0, 7.5f, -8}, {8, 0, 0}, {0, 0, 8}, {}}}};
      pipeline->setIndirectSurfaces(walls);
    }
  }

public:
  Meridian(const gpu::Config &c, const std::filesystem::path &dir)
      : config(c), content(dir), world(dir), hud(dir) {
    if (!world.level)
      throw std::runtime_error("Meridian needs levels/meridian.glb. Export "
                               "level.py and build again.");
    world.start(position, heading);
    land = std::make_unique<stage::TerrainModel>(
        world.stage, slopes,
        render::Material{.name = "Schist",
                         .base = {.073f, .106f, .163f, 1},
                         .roughness = .92f});
    company();
    surfaces();
    pipeline = std::make_unique<gpu::Pipeline>(
        world.stage.scene(), config,
        raster::prepared(sky, world.stage.scene()));
    raster::select(*pipeline);
  }
  gpu::Pipeline &renderer() override { return *pipeline; }
  void inspect(host::StateSnapshot &out) const override {
    host::fillState(out, world, observed, graphs[0].stateName());
  }
  void choose() override { controls.choose(*pipeline, problem); }
  void reload(host::Saved saved) override {
    if (host::readDescription(content).level.empty())
      throw std::invalid_argument(
          "Restore meridian.glb as the level in game.json");
    world.reload(content, saved != host::Saved::values);
    company();
    surfaces();
    if (saved == host::Saved::shaders)
      controls.reload(pipeline, world, config, sky);
  }

  // One circuit every two minutes. Stop in each room to let the eye adapt.
  host::Input script(unsigned f) override {
    scripted = true;
    tick = f;
    host::Input input;
    f %= 7200;
    const auto hold = [&](unsigned start, unsigned count, Key key) {
      if (f >= start && f < start + count)
        input.held |= 1u << unsigned(key);
    };
    hold(210, 1080, Key::w);
    hold(1660, 177, Key::d);
    hold(1950, 480, Key::w);
    hold(2530, 177, Key::a);
    hold(2790, 420, Key::w);
    if (f == 1580)
      input.edges = 1u << unsigned(Key::space);
    if ((f >= 3690 && f < 4110) || (f >= 6600 && f < 7020))
      input.look.x = glm::pi<float>() / 420.f;
    hold(4130, 420, Key::w);
    hold(4570, 177, Key::d);
    hold(4800, 480, Key::w);
    hold(5300, 177, Key::a);
    hold(5520, 1080, Key::w);
    return input;
  }

  void update(const host::Input &input, float dt) override {
    if (scripted)
      start = Clock::now();
    controls.update(input, dt, *pipeline);
    time += dt;
    world.look(input);
    if (input.pressed(Key::digit2)) {
      wind = !wind;
      surfaces();
    }
    const bool flying = flight.update(input, dt, follow(1));
    if (!flying) {
      orbit -= input.look.x;
      pitch = std::clamp(pitch + input.look.y, -.35f, .48f);
    }
    const vec2 inputMove = flying ? vec2(0) : input.move();
    const vec3 way(
        inputMove.x * std::cos(orbit) - inputMove.y * std::sin(orbit), 0,
        -inputMove.y * std::cos(orbit) - inputMove.x * std::sin(orbit));
    const auto prev = position;
    const auto within = [](vec3 p) {
      if (p.z > 18 || p.z < -25 || std::abs(p.x) > 4.4f)
        return false;
      if ((std::abs(p.z) < 1.17f || std::abs(p.z + 16.5f) < 1.05f) &&
          std::abs(p.x) > 1.55f)
        return false;
      return glm::length(vec2(p.x, p.z + 10)) > 2.12f;
    };
    const vec3 delta = dt * 1.2f * way;
    if (within(position + vec3(delta.x, 0, 0)))
      position.x += delta.x;
    if (within(position + vec3(0, 0, delta.z)))
      position.z += delta.z;
    if (!flying && input.pressed(Key::space) &&
        glm::length(position - vec3(0, 0, -10)) < 6.f)
      beacon = !beacon;
    const float turn = prev == position
                           ? 0.f
                           : std::remainder(std::atan2(way.x, way.z) - heading,
                                            glm::two_pi<float>());
    heading += turn * std::min(1.f, 10 * dt);
    const auto eye = follow(1).eye;
    for (unsigned i = 0; i < 3; ++i) {
      auto &actor = i ? keepers[i - 1] : world.models.front();
      const auto t = time * .47f + i * 2.f;
      const auto at = i ? vec3(i == 1 ? -3.1f : 3.1f, 0,
                               (i == 1 ? 7.f : -4.3f) + std::sin(t) * 1.42f)
                        : position;
      const float direction =
          i ? glm::pi<float>() * glm::smoothstep(-.19f, .19f, -std::cos(t))
            : heading;
      world.place(actor, at, direction);
      const float speed =
          i ? .8f * std::abs(std::cos(t)) : float(prev != position);
      if (!graphs[i].drive(world, actor, world.placed(actor, at, direction), dt,
                           speed, i ? 0 : turn * 10, eye))
        world.play(actor, speed > 0 ? "walk" : "idle");
    }
    animation = world.animate(dt);
  }

  void draw(unsigned w, unsigned h) override {
    const auto light = raster::lighting(world);
    auto fx = raster::frame(position, controls.motionFilter, controls.output,
                            *pipeline);
    const float aspect = float(w) / h;
    auto camera = flight.active()
                      ? flight.camera(aspect)
                      : world.levelView(aspect).value_or(follow(aspect));
    if (aspect < .8f)
      camera.fovY = 2 * std::atan(.8f * std::tan(camera.fovY * .5f) / aspect);
    const render::ViewInput view{.camera = camera,
                                 .width = w,
                                 .height = h,
                                 .time = time,
                                 // The survey cameras have fixed pixels. Use
                                 // the stock unjittered view there.
                                 .sampling = world.view && !flight.active() &&
                                                     !raster::temporalOnly
                                                 ? render::Sampling::single
                                                 : render::Sampling::temporal};
    (void)land->update(camera, h);
    pipeline->resize(w, h);
    (void)world.stage.sync(*pipeline);
    lights();
    const float unit = std::min(w / 400.f, h / 720.f);
    if (!flight.active() && !world.view) {
      hud.rect({26 * unit, 26 * unit, 278 * unit, 70 * unit},
               {.012f, .026f, .044f, .82f});
      hud.rect({26 * unit, 26 * unit, 3 * unit, 70 * unit}, {1, .61f, .16f, 1});
      hud.text("M E R I D I A N", {45, 34}, 17, {1, .74f, .38f, 1});
      const bool near = glm::length(position - vec3(0, 0, -10)) < 6;
      hud.text(
          near ? (beacon ? "SPACE    Dim the lens" : "SPACE    Ignite the lens")
               : (beacon ? "Return to the terrace" : "Find the solar chamber"),
          {45, 57}, 19);
    }
    pipeline->setHud(hud.draw(w, h, time, {}, controls.motionFilter, animation,
                              problem, controls.status(*pipeline)));
    observed.draw(*pipeline, view, light, fx, world.stage.policy(),
                  raster::level().cascades);
    if (scripted) {
      const double ms =
          std::chrono::duration<double, std::milli>(Clock::now() - start)
              .count();
      const auto eye = pipeline->exposure().value_or(gpu::ExposureReading{});
      std::printf(
          "meridian %u %u %u %.4f %.3f %.3f %d %.5f %.5f %llu %llu\n", tick, w,
          h, ms, position.x, position.z, int(beacon), eye.ev100, eye.metered,
          static_cast<unsigned long long>(eye.frame),
          static_cast<unsigned long long>(pipeline->rasterStorage().total()));
    }
  }
};

std::unique_ptr<host::Game>
host::createGame(const gpu::Config &config,
                 const std::filesystem::path &content) {
  return std::make_unique<Meridian>(config, content);
}
