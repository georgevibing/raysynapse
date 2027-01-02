// SPDX-License-Identifier: MIT
#include "caretaker.hpp"
#include "host/game.hpp"
#include "host/hud.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "hall.hpp"
#include "orrery.hpp"
#include "raster.hpp"
#include "scenery.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4;
using Key = host::Key;
using meridian::Caretaker, meridian::Orrery, meridian::Rounds, meridian::floorAt;

class Meridian final : public host::Game {
  gpu::Config config;
  std::filesystem::path content;
  host::World world;
  meridian::Scenery scenery;
  materials::Environment sky;
  meridian::HallLight indoors;
  host::Overlay hud;
  host::FreeFlight flight;
  raster::Controls controls;
  Orrery orrery;
  Caretaker robot; // The player.
  std::array<Caretaker, 2> keepers;
  std::array<Rounds, 2> rounds;
  stage::UpdateReport animation;
  vec3 velocity{0};
  float time = 0, orbit = 0, pitch = 0;
  float eye = 1, inside = 0; // Exposure factor of the adapting eye, and its adaptation to the hall, 0 to 1.
  vec3 seen{0, 2, 21}; // Where the last view was drawn from.
  float boom = 4.1f, height = 0, gaze = 0, idle = 0, call = 0;
  bool beacon = false, wind = false;
  // Using the lever: roll to the mark, reach, pull, let go.
  enum class Act { none, roll, reach, pull, release } act = Act::none;
  float actTime = 0;
  bool leverFrom = false;
  using Clock = std::chrono::steady_clock;
  Clock::time_point start{};
  unsigned tick = 0;
  bool scripted = false;
  vec3 lanternGlow{0}, filamentGlow{0}, eyeGlow{0};
  std::unique_ptr<gpu::Pipeline> pipeline;

  void bake() {
    const auto panorama = meridian::Scenery::environment(content);
    sky = panorama.bake();
    indoors = meridian::bakeHall(panorama, world.level->lights());
  }
  gpu::Quality quality() const {
    auto q = raster::prepared(sky, world.stage.scene());
    q.probeEnvironment = &indoors.atlas;
    return q;
  }

  void surfaces() {
    for (auto &m : world.stage.scene().materials) {
      if (m.name == "Pennant" || m.name == "Braid" || m.name == "Shade") {
        m.shader = wind && raster::flags ? 0 : -1;
        m.displacement = m.shader == 0 ? .30f : 0.f;
      }
      if (!raster::glass)
        continue;
      if (m.name == "Crystal")
        m.lobes.transmission = 1, m.lobes.thickness = .30f;
      if (m.name == "Pennant" || m.name == "Velvet")
        m.lobes.sheenColour = {.62f, .16f, .07f}, m.lobes.sheenRoughness = .50f;
    }
    // Brass runs all over the building. Only the instrument is close enough to pay for a brushed shine.
    if (auto *m = raster::glass ? world.stage.material(orrery.body(), "Brass") : nullptr)
      m->lobes.anisotropy = .45f;
  }

  // Models beside the one game.json names. Each keeper has a paint, a tool and a job of its own.
  void company() {
    const auto pack = host::readFile(content / "models/keeper.pack");
    for (auto &k : keepers)
      if (world.stage.alive(k.body))
        k.unload(world.stage);
    const auto &player = world.models.front();
    robot.adopt(world.stage, player.model, player.object, "", {});
    keepers[0].load(world.stage, pack, "sweeper", "Sweep", {"Handle", "Bristle", "Ferrule"});
    keepers[0].paint(world.stage, "Enamel", {.030f, .235f, .245f});
    keepers[1].load(world.stage, pack, "polisher", "Polish", {"Cloth"});
    keepers[1].paint(world.stage, "Enamel", {.86f, .76f, .60f});
    keepers[1].paint(world.stage, "Shell", {.60f, .075f, .030f});
    rounds[0] = Rounds({{{-3.0f, 4.7f}, .5f, 9.6f}, {{-3.3f, 8.0f}, 1.2f, 7.2f}, {{-2.7f, 11.2f}, 2.3f, 9.6f}, {{-3.4f, 7.4f}, 1.9f, 7.2f}});
    rounds[1] = Rounds({{{4.56f, -5.98f}, 0, 10.8f}, {{4.56f, -7.67f}, glm::pi<float>(), 10.8f}});
    if (keepers[0].position == vec3(0)) {
      keepers[0].position = {-3.0f, 0, 4.7f}, keepers[0].heading = .5f;
      keepers[1].position = {4.56f, meridian::hall, -5.98f}, keepers[1].heading = 0;
    }
    for (auto *k : {&robot, &keepers[0], &keepers[1]})
      (void)world.stage.fitBodyShade(k->model());
    if (const auto *m = world.stage.material(robot.model(), "Glow"))
      eyeGlow = m->emissive;
  }

