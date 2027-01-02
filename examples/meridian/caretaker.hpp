// SPDX-License-Identifier: MIT
// A caretaker robot on two wheels. Clips give it life, and the ground it covers turns its wheels.
// It leans to start, stop and turn. Its head and antenna follow late and settle.
#pragma once
#include "host/world.hpp"

#include <raysynapse/animation/graph.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace meridian {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::mat4, glm::quat;

// A value that follows its target like a weight on a spring. damp 1 settles without a swing.
struct Spring {
  float at = 0, speed = 0;
  float follow(float target, float stiffness, float damp, float dt) {
    const int steps = std::clamp(int(std::ceil(dt * stiffness * 4)), 1, 16);
    for (int i = 0; i < steps; ++i) {
      speed += (stiffness * stiffness * (target - at) - 2 * damp * stiffness * speed) * dt / float(steps);
      at += speed * dt / float(steps);
    }
    return at;
  }
};

class Caretaker {
public:
  struct Wish {
    float speed = 0;                 // Metres a second along its front.
    float turn = 0;                  // Radians a second, left is positive.
    bool work = false;               // Play the clip of its job.
    vec3 look{0};                    // A place in the world its head turns to.
    float interest = 0;              // How much, 0 to 1.
    vec3 hand{0};                    // Where the right hand goes, in the world.
    float reach = 0;                 // How much, 0 to 1.
    float bow = 0;                   // Extra lean forward, in radians.
  };
  stage::Object body;
  vec3 position{0};
  float heading = 0;

  // tool: the materials this copy carries, for example "Handle". The others stay hidden.
  void load(stage::Stage &stage, std::span<const std::byte> pack, std::string name, std::string job,
            std::vector<std::string_view> tools) {
    model_ = stage.load(pack, std::move(name));
    adopt(stage, model_, stage.spawn(model_), std::move(job), std::move(tools));
  }
  // Use a robot that is already on the stage.
  void adopt(stage::Stage &stage, stage::Model model, stage::Object object, std::string job,
             std::vector<std::string_view> tools) {
    model_ = model, body = object, job_ = std::move(job);
    for (auto &m : stage.materials(model_))
      for (const std::string_view tool : {"Handle", "Bristle", "Ferrule", "Cloth"})
        if (m.name == tool && std::ranges::find(tools, tool) == tools.end())
          m.cutoff = 1, m.base.a = 0; // Hidden: every texel fails the cutout.
    build(stage);
  }
  [[nodiscard]] stage::Model model() const { return model_; }
  void unload(stage::Stage &stage) {
    animator.reset(), graph.reset();
    (void)stage.unload(model_);
  }
  void paint(stage::Stage &stage, std::string_view material, vec3 colour) {
    if (auto *m = stage.material(model_, material))
      m->base = glm::vec4(colour, 1);
  }
  [[nodiscard]] mat4 placed() const {
    return glm::translate(mat4(1), position) * glm::rotate(mat4(1), heading, vec3(0, 1, 0));
  }
  [[nodiscard]] std::string_view state() const {
    return animator ? graph->stateName(0, animator->state(0)) : std::string_view{};
  }

