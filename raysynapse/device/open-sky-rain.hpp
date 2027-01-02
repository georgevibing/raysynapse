#pragma once
// Constants of the rain and snow below distant clouds. No graphics types. See open-sky-rain.slang.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace raysynapse::gpu::detail {
struct RainFrame { // Mirrors RainFrame in open-sky-rain.slang.
    glm::vec4 lean{0}, streaks{0};
};
static_assert(sizeof(RainFrame) == 32);
inline constexpr double rainRepeats = 2048; // Period in kilometres.

// Distant precipitation, in meteorological units.
struct RainFall {
    glm::vec2 wind{0};      // Metres a second near the ground, along X and Z.
    glm::vec2 windAloft{0}; // The same at cloud height. The clouds move with it.
    float base = 1200;      // Metres from the ground to the clouds.
    float speed = 6.5f;     // Fall speed in metres a second: drizzle 3, rain 6, heavy rain 9, snow 1.
    float humidity = .85f;  // Relative humidity below the clouds, [0, 1]. In dry air rain evaporates.
    float snow = 0;         // Fraction that falls as snow, in [0, 1].
    bool any = true;        // False skips all precipitation in the shaders.
};
// Fall speed of rain in metres a second, which increases with drop size. rate: millimetres an hour.
[[nodiscard]] inline float rainSpeed(float rate) { return std::clamp(4 * std::pow(std::max(rate, .1f), .18f), 2.f, 9.5f); }
// seconds: time of the sky. drift: metres that the clouds have moved.
[[nodiscard]] inline RainFrame rainFrame(const RainFall& r, double seconds, glm::dvec2 drift) {
    RainFrame f;
    const double base = std::max(.1, r.base / 1000.), speed = std::max(.3, double(r.speed));
    // Wind shear is strongest near the ground: rain falls nearly vertically and bends below. The landing point follows
    // the power-law wind profile with an exponent of .16, and a quadratic approximates the path.
    const glm::dvec2 behind = (glm::dvec2(r.wind) - glm::dvec2(r.windAloft)) / (4 * base * speed);
    // Rain evaporates within 1 km times humidity / (1 - humidity).
    const double humidity = std::clamp(double(r.humidity), .05, 1.), dries = (1 - humidity) / humidity;
    const auto wrap = [](double v) { return float(v - rainRepeats * std::floor(v / rainRepeats)); };
    f.lean = {glm::vec2(behind), float(dries), std::clamp(r.snow, 0.f, 1.f)};
    f.streaks = {wrap(drift.x / 1000), wrap(drift.y / 1000), wrap(seconds * speed / 1000), r.any ? 1.f : 0.f};
    return f;
}
// Value of rainAt() in open-sky-rain.slang close to the eye, where it has no streaks: extinction per kilometre. rate:
// millimetres an hour below the cloud that it comes from. fallen: kilometres from the base of that cloud down to the
// eye.
[[nodiscard]] inline float rainNear(const RainFrame& f, float rate, float fallen) {
    if (f.streaks.w <= 0 || rate <= 0)
        return 0;
    const auto ease = [](float a, float b, float x) { return glm::smoothstep(a, b, x); };
    rate *= rate / (rate + .2f) * ease(0, .55f, 1 - std::max(0.f, fallen) * f.lean.z);
    return glm::mix(.183f * std::pow(rate, .63f), .95f * std::pow(rate, .78f), f.lean.w) * ease(-.3f, .1f, fallen);
}
} // namespace raysynapse::gpu::detail
