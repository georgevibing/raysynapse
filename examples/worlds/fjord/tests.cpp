// SPDX-License-Identifier: MIT
// Checks the loop, the physics of the leap and the route of Blue Meridian without a graphics card.
#include "light.hpp"
#include "timeline.hpp"

#include <cstdio>
#include <string>

using namespace meridian;

static int failed = 0;
static void check(bool ok, const std::string &what) {
  if (!ok)
    ++failed, std::printf("FAILED %s\n", what.c_str());
}
static bool near(float a, float b, float by) { return std::abs(a - b) <= by; }
// The tip of the jaw and the middle of the body.
static vec3 nose(float t) { return vec3(whale(t).place() * vec4(6.2f, 0, 0, 1)); }
static vec3 middle(float t) { return vec3(whale(t).place() * vec4(-.6f, 0, 0, 1)); }

int main() {
  // The baked light comes back as it was, apart from the bits that light.hpp drops.
  {
    baked::Tile tile{64, std::vector<std::uint16_t>(3 * 64 * 64)};
    for (unsigned i = 0; i < tile.points.size(); ++i)
      tile.points[i] = std::uint16_t((i * 7919u % 0x7c00u) >> baked::dropped << baked::dropped);
    std::vector<std::byte> file;
    baked::write(tile, file);
    check(file.size() == 6 * 64 * 64 && baked::read(file, 64).points == tile.points, "a tile of the baked light survives the file");
  }
  // The end of the loop meets its start, in place and in pace.
  check(glm::distance(nose(0), nose(loop)) < 1e-4f, "the whale is back where it began");
  check(glm::distance((nose(.01f) - nose(0)) / .01f, (nose(loop) - nose(loop - .01f)) / .01f) < .2f, "the whale keeps its pace over the seam");
  for (const float aspect : {.46f, 1.f, 16 / 9.f, 2.4f}) {
    const auto a = route(0, aspect), b = route(loop, aspect);
    check(glm::distance(a.eye, b.eye) < 1e-3f && glm::distance(a.target, b.target) < 1e-3f && near(a.fov, b.fov, 1e-3f), "the route closes");
    for (float t = 0; t < loop; t += .05f) {
      const auto p = route(t, aspect);
      check(glm::distance(p.eye, route(t + .05f, aspect).eye) < .25f, "the route is smooth at " + std::to_string(t));
      check(p.eye.y > .8f, "the camera stays above the water at " + std::to_string(t));
    }
  }
  // The whale never jumps. 12 m/s is far above anything a humpback does.
  for (float t = 0; t < loop; t += .02f)
    check(glm::distance(nose(t), nose(t + .02f)) < .02f * 12 + .02f, "the whale moves smoothly at " + std::to_string(t));

  // The leap. Segre et al. 2020, eLife 9:e51760: humpbacks leave the water with 1.1 to 8.9 m/s at 14 to 82 degrees.
  const float exit = Leap::exit;
  const vec3 leaves = (nose(exit + .10f) - nose(exit)) / .10f;
  check(glm::length(leaves) > 7 && glm::length(leaves) < 8.9f, "exit speed " + std::to_string(glm::length(leaves)) + " m/s");
  const float pitch = whale(exit).pitch * 360 / tau;
  check(pitch > 40 && pitch < 82, "exit angle " + std::to_string(pitch) + " degrees");
  check(nose(exit - .15f).y < 0 && nose(exit + .15f).y > 0, "the jaw breaks the surface at 6.62 s, height " + std::to_string(nose(exit).y));
  // The top of the leap is the beat of the page.
  float top = 0, when = 0;
  for (float t = 6; t < 11; t += .01f)
    if (nose(t).y > top)
      top = nose(t).y, when = t;
  check(near(when, 8.35f, .5f), "the highest point is at " + std::to_string(when) + " s");
  check(top > 5 && top < 9, "the jaw rises " + std::to_string(top) + " m");
  // More than 40 percent of the body out of the water makes it a full breach.
  int out = 0;
  for (int i = 0; i < 100; ++i)
    out += (whale(8.35f).place() * vec4(6.2f - 14 * (float(i) + .5f) / 100, 0, 0, 1)).y > 0;
  check(out > 40 && out < 90, std::to_string(out) + " percent of the body are out of the water at 8.35 s");
  // It falls no faster than gravity allows.
  for (float t = Leap::top; t < Leap::slap; t += .05f) {
    const float down = (middle(t + .02f).y - 2 * middle(t).y + middle(t - .02f).y) / (.02f * .02f);
    check(down > -14, "it falls with " + std::to_string(-down) + " m/s2 at " + std::to_string(t));
  }
  check(nose(Leap::slap).y < 2.2f, "the head is down at the slap, " + std::to_string(nose(Leap::slap).y));
  // Later the back shows for the blow, and the tail stands at time zero.
  check(whale(14).at.y > -1.2f && whale(14).at.y < 0, "the back is at the surface for the blow");
  const vec3 fluke = vec3(whale(0).place() * vec4(-7.6f, 0, 0, 1));
  check(fluke.y > 1.2f && fluke.y < 3, "the tail stands " + std::to_string(fluke.y) + " m above the water at time zero");
  std::printf(failed ? "%d checks failed\n" : "Blue Meridian: all checks passed\n", failed);
  return failed != 0;
}