  void furnish() {
    // The starter shows a small copy of every file in models/. This game places its own.
    for (std::size_t i = 1; i < world.models.size(); ++i)
      (void)world.stage.unload(world.models[i].model);
    world.models.resize(1);
    scenery.load(world.stage, content, raster::flags ? 1 : 0);
    orrery.load(world.stage, content);
    if (const auto *m = world.stage.material(scenery.site(), "Lantern"))
      lanternGlow = m->emissive;
    if (const auto *m = world.stage.material(scenery.site(), "Filament"))
      filamentGlow = m->emissive;
  }

  // Where a robot fits. Walls, columns, lanterns, the ramp's side steps and the orrery are solid.
  bool within(vec3 p) const {
    const float x = std::abs(p.x), z = p.z;
    if (z > 18 || z < -25 || x > 4.4f)
      return false;
    if ((std::abs(z) < 1.17f || std::abs(z + 16.5f) < 1.05f) && x > 1.55f)
      return false;
    if (z > .3f && z < 2.65f && x > .98f && x < 2.65f)
      return false;
    if (z < -.5f && z > -15.6f)
      for (int j = 0; j < 5; ++j)
        if (glm::length(vec2(x - 4.62f, z + 2.55f + 2.85f * float(j))) < .60f)
          return false;
    if (glm::length(vec2(x - 3.62f, z - .98f)) < .60f)
      return false;
    for (const auto &k : keepers) {
      const vec2 gap(p.x - k.position.x, z - k.position.z), before(robot.position.x - k.position.x, robot.position.z - k.position.z);
      if (glm::length(gap) < .78f && glm::length(gap) < glm::length(before))
        return false;
    }
    return glm::length(vec2(p.x, z + 10)) > 2.12f;
  }

  render::Perspective follow(float aspect) const {
    const vec3 back(std::sin(orbit), 0, std::cos(orbit));
    const float tilt = .078f + .086f * (4.1f - boom) - pitch - .115f * gaze;
    const auto eye = vec3(robot.position.x, height, robot.position.z) + boom * back + vec3(0, 1.08f + .249f * boom, 0);
    return {eye, -std::cos(tilt) * back - vec3(0, std::sin(tilt), 0), .95f + .12f * std::max(0.f, 4.1f - boom), aspect, .08f, 900.f};
  }
  // Keep the eye on the player's side of the door jambs and the brass rings. Pull the boom in
  // before a sideways step puts the camera inside a wall, and let it out slowly.
  void trail(float dt) {
    const vec3 &p = robot.position;
    const vec3 back(std::sin(orbit), 0, std::cos(orbit));
    const float lateral = glm::smoothstep(.38f, 1.53f, std::abs(p.x));
    const float jamb = std::min(std::abs(p.z), std::abs(p.z + 16.5f));
    const float full = 4.1f + .55f * gaze;
    const float clearance = glm::dot(back, vec3(p.x, 0, p.z + 10)) < 0 ? glm::length(vec2(p.x, p.z + 10)) - 1.94f : full;
    const float want = std::min(glm::mix(full, std::max(1.45f, jamb - 1.16f), lateral), std::clamp(clearance, 1.45f, full));
    boom += (want - boom) * std::min(1.f, (want < boom ? 9.f : 2.6f) * dt);
    height += (p.y - height) * std::min(1.f, 8 * dt);
  }