  // Pose it for this frame and put it in its place. It balances, so it stays upright on a ramp.
  void pose(stage::Stage &stage, float dt, const Wish &wish) {
    const auto at = placed();
    (void)stage.move(body, at);
    auto *player = stage.player(body);
    if (!player || !animator || dt <= 0)
      return;
    const float accel = std::clamp((wish.speed - lastSpeed) / dt, -9.f, 9.f);
    lastSpeed = wish.speed;
    left += (wish.speed - wish.turn * track) * dt / radius;
    right += (wish.speed + wish.turn * track) * dt / radius;
    left = std::remainder(left, glm::two_pi<float>()), right = std::remainder(right, glm::two_pi<float>());
    pace += (std::abs(wish.speed) / 1.2f - pace) * std::min(1.f, 7 * dt);
    animator->set("speed", std::clamp(pace, 0.f, 1.f));
    animator->set("turning", std::abs(wish.turn));
    animator->set("work", wish.work ? 1.f : 0.f);
    if (!animator->update(dt))
      return;
    (void)animator->apply(*player);

    const float push = lean.follow(std::clamp(accel * .034f, -.24f, .24f) + wish.bow, 8.5f, .62f, dt);
    const float tilt = bank.follow(std::clamp(-wish.turn * (.045f + .085f * std::abs(wish.speed)), -.17f, .17f), 7.5f, .6f, dt);
    const float nod = head.follow(-.55f * push, 13, .30f, dt);
    const float lead = glance.follow(std::clamp(wish.turn * .16f, -.42f, .42f), 9, .5f, dt);
    const float whip = rod.follow(std::clamp(-accel * .05f - lean.speed * .10f, -.5f, .5f), 23, .11f, dt);
    const float sway = side.follow(std::clamp(wish.turn * .10f, -.3f, .3f), 21, .12f, dt);
    std::vector<animation::Transform> locals(player->locals().begin(), player->locals().end());
    const auto add = [&](int bone, quat q) {
      if (bone >= 0)
        locals[std::size_t(bone)].rotation = glm::normalize(locals[std::size_t(bone)].rotation * q);
    };
    const auto about = [](float angle, vec3 axis) { return glm::angleAxis(angle, axis); };
    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);
    add(torso, about(push, X) * about(tilt, Z));
    add(neck, about(lead, Y) * about(nod, X) * about(-.5f * tilt, Z));
    add(antenna, about(whip, X) * about(sway, Z));
    if (wheelL >= 0 && wheelR >= 0) {
      locals[std::size_t(wheelL)].rotation = about(left, X);
      locals[std::size_t(wheelR)].rotation = about(right, X);
    }
    (void)player->drive(locals);
    const auto inverse = glm::inverse(at);
    interest += (wish.interest - interest) * std::min(1.f, 4 * dt);
    if (interest > .01f && neck >= 0)
      (void)player->aim(neck, Z, vec3(inverse * glm::vec4(wish.look, 1)), 1.05f, interest);
    if (wish.reach > .001f && arm >= 0 && elbow >= 0 && hand >= 0) {
      const float w = glm::smoothstep(0.f, 1.f, wish.reach);
      (void)player->reach(arm, elbow, hand, vec3(inverse * glm::vec4(wish.hand, 1)), vec3(-1.4f, .2f, -.6f), w);
      (void)player->rotate(hand, about(.70f, X), w); // Fingers over the knob.
      if (fingers >= 0)
        (void)player->rotate(fingers, about(.75f, Z), w);
    }
    // Stage::update poses the skin from the driven pose, so hand it the finished one.
    locals.assign(player->locals().begin(), player->locals().end());
    (void)player->drive(locals);
  }

