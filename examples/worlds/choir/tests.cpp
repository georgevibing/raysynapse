// SPDX-License-Identifier: MIT
// Checks the loop, the route, the hanging lanterns and the light file of The Drowned Choir without a graphics card.
#include "layout.hpp"
#include "light.hpp"

#include <cstdio>
#include <set>
#include <string>

using namespace choir;

static int failed = 0;
static void check(bool ok, const std::string &what) {
  if (!ok)
    ++failed, std::printf("FAILED %s\n", what.c_str());
}
static float apart(const mat4 &a, const mat4 &b) {
  float most = 0;
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r)
      most = std::max(most, std::abs(a[c][r] - b[c][r]));
  return most;
}

int main() {
  // The end of the loop meets its start.
  const Moment first(0), last(18), cue(9.7);
  check(std::abs(first.height - last.height) < 1e-4f && std::abs(first.charge - last.charge) < 1e-4f && std::abs(first.eclipse - last.eclipse) < 1e-4f, "the planetarium closes");
  check(std::abs(first.toll) < 1e-3f && std::abs(last.toll) < 1e-3f, "no stroke across the seam");
  const auto a = rings(first), b = rings(last);
  for (std::size_t i = 0; i < 3; ++i)
    check(apart(a[i], b[i]) < 1e-3f, "ring " + std::to_string(i) + " closes");
  for (unsigned i = 0; i < lanterns; ++i) {
    check(apart(lanternAt(i, first), lanternAt(i, last)) < 2e-3f, "lantern " + std::to_string(i) + " closes");
    check(std::abs(flicker(first, i) - flicker(last, i)) < 1e-3f, "flame " + std::to_string(i) + " closes");
  }
  // It stands highest when the picture is taken, with its light on.
  check(cue.lift > .999f && cue.charge > .99f && cue.toll > .9f, "the event is at 9.7 s");
  check(first.height < -2 && std::abs(cue.height) < .1f, "it rises out of the water");

  for (const float aspect : {.46f, 1.f, 16 / 9.f, 2.4f}) {
    const auto p = route(0, aspect), q = route(18, aspect);
    check(glm::distance(p.eye, q.eye) < 1e-3f && glm::distance(p.target, q.target) < 1e-3f && std::abs(p.fov - q.fov) < 1e-3f, "the route closes");
    for (float t = 0; t < 18; t += .1f) {
      const auto now = route(t, aspect);
      check(glm::distance(now.eye, route(t + .1f, aspect).eye) < 1.2f, "the route is smooth at " + std::to_string(t));
      check(now.eye.y > .4f, "the camera stays dry at " + std::to_string(t));
      // Every pier is one metre thick.
      for (int k = 0; k <= bays; ++k)
        check(glm::length(vec2(std::abs(now.eye.x) - pierX, now.eye.z - bay * float(k))) > 1.35f, "the camera misses the piers at " + std::to_string(t));
    }
  }
  // Hanging lamps stay clear of the rings, also after the stroke.
  for (float t = 0; t < 18; t += .1f) {
    const Moment m(t);
    for (const auto &l : lamps(m))
      if (l.bakedLamp >= 0)
        check(glm::distance(l.position, orreryPlace + heart + vec3(0, m.height, 0)) > 2.72f * grown + .4f, "a ring hits a lantern at " + std::to_string(t));
  }
  // The guided camera never meets a lantern.
  for (float t = 0; t < 18; t += .1f)
    for (const auto &l : lamps(Moment(t)))
      check(glm::distance(route(t, 16 / 9.f).eye, l.position) > 1.4f, "the camera meets a lantern at " + std::to_string(t));
  // Two lanterns that share a baked channel never light the same place.
  const auto lights = lamps(first);
  for (std::size_t i = 0; i < lights.size(); ++i)
    for (std::size_t j = 0; j < i; ++j)
      if (lights[i].bakedLamp >= 0 && lights[i].bakedLamp == lights[j].bakedLamp)
        check(glm::distance(lights[i].position, lights[j].position) > 1.8f * lights[i].range, "lanterns " + std::to_string(i) + " and " + std::to_string(j) + " share a channel");

  // The light file comes back as it was written, and refuses another arrangement.
  render::Scene scene;
  scene.materials.push_back({.name = "Stone"});
  RoomLight room;
  for (std::uint32_t i = 0; i < 500; ++i) {
    render::Vertex v{};
    v.position = {float(i % 25), float(i / 25), 3}, v.normal = {0, 1, 0};
    scene.vertices.push_back(v), scene.indices.push_back(i);
    room.bounce.push_back(render::bakeLight(vec3(.02f, .3f, 1.5f) * (.1f + float(i) / 100)).bounce);
    room.lamps.push_back({std::uint8_t(i % 16 * 17), 0, 255, 17});
  }
  scene.draws.push_back({.node = 0, .material = 0, .firstIndex = 0, .indexCount = 500});
  room.panorama.assign(RoomLight::wide * RoomLight::high, vec3(.5f, .25f, 2));
  const auto path = std::filesystem::temp_directory_path() / "choir-tests-light.bin";
  room.write(path, scene, 1);
  std::ifstream in(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), {});
  in.close();
  std::filesystem::remove(path);
  const auto bytes = std::as_bytes(std::span(text));
  RoomLight again;
  check(again.read(bytes, scene, 1, 500) && again.lamps == room.lamps, "the light file comes back");
  for (std::size_t i = 0; i < again.bounce.size(); ++i) {
    render::BakedLight was, now;
    was.bounce = room.bounce[i], now.bounce = again.bounce[i];
    const vec3 x = render::bakedBounce(was), y = render::bakedBounce(now);
    check(glm::distance(x, y) < .04f * glm::length(x), "light " + std::to_string(i) + " is right within 4 percent");
  }
  check(glm::distance(again.panorama[9], room.panorama[9]) < .08f, "the panorama comes back");
  materials::validateEnvironment(again.surround);
  std::vector<vec3> seen(room.panorama.size(), again.panorama[9]);
  const auto wanted = materials::bakeEnvironment(RoomLight::wide, RoomLight::high, seen, RoomLight::sharp, 64);
  bool near = again.surround.rgba16f.size() == wanted.rgba16f.size();
  for (std::size_t i = 0; near && i < wanted.rgba16f.size(); ++i)
    near = std::abs(int(again.surround.rgba16f[i]) - int(wanted.rgba16f[i])) <= 2;
  check(near, "the reflections come back");
  check(!again.read(bytes.first(bytes.size() - 1), scene, 1, 500) && !again.read(bytes, scene, 1, 499), "a damaged file is refused");
  scene.vertices[7].position.x += .5f;
  check(!again.read(bytes, scene, 1, 500), "another arrangement is refused");
  if (!failed)
    std::printf("The choir passed\n");
  return failed ? 1 : 0;
}
