// SPDX-License-Identifier: MIT
// The instrument in the hall. Each ring hangs in the one outside it, and the lens hangs in the
// innermost. Lighting it turns the rings into line and lets the light through.
#pragma once
#include "scenery.hpp"

#include <array>
#include <string>
#include <utility>

namespace meridian {
class Orrery {
public:
  static constexpr vec3 centre{0, hall + 3.f, -10};
  static constexpr vec3 mark{0, hall, -7.86f};  // Where a caretaker stands to use the lever.
  static constexpr vec3 pivot{0, hall + .69f, -8.46f};
  static constexpr float pull = .95f; // Radians the lever travels.

  void load(stage::Stage &stage, const std::filesystem::path &content) {
    if (stage.loaded(model))
      (void)stage.unload(model);
    auto source = assets::loadScene(host::readFile(content / "models/orrery.pack"), {.sourceName = "orrery.pack"});
    std::vector<std::string> node;
    for (const auto &draw : source.draws)
      node.push_back(source.nodes[draw.node].name);
    model = stage.load(std::move(source), "orrery");
    for (std::size_t p = 0; p < names.size(); ++p) { // One copy for each moving part.
      parts[p] = stage.spawn(model);
      for (std::uint32_t i = 0; i < node.size(); ++i)
        if (node[i] != names[p])
          (void)stage.show(parts[p], i, false);
        else
          draws[p] = i;
      hidden[p] = false;
    }
    for (auto &m : stage.materials(model))
      if (m.name == "Helios")
        helios = m.emissive;
      else if (m.name == "Phosphor")
        phosphor = m.emissive;
  }

  // Called when the lever has moved.
  void set(bool on) { lit = on; }
  [[nodiscard]] bool burning() const { return lit; }
  // 0 dark to 1 fully lit. The lens opens in the last third of the alignment.
  [[nodiscard]] float light() const {
    const float open = glm::smoothstep(.50f, .97f, progress);
    return open * (1 + .35f * flash);
  }
  [[nodiscard]] float aligned() const { return progress; }
  [[nodiscard]] bool moving() const { return progress > 0 && progress < 1; }
  // Where the knob of the lever is now.
  [[nodiscard]] vec3 knob() const {
    return vec3(turn(pivot, lever, vec3(1, 0, 0)) * vec4(pivot + vec3(0, .205f, .095f), 1));
  }

  // Turns the soft cards of light towards the eye, once for each view.
  void face(stage::Stage &stage, vec3 eye) {
    const float glow = light();
    const auto card = [&](std::string_view name, vec3 from, vec3 along, float length, float width) {
      const vec3 side = glm::cross(along, eye - from);
      const float edge = glm::length(side) / std::max(.01f, glm::length(eye - from)); // 0 when it points at the eye.
      const float w = width * glm::smoothstep(.04f, .30f, edge);
      show(stage, name, glow > .002f && w > .01f);
      if (glow <= .002f || w <= .01f)
        return;
      const vec3 x = glm::length(side) > 1e-4f ? glm::normalize(side) : vec3(1, 0, 0);
      put(stage, name, mat4(vec4(x * w, 0), vec4(along * length, 0), vec4(glm::cross(x, along), 0), vec4(from, 1)));
    };
    for (int i = 0; i < 9; ++i) { // One broad beam to the court and eight that sweep round it.
      if (i % 2 && fewer) {
        show(stage, "Ray" + std::to_string(i), false);
        continue;
      }
      const float a = glm::two_pi<float>() * float(i) / 8 + .10f * orbit, spread = i % 2 ? .62f : .40f;
      const vec3 way = i == 8 ? vec3(0, -.05f, 1) : vec3(spread * std::cos(a), spread * std::sin(a), 1);
      card("Ray" + std::to_string(i), centre + (i == 8 ? vec3(0, 0, .3f) : vec3(.55f * way.x / spread, .55f * way.y / spread, .3f)),
           glm::normalize(way), i == 8 ? 9.f : i % 2 ? 4.2f : 5.6f, i == 8 ? 2.1f : .85f);
    }
    const vec3 back = glm::normalize(eye - centre), x = glm::normalize(glm::cross(vec3(0, 1, 0), back));
    const float size = 4.6f;
    show(stage, "Glare", glow > .002f), show(stage, "Caustic", glow > .002f);
    put(stage, "Glare", mat4(vec4(x * size, 0), vec4(glm::cross(back, x) * size, 0), vec4(back, 0), vec4(centre + .45f * back, 1)));
    for (auto &m : stage.materials(model))
      if (m.name == "Haze")
        m.unlit = true, m.base = vec4(vec3(0), std::min(1.f, .16f * glow)), m.emissive = vec3(.42f, .29f, .155f);
      else if (m.name == "Caustic")
        m.unlit = true, m.base = vec4(vec3(0), std::min(1.f, .30f * glow)), m.emissive = vec3(.30f, .19f, .09f);
  }