  void lights() {
    const float glow = orrery.light(), out = 1 - inside;
    auto sources = world.level->lights();
    std::vector<render::lights::Light> lamps(sources.begin(), sources.end());
    for (auto &lamp : lamps)
      if (lamp.position.z < -.5f && lamp.position.z > -16) // The lanterns of the hall answer the lens.
        lamp.intensity *= 1 + .55f * glow + 11 * out;      // From the sunlit court they have to shine brighter.
    // Every lamp costs time in each pixel it can reach. Low keeps the ones that show most.
    const bool all = host::preset != host::Preset::low;
    if (all || out > .01f) {
      const float dim = all ? 1.f : 0.f;
      for (const float side : {-1.f, 1.f}) { // Two spots above the arch are kept on the instrument.
        const vec3 from(side * .9f, 6.1f, -1.0f);
        lamps.push_back({from, 11.5f, (4 * dim + 120 * out) * vec3(1, .80f, .54f), .1f, glm::normalize(Orrery::centre - from), .32f, .20f});
      }
      lamps.push_back({Orrery::centre + vec3(0, .1f, -1.0f), 6.f, (dim + 5 * out) * vec3(.8f, .45f, .18f), .2f}); // The pilot light.
    }
    if (glow > 0) { // The lens throws its light both ways and leaves its own rings dark.
      lamps.push_back({Orrery::centre + vec3(0, 0, .5f), 17.f, glow * vec3(26, 16, 7.4f), .5f, glm::normalize(vec3(0, -.22f, 1)), 1.40f, .75f});
      if (all) {
        lamps.push_back({Orrery::centre + vec3(0, .2f, -1.4f), 10.f, glow * vec3(9, 5, 2), .5f, {0, 0, -1}, 1.35f, .7f});
        lamps.push_back({Orrery::centre + vec3(0, .3f, -.4f), 4.f, glow * vec3(1.6f, .95f, .42f), .3f});
      }
    }
    pipeline->setLights(lamps);
    if constexpr (raster::returns) {
      const std::array<gpu::IndirectSurface, 3> walls{
          {{{0, 3.42f, -9.6f}, {.95f, 0, 0}, {0, .95f, 0}, {}, glm::mix(vec3(.3f, .1f, .02f), vec3(2.9f, 1.2f, .3f), glow)},
           {{0, meridian::hall, -8}, {6, 0, 0}, {0, 0, -8}, {.045f, .048f, .055f}},
           {{0, 7.5f, -8}, {8, 0, 0}, {0, 0, 8}, {}}}};
      pipeline->setIndirectSurfaces(walls);
    }
  }
  void glows() {
    const float glow = orrery.light(), run = 1 - std::abs(2 * orrery.aligned() - 1);
    if (auto *m = world.stage.material(scenery.site(), "Lantern"))
      m->emissive = lanternGlow * (1 + .30f * glow);
    if (auto *m = world.stage.material(scenery.site(), "Filament"))
      m->emissive = filamentGlow * (1 + 5.5f * glow + 2.2f * run * (.6f + .4f * std::sin(time * 9)));
    if (auto *m = world.stage.material(robot.model(), "Glow"))
      m->emissive = eyeGlow * (1 + 2.4f * call);
  }

  [[nodiscard]] bool near() const { return glm::length(vec2(robot.position.x, robot.position.z + 10)) < 6; }
  [[nodiscard]] bool atConsole() const {
    const vec2 gap(robot.position.x - Orrery::mark.x, robot.position.z - Orrery::mark.z);
    return glm::length(gap) < 2.1f && robot.position.z > -8.4f;
  }

