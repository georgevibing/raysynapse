// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <stdexcept>
#include <type_traits>

namespace engine::render {
// Light the caller worked out ahead of time for one vertex or one draw. Your own tool or
// loading code bakes it. The renderer only stores and applies it. See docs/baked-light.md.
struct BakedLight {
    std::uint32_t bounce = 0;                            // R9G9B9E5. Set it with bakeLight().
    std::array<std::uint8_t, 4> lamps{255, 255, 255, 255}; // Open share of each lamp channel.
    float sky = 1;                                       // Share of the ambient and environment light, 0 to 1.
    bool operator==(const BakedLight&) const = default;
};
static_assert(sizeof(BakedLight) == 12 && std::is_standard_layout_v<BakedLight>);

// The largest bounce per channel.
inline constexpr float maxBakedBounce = 65408;

// Pack one value. `bounce` is linear RGB in the units of Lighting::ambient: the radiance a
// white surface shows under the light that arrives after its first hit, before exposure.
// `sky` scales the live ambient and environment light. `lamps` holds, for each channel, the
// share of a light with that lights::Light::bakedLamp that reaches the point, 0 to 1.
// Throws std::invalid_argument for a negative, non-finite or too large value.
[[nodiscard]] inline BakedLight bakeLight(glm::vec3 bounce, float sky = 1, glm::vec4 lamps = glm::vec4(1)) {
    const auto within = [](float v, float most) { return v >= 0 && v <= most; };
    for (int i = 0; i < 3; ++i)
        if (!within(bounce[i], maxBakedBounce))
            throw std::invalid_argument("Baked bounce must lie in [0, 65408]");
    if (!within(sky, 1))
        throw std::invalid_argument("Baked sky share must lie in [0, 1]");
    BakedLight out;
    out.sky = sky;
    for (int i = 0; i < 4; ++i) {
        if (!within(lamps[i], 1))
            throw std::invalid_argument("Baked lamp shares must lie in [0, 1]");
        out.lamps[std::size_t(i)] = static_cast<std::uint8_t>(std::lround(lamps[i] * 255));
    }
    const float peak = std::max({bounce.x, bounce.y, bounce.z});
    if (peak < std::ldexp(1.f, -25)) // Rounds to zero in the smallest exponent.
        return out;
    int exponent = std::max(-16, std::ilogb(peak)) + 1;
    if (std::lround(std::ldexp(peak, 9 - exponent)) == 512) // Rounded up to the next power of two.
        ++exponent;
    for (int i = 0; i < 3; ++i)
        out.bounce |= static_cast<std::uint32_t>(std::lround(std::ldexp(bounce[i], 9 - exponent))) << (9 * i);
    out.bounce |= static_cast<std::uint32_t>(exponent + 15) << 27;
    return out;
}

[[nodiscard]] inline glm::vec3 bakedBounce(const BakedLight& light) {
    const float scale = std::ldexp(1.f, static_cast<int>(light.bounce >> 27) - 24);
    return glm::vec3(light.bounce & 511u, (light.bounce >> 9) & 511u, (light.bounce >> 18) & 511u) * scale;
}

namespace detail {
// Three whole numbers below 2^24, which a float holds exactly on every backend. Raw bits
// could form a NaN on the way through a shader. Read by baked.slang.
[[nodiscard]] inline glm::vec3 packBaked(const BakedLight& light) {
    const auto sky = static_cast<std::uint32_t>(std::lround(std::clamp(light.sky, 0.f, 1.f) * 255));
    return {float(light.bounce & 0xffffffu),
            float(light.bounce >> 24 | sky << 8 | std::uint32_t(light.lamps[0]) << 16),
            float(light.lamps[1] | std::uint32_t(light.lamps[2]) << 8 | std::uint32_t(light.lamps[3]) << 16)};
}
} // namespace detail
} // namespace engine::render