  // hand: how far a caretaker has pulled the lever, 0 to 1. Without one the lever moves itself.
  void update(stage::Stage &stage, float dt, float time, std::optional<float> hand) {
    const float want = hand ? *hand * pull : lit ? pull : 0;
    lever = hand ? want : lever + std::clamp(want - lever, -2.6f * dt, 2.6f * dt);
    const float before = progress;
    progress = std::clamp(progress + (lit ? dt / 3.6f : -dt / 3.0f), 0.f, 1.f);
    flash = progress >= 1 && before < 1 ? 1 : flash * std::exp(-2.6f * dt);
    // Slow at both ends, so that heavy rings start and stop softly.
    const float e = progress * progress * progress * (progress * (progress * 6 - 15) + 10);
    const float rest = 1 - e, tau = glm::two_pi<float>();
    const float doze = .035f * std::sin(time * .5f), wake = e * .5f * std::sin(time * .42f);
    gears += dt * (.16f * e + 7.f * std::abs(progress - before) / std::max(dt, 1e-4f));
    orbit += dt * (.10f + .34f * e);
    const vec3 X(1, 0, 0), Y(0, 1, 0);
    const mat4 outer = turn(centre, rest * .30f + tau * e, X);
    const mat4 middle = outer * turn(centre, rest * (-.44f + doze) - tau * e, Y);
    const mat4 inner = middle * turn(centre, rest * -.46f + 2 * tau * e, X);
    const mat4 cell = inner * turn(centre, rest * .30f - .05f * wake, Y);
    put(stage, "RingOuter", outer), put(stage, "RingMiddle", middle), put(stage, "RingInner", inner);
    put(stage, "Cell", cell), put(stage, "Lens", cell);
    put(stage, "Halo", turn(centre, .30f * orbit, vec3(0, 0, 1)));
    for (int i = 0; i < 3; ++i)
      put(stage, "Planet" + std::to_string(i), turn(centre, orbit * (1.9f - .5f * float(i)) + 2.2f * float(i), Y));
    put(stage, "GearMain", turn(centre, gears * .25f, Y));
    put(stage, "GearLeft", turn({-1.03f, 0, -9.86f}, -gears, Y));
    put(stage, "GearRight", turn({1.03f, 0, -10.14f}, -gears + .26f, Y));
    put(stage, "Lever", turn(pivot, lever, X));
    const float glow = light();
    for (auto &m : stage.materials(model)) {
      if (m.name == "Helios")
        m.emissive = helios + glow * vec3(26, 16, 7);
      else if (m.name == "Phosphor")
        m.emissive = phosphor * (.55f + 1.5f * glow + .7f * (1 - std::abs(2 * progress - 1)));
      else if (m.name == "Crystal")
        m.emissive = glm::mix(vec3(.10f, .17f, .20f), vec3(1.6f, 2.7f, 3.2f), afar) * (1 - std::min(1.f, glow)) + glow * vec3(9, 5.2f, 2.1f);
      else if (m.name == "Marker")
        m.emissive = invite * (.75f + .25f * std::sin(time * 2.6f)) * vec3(.60f, .27f, .065f) + vec3(.016f, .008f, .002f);
    }
  }
  float afar = 0;   // 1 for a visitor out in the sun, whose eye needs a brighter glass.
  float invite = 0; // Glow of the place to stand, 0 to 1.
  bool fewer = false; // Half of the beams, for a small graphics chip.
  [[nodiscard]] stage::Model body() const { return model; }

private:
  static mat4 turn(vec3 about, float angle, vec3 axis) {
    return glm::translate(mat4(1), about) * glm::rotate(mat4(1), angle, axis) * glm::translate(mat4(1), -about);
  }
  void show(stage::Stage &stage, std::string_view name, bool on) {
    const auto p = std::size_t(std::ranges::find(names, name) - names.begin());
    if (std::exchange(hidden[p], !on) != !on)
      (void)stage.show(parts[p], draws[p], on);
  }
  void put(stage::Stage &stage, std::string_view name, const mat4 &at) {
    (void)stage.move(parts[std::size_t(std::ranges::find(names, name) - names.begin())], at);
  }
  static constexpr std::array<std::string_view, 26> names{
      "Base",    "Stand",   "Lever",    "RingOuter", "RingMiddle", "RingInner", "Cell", "Lens", "Halo",
      "Planet0", "Planet1", "Planet2",  "GearMain",  "GearLeft",   "GearRight",
      "Ray0",    "Ray1",    "Ray2",     "Ray3",      "Ray4",       "Ray5",      "Ray6", "Ray7", "Ray8", "Glare",
      "Caustic"};
  std::array<stage::Object, names.size()> parts;
  std::array<std::uint32_t, names.size()> draws{}; // The draw that shows each part. Cards have one.
  std::array<bool, names.size()> hidden{};
  stage::Model model;
  vec3 helios{0}, phosphor{0};
  bool lit = false;
  float progress = 0, lever = 0, flash = 0, gears = 0, orbit = 0;
};
} // namespace meridian