private:
  static constexpr float radius = .213f, track = .295f;

  void build(stage::Stage &stage) {
    namespace g = animation::graph;
    const auto *rig = stage.rig(model_);
    if (!rig)
      throw std::runtime_error("models/keeper.glb has no skeleton. Run keeper.py again.");
    g::Description d;
    d.parameters = {{"speed"}, {"turning"}, {"work"}};
    d.layers = {{"body",
                 {{"move", "", {{"Idle", {0, 0}}, {"Walk", {1, 0}}}, "speed"},
                  {"turn", "Turn"},
                  {"work", job_.empty() ? "Idle" : job_}},
                 {{"move", "turn", {{"turning", g::Is::greater, .4f}, {"speed", g::Is::less, .08f}}, .25f},
                  {"turn", "move", {{"speed", g::Is::atLeast, .08f}}, .2f, -1, g::Ease::smooth, 1},
                  {"turn", "move", {{"turning", g::Is::atMost, .4f}}, .35f},
                  {"move", "work", {{"work", g::Is::greater, .5f}}, .6f, -1, g::Ease::smooth, 2},
                  {"turn", "work", {{"work", g::Is::greater, .5f}}, .6f, -1, g::Ease::smooth, 2},
                  {"work", "move", {{"work", g::Is::less, .5f}}, .5f}}}};
    animator.reset();
    graph = std::make_unique<animation::Graph>(*rig, d);
    animator.emplace(*graph);
    torso = rig->bone("Torso"), neck = rig->bone("HeadJoint"), antenna = rig->bone("Antenna");
    wheelL = rig->bone("WheelL"), wheelR = rig->bone("WheelR");
    arm = rig->bone("ArmR"), elbow = rig->bone("ElbowR"), hand = rig->bone("HandR"), fingers = rig->bone("FingersR");
  }

  stage::Model model_;
  std::string job_;
  std::unique_ptr<animation::Graph> graph;
  std::optional<animation::Animator> animator;
  Spring lean, bank, head, glance, rod, side;
  float left = 0, right = 0, lastSpeed = 0, pace = 0, interest = 0;
  int torso = -1, neck = -1, antenna = -1, wheelL = -1, wheelR = -1, arm = -1, elbow = -1, hand = -1, fingers = -1;
};

// A keeper goes round a few places and works at each one.
class Rounds {
public:
  struct Stop {
    vec2 at;
    float heading, seconds;
  };
  Rounds() = default;
  Rounds(std::vector<Stop> places) : stops(std::move(places)) {}

  // watch: the visitor. pause: something worth looking at happens there.
  void update(stage::Stage &stage, Caretaker &robot, float dt, vec3 visitor, std::optional<vec3> pause,
              float (*floor)(float)) {
    if (stops.empty())
      return;
    const auto &stop = stops[next];
    const vec2 here(robot.position.x, robot.position.z), way = stop.at - here;
    const vec2 ahead(std::sin(robot.heading), std::cos(robot.heading));
    const float far = glm::length(way);
    float aim = stop.heading, want = 0;
    bool work = false;
    if (!working && far > .06f) {
      aim = std::atan2(way.x, way.y);
      const float off = std::remainder(aim - robot.heading, glm::two_pi<float>());
      if (std::abs(off) < .25f)
        want = std::min(.62f, 1.3f * far + .05f);
      const vec2 gap = vec2(visitor.x, visitor.z) - here; // Wait for a visitor in the way.
      if (glm::length(gap) < 1.25f && glm::dot(gap, ahead) > 0)
        want = 0;
    } else {
      working = true;
      if (std::abs(std::remainder(aim - robot.heading, glm::two_pi<float>())) < .04f) {
        work = !pause;
        clock += dt;
        if (clock > stop.seconds)
          clock = 0, working = false, next = (next + 1) % stops.size();
      }
    }
    speed += std::clamp(want - speed, -1.4f * dt, .8f * dt);
    const float off = std::remainder(aim - robot.heading, glm::two_pi<float>());
    const float wanted = std::clamp(off * 3.2f, -1.7f, 1.7f);
    spin += std::clamp(wanted - spin, -5 * dt, 5 * dt);
    robot.heading += spin * dt;
    robot.position += vec3(std::sin(robot.heading), 0, std::cos(robot.heading)) * speed * dt;
    robot.position.y = floor(robot.position.z);
    Caretaker::Wish wish{.speed = speed, .turn = spin, .work = work && working};
    const float gap = glm::length(visitor - robot.position);
    if (pause)
      wish.look = *pause, wish.interest = 1;
    else if (gap < 3.2f)
      wish.look = visitor + vec3(0, 1.15f, 0), wish.interest = glm::smoothstep(3.2f, 2.2f, gap);
    robot.pose(stage, dt, wish);
  }

private:
  std::vector<Stop> stops;
  std::size_t next = 0;
  bool working = false;
  float clock = 0, speed = 0, spin = 0;
};
} // namespace meridian
