// SPDX-License-Identifier: MIT
// The light of Salt Flats, baked from the picture of its sky. It needs no graphics card.
#pragma once
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/materials/sky.hpp>

#include <cmath>
#include <numbers>

namespace flats {
// The sun is a separate light, so the baked light holds the sky without it. Below the car is the
// turntable and not salt. Its dark floor and bright rims are what the paint and the glass reflect.
[[nodiscard]] inline raysynapse::materials::Environment bakeLight(const raysynapse::materials::Panorama &evening) {
  using glm::vec3;
  constexpr float eye = .55f, edge = 3.24f, rim = 2.73f, inner = 1.008f, outer = 1.132f; // Metres, as in author/set.py.
  auto sky = evening.pixels;
  const auto width = evening.width, height = evening.height;
  const auto &picture = evening.pixels;
  for (std::uint32_t y = 0; y < height; ++y) {
    const float up = std::cos((float(y) + .5f) / float(height) * std::numbers::pi_v<float>);
    const float away = up < 0 ? eye * std::sqrt(1 - up * up) / -up : 1e9f; // Where this look meets the table.
    for (std::uint32_t x = 0; x < width; ++x) {
      auto &p = sky[y * width + x];
      const bool bare = (away > rim && away < edge) || (away > inner && away < outer);
      if (bare) // Bare metal shows the sky above.
        p = .58f * picture[(height - 1 - y) * width + x];
      else if (away < edge)
        p *= std::lerp(.04f, .10f, glm::smoothstep(.8f, 3.f, away)); // Darker in the shade of the car.
      p = glm::min(p, vec3(9, 6, 3.6f));
    }
  }
  return raysynapse::materials::bakeEnvironment(width, height, sky, 256, 256);
}
} // namespace flats
