// SPDX-License-Identifier: MIT
// Checks the loop, the eclipse and the route of Heliopause without a graphics card.
#include "timeline.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace heliopause;

static int failed = 0;
static void check(bool ok, const std::string &what) {
  if (!ok)
    ++failed, std::printf("FAILED %s\n", what.c_str());
}
static bool near(float a, float b, float by) { return std::abs(a - b) <= by; }

int main() {
  // The end of the loop meets its start, in place and in pace.
  const Beat first = beat(0), last = beat(loop - 1e-3), again = beat(loop);
  check(again.t == 0, "t = 18 is t = 0");
  check(near(first.apart, last.apart, 2e-3f), "the disc is back where it began");
  check(near(first.charge, last.charge, 1e-4f) && near(first.total, last.total, 1e-4f) && near(first.burst, last.burst, 1e-3f), "power and light close");
  check(near(first.sun.y, last.sun.y, 1e-4f) && near(first.sunRadius, last.sunRadius, 1e-5f), "the sun closes");
  check(near(last.drive - first.drive, pi / 2, 1e-3f), "the drive makes a quarter turn, six of its sectors");
  check(first.swell == 0 && last.swell == 0, "no dust wave across the seam");
  for (const float aspect : {.46f, 1.f, 16 / 9.f, 2.4f}) {
    const auto a = route(0, aspect), b = route(loop, aspect);
    check(glm::distance(a.eye, b.eye) < 1e-3f && glm::distance(a.target, b.target) < 1e-3f && near(a.fov, b.fov, 1e-3f), "the route closes");
    // The camera never jumps.
    for (float t = 0; t < loop; t += .1f)
      check(glm::distance(route(t, aspect).eye, route(t + .1f, aspect).eye) < 1.6f, "the route is smooth at " + std::to_string(t));
  }
  // At the peak the disc covers the sun, in the middle of the ring as the route sees it.
  const Beat peak = beat(8.6);
  check(std::abs(peak.apart) < .02f && peak.moonRadius > peak.sunRadius, "the disc covers the sun at 8.6 s");
  check(peak.total > .99f && peak.charge > .99f, "the land is dark and the rail glows at 8.6 s");
  const auto pose = route(8.6, 16 / 9.f);
  const vec3 hit = pose.eye + peak.sun * (-pose.eye.z / peak.sun.z);
  check(glm::length(vec2(hit) - vec2(gate)) < .6f, "the sun stands in the middle of the ring at 8.6 s, off by " + std::to_string(glm::length(vec2(hit) - vec2(gate))));
  // In the first picture the sun is inside the ring as well and only touched by the disc.
  const auto start = route(0, 16 / 9.f);
  const vec3 through = start.eye + first.sun * (-start.eye.z / first.sun.z);
  check(glm::length(vec2(through) - vec2(gate)) < 3, "the sun is inside the ring at time 0");
  check(first.apart > 1.2f && first.apart < 2, "the disc touches the sun at time 0");
  // The disc never passes over the sun a second time.
  int covers = 0;
  bool in = false;
  for (float t = 0; t < loop; t += .01f) {
    const bool now = std::abs(beat(t).apart) < .04f;
    covers += now && !in;
    in = now;
  }
  check(covers == 1, "one eclipse in a loop");
  // The way is open only while the disc covers the sun, and shut at both ends of the loop.
  check(beat(7.9).open == 0 && beat(8.61).open > .999f && beat(13).open > .999f && beat(13.61).open == 0, "the way opens at 8 s and has closed at 13.6 s");
  check(first.open == 0 && last.open == 0 && first.cold == 0 && last.cold == 0, "the evening is warm at both ends of the loop");
  for (float t = 0; t < loop; t += .01f)
    check(beat(t).open == 0 || std::abs(beat(t).apart) < .06f, "the disc covers the sun while the way is open");
  // The dust wave only runs outwards.
  for (float t = 8.2f; t < 17.8f; t += .1f)
    check(beat(t + .1f).wave > beat(t).wave || (t < 13.45f && t > 13.25f), "the dust waves run outwards");
  check(beat(13.399).swell < .01f, "the first dust wave has gone when the second starts");
  bool refused = false;
  try {
    (void)shot(0, 1.5f, "nowhere");
  } catch (const std::invalid_argument &) {
    refused = true;
  }
  check(refused, "an unknown camera is refused");
  std::printf(failed ? "%d checks failed\n" : "heliopause: all checks passed\n", failed);
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
