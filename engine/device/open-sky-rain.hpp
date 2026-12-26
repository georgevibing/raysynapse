#pragma once
// Constants of the rain and snow below distant clouds. No graphics types in here. See open-sky-rain.slang.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace engine::gpu::detail {
struct RainFrame { // Mirrors RainFrame in open-sky-rain.slang.
    glm::vec4 lean{0}, streaks{0};
};
static_assert(sizeof(RainFrame) == 32);
inline constexpr double rainRepeats = 2048; // Kilometres.

// What it looks like from far away, in the units of a weather report.
struct RainFall {
    glm::vec2 wind{0};      // Metres a second near the ground, along X and Z.
    glm::vec2 windAloft{0}; // The same at the clouds, which move with it.
    float base = 1200;      // Metres from the ground to the clouds.
    float speed = 6.5f;     // Metres a second that it falls: drizzle 3, rain 6, a cloudburst 9, snow 1.
    float humidity = .85f;  // Of the air below the clouds. In dry air rain ends before it reaches the ground. [0, 1].
    float snow = 0;         // Share of it that is snow.
    bool any = true;        // Something falls somewhere. The shaders skip all of it otherwise.
};
// Metres a second that rain falls: strong rain has larger drops. rate: millimetres an hour.
[[nodiscard]] inline float rainSpeed(float rate) { return std::clamp(4 * std::pow(std::max(rate, .1f), .18f), 2.f, 9.5f); }
// seconds: time of the sky. drift: metres that the clouds have moved.
[[nodiscard]] inline RainFrame rainFrame(const RainFall& r, double seconds, glm::dvec2 drift) {
    RainFrame f;
    const double base = std::max(.1, r.base / 1000.), speed = std::max(.3, double(r.speed));
    // The wind changes most close to the ground: rain falls nearly upright and bends below. Where it lands is where the
    // power law of the wind, with an exponent of .16, takes it, and the square of the way is close to its path.
    const glm::dvec2 behind = (glm::dvec2(r.wind) - glm::dvec2(r.windAloft)) / (4 * base * speed);
    // Rain dries up within 1 km times humidity / (1 - humidity).
    const double humidity = std::clamp(double(r.humidity), .05, 1.), dries = (1 - humidity) / humidity;
    const auto wrap = [](double v) { return float(v - rainRepeats * std::floor(v / rainRepeats)); };
    f.lean = {glm::vec2(behind), float(dries), std::clamp(r.snow, 0.f, 1.f)};
    f.streaks = {wrap(drift.x / 1000), wrap(drift.y / 1000), wrap(seconds * speed / 1000), r.any ? 1.f : 0.f};
    return f;
}
} // namespace engine::gpu::detail