  // Everything the player's robot does this frame.
  void drive(const host::Input &input, float dt, bool flying) {
    const vec2 stick = flying ? vec2(0) : input.move();
    const vec3 way(stick.x * std::cos(orbit) - stick.y * std::sin(orbit), 0,
                   -stick.y * std::cos(orbit) - stick.x * std::sin(orbit));
    if (!flying && input.pressed(Key::space) && near()) {
      beacon = !beacon;
      if (act == Act::none && atConsole() && glm::length(way) == 0)
        act = Act::roll, actTime = 0;
      else if (act == Act::none)
        orrery.set(beacon), call = 1; // From further away a signal does it. The lever follows.
    }
    if (act != Act::none && glm::length(way) > 0) { // The player goes first.
      if (act != Act::release)
        orrery.set(beacon);
      act = Act::none;
    }
    vec3 target = 1.2f * way;
    float face = glm::length(way) > 0 ? std::atan2(way.x, way.z) : robot.heading;
    Caretaker::Wish wish;
    std::optional<float> lever;
    actTime += dt;
    const float from = leverFrom, to = beacon;
    if (act == Act::roll) {
      const vec3 gap = Orrery::mark - vec3(robot.position.x, Orrery::mark.y, robot.position.z);
      const float far = glm::length(gap);
      if (far > .03f && actTime < 4) {
        face = far > .25f ? std::atan2(gap.x, gap.z) : glm::pi<float>();
        target = gap / far * std::min(1.f, 2.6f * far);
      } else {
        face = glm::pi<float>();
        if (std::abs(std::remainder(face - robot.heading, glm::two_pi<float>())) < .05f && glm::length(velocity) < .1f)
          act = Act::reach, actTime = 0, leverFrom = orrery.burning();
      }
    } else if (act == Act::reach) {
      lever = from, wish.reach = std::min(1.f, actTime / .55f), wish.bow = .17f * wish.reach;
      if (actTime > .68f)
        act = Act::pull, actTime = 0;
    } else if (act == Act::pull) {
      const float k = glm::smoothstep(0.f, 1.f, actTime / .52f);
      lever = glm::mix(from, to, k), wish.reach = 1, wish.bow = .17f - .10f * k;
      if (k > .7f)
        orrery.set(beacon);
      if (actTime > .66f)
        act = Act::release, actTime = 0;
    } else if (act == Act::release) {
      lever = to, wish.reach = std::max(0.f, 1 - actTime / .5f), wish.bow = .07f * wish.reach;
      if (actTime > .5f)
        act = Act::none;
    }
    orrery.invite = glm::mix(orrery.invite, act == Act::none && near() && !beacon ? 1.f : 0.f, std::min(1.f, 3 * dt));
    orrery.update(world.stage, dt, time, lever);

    velocity += (target - velocity) * std::min(1.f, 9 * dt);
    if (glm::length(velocity) < .01f && glm::length(target) == 0)
      velocity = vec3(0);
    const vec3 before = robot.position, delta = velocity * dt;
    const auto step = [&](vec3 by) {
      if (glm::length(by) > 0 && (within(robot.position + by) || act == Act::roll))
        robot.position += by;
    };
    step({delta.x, 0, 0}), step({0, 0, delta.z});
    robot.position.y = floorAt(robot.position.z);
    const float off = std::remainder(face - robot.heading, glm::two_pi<float>());
    const float turned = off * std::min(1.f, 8 * dt);
    robot.heading += turned;
    const vec3 moved = (robot.position - before) / dt;
    wish.speed = moved.x * std::sin(robot.heading) + moved.z * std::cos(robot.heading);
    wish.turn = turned / dt;
    wish.hand = orrery.knob() + vec3(.026f, .050f, .055f); // The wrist. The palm lies against the knob.
    if (act != Act::none)
      wish.look = orrery.knob() + vec3(0, .34f, -.50f), wish.interest = .35f; // Past the knob, so that the visor stays clear of it.
    else if (near() && orrery.moving())
      wish.look = Orrery::centre, wish.interest = 1;
    robot.pose(world.stage, dt, wish);
    call *= std::exp(-2.4f * dt);
  }

public:
  Meridian(const gpu::Config &c, const std::filesystem::path &dir) : config(c), content(dir), world(dir), hud(dir) {
    if (!world.level)
      throw std::runtime_error("Meridian needs levels/meridian.glb. Export level.py and build again.");
    bake();
    furnish();
    company();
    world.start(robot.position, robot.heading);
    surfaces();
    pipeline = std::make_unique<gpu::Pipeline>(world.stage.scene(), config, quality());
    raster::select(*pipeline);
    scenery.prepare(world.stage, *pipeline);
  }
  void restart() {
    host::restartRenderer(pipeline, world, config, [&] { return quality(); });
    controls.output.configured = nullptr;
    raster::select(*pipeline);
    scenery.prepare(world.stage, *pipeline);
  }
  gpu::Pipeline &renderer() override { return *pipeline; }
  void inspect(host::StateSnapshot &out) const override { host::fillState(out, world, observed, robot.state()); }
  void choose() override { controls.choose(*pipeline, problem); }
  void reload(host::Saved saved) override {
    if (host::readDescription(content).level.empty())
      throw std::invalid_argument("Restore meridian.glb as the level in game.json");
    world.reload(content, saved != host::Saved::values);
    if (saved != host::Saved::values)
      bake(), furnish(), company();
    surfaces();
    if (saved != host::Saved::values)
      restart();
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
    if (dt > 0)
      drive(input, dt, flying);
    // While the rings turn the camera leans back to take them in, unless the player looks about.
    idle = glm::length(input.look) > 0 || glm::length(velocity) > .1f ? 0 : idle + dt;
    const bool show = near() && std::cos(orbit) > .5f && robot.position.z > -8.5f && (act != Act::none || orrery.moving());
    gaze += ((show && idle > .1f ? 1.f : 0.f) - gaze) * std::min(1.f, 1.5f * dt);
    trail(dt);
    std::optional<vec3> event;
    if (orrery.moving())
      event = Orrery::centre;
    for (std::size_t i = 0; i < keepers.size(); ++i)
      rounds[i].update(world.stage, keepers[i], dt, robot.position,
                       event && glm::length(keepers[i].position - Orrery::centre) < 9 ? event : std::nullopt, floorAt);
    // Without a meter the eye still opens on the way into the hall.
    const float z = seen.z, there = glm::smoothstep(4.5f, .5f, z) * glm::smoothstep(-21.f, -17.f, z);
    inside += (there - inside) * (world.view ? 1.f : std::min(1.f, 1.6f * dt));
    orrery.afar = 1 - inside;
    eye += (glm::mix(1.f, glm::mix(7.f, 3.5f, std::min(1.f, orrery.light())), inside) - eye) * std::min(1.f, 1.6f * dt);
    glows();
    animation = world.animate(dt);
  }

  void draw(unsigned w, unsigned h) override {
    auto light = raster::lighting(world);
    const float outdoors = 1 - .66f * inside; // Daylight through the doors must not outshine the hall.
    light.radiance *= outdoors;
    light.exposure *= meridian::headroom * eye; // Used only where no meter runs.
    auto fx = raster::frame(robot.position, controls.motionFilter, controls.output, *pipeline);
    fx.exposure.minimum = -4.7f; // The hall stays darker than the court until the lens is lit.
    fx.exposure.compensation -= .8f * inside * std::min(1.f, orrery.light());
    fx.fog.ambientScale = 1 - .94f * inside; // Mist: the open sky does not light the air of the hall.
    fx.probes = indoors.probes;
    fx.continuousLighting = true; // Daylight and the eye ease every frame. Keep the edges smooth meanwhile.
    const float aspect = float(w) / float(h);
    auto camera = flight.active() ? flight.camera(aspect) : world.levelView(aspect).value_or(follow(aspect));
    if (aspect < .8f)
      camera.fovY = 2 * std::atan(.8f * std::tan(camera.fovY * .5f) / aspect);
    camera.farClip = 900;
    seen = camera.eye;
    const render::ViewInput view{.camera = camera,
                                 .width = w,
                                 .height = h,
                                 .time = time,
                                 // Without rebuilt detail the survey cameras keep their fixed pixels.
                                 .sampling = world.view && !flight.active() && !raster::temporalOnly &&
                                                     raster::level().detail == raster::Scale::off
                                                 ? render::Sampling::single
                                                 : render::Sampling::temporal};
    scenery.update(world.stage, camera, h, outdoors);
    orrery.fewer = host::preset == host::Preset::low;
    // Distant columns and domes may move by this many pixels when they draw simpler versions.
    world.stage.detail(host::preset == host::Preset::high ? 1.f : 1.5f);
    orrery.face(world.stage, camera.eye);
    pipeline->resize(w, h);
    (void)world.stage.sync(*pipeline);
    lights();
    pipeline->setBodyShade(world.stage.bodyShade(camera.eye));
    if (!flight.active() && !world.view)
      prompts(w, h);
    pipeline->setHud(hud.draw(w, h, time, {}, controls.motionFilter, animation, problem, controls.status(*pipeline)));
    observed.draw(*pipeline, view, light, fx, meridian::Sight(world.stage.policy()), raster::level().cascades);
    if (scripted) {
      const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
      const auto eye = pipeline->exposure().value_or(gpu::ExposureReading{});
      std::printf("meridian %u %u %u %.4f %.3f %.3f %d %.5f %.5f %llu %llu\n", tick, w, h, ms, robot.position.x,
                  robot.position.z, int(beacon), eye.ev100, eye.metered, static_cast<unsigned long long>(eye.frame),
                  static_cast<unsigned long long>(pipeline->rasterStorage().total()));
    }
  }

  // Two quiet lines on the paving: the name, and what to do or the key that does it.
  void prompts(unsigned w, unsigned h) {
    const float unit = std::min(float(w) / 400.f, float(h) / 720.f);
    const vec4 warm{1, .80f, .50f, .95f}, white{1, .98f, .94f, .90f};
    hud.text("M E R I D I A N", {34, 640}, 15, warm);
    if (act != Act::none || orrery.moving())
      return;
    if (!near()) {
      hud.text(beacon ? "The lens is lit" : "Find the lens in the hall", {34, 662}, 15, white);
      return;
    }
    hud.rect({34 * unit, 663 * unit, 54 * unit, 22 * unit}, {.02f, .03f, .04f, .62f});
    hud.rect({34 * unit, 684 * unit, 54 * unit, 1.5f * unit}, warm);
    hud.text("SPACE", {42, 665}, 12, warm);
    hud.text(beacon ? "Dim the lens" : "Light the lens", {98, 663}, 15, white);
  }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config &config, const std::filesystem::path &content) {
  return std::make_unique<Meridian>(config, content);
}
