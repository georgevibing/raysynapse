// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <array>
#include <bit>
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

// Which side the light of one draw comes from, in world space. A surface with the unit normal
// n receives BakedLight::bounce times 1 + dot(bounce, n), and the share BakedLight::sky times
// 1 + dot(sky, n), never below 0. Zero lights every side alike. Each component is kept within
// -1.5 and 1.5 in steps of about 0.05.
struct BakedLean {
    glm::vec3 bounce{0}, sky{0};
    bool operator==(const BakedLean&) const = default;
};
inline constexpr float maxBakedLean = 1.5f;

struct BakedSides {
    BakedLight light;
    BakedLean lean;
};
// The value of a place from six readings, taken on small white surfaces that face +x, -x, +y,
// -y, +z and -z. `bounce` and `sky` mean the same as in bakeLight. Blend the readings of
// neighbouring places first, then call this. Throws std::invalid_argument like bakeLight.
[[nodiscard]] inline BakedSides bakeSides(const std::array<glm::vec3, 6>& bounce, const std::array<float, 6>& sky,
                                          glm::vec4 lamps = glm::vec4(1)) {
    glm::vec3 all(0), side(0), open(0);
    float share = 0;
    const glm::vec3 luminance(.2126f, .7152f, .0722f);
    for (int i = 0; i < 6; ++i) {
        (void)bakeLight(bounce[std::size_t(i)], sky[std::size_t(i)]); // Refuses a reading out of range.
        const float sign = i % 2 ? -.5f : .5f;
        all += bounce[std::size_t(i)] / 6.f;
        share += sky[std::size_t(i)] / 6;
        side[i / 2] += sign * glm::dot(bounce[std::size_t(i)], luminance);
        open[i / 2] += sign * sky[std::size_t(i)];
    }
    const auto lean = [](glm::vec3 slope, float mean) {
        return mean > 0 ? glm::clamp(slope / mean, -maxBakedLean, maxBakedLean) : glm::vec3(0);
    };
    return {bakeLight(all, std::min(share, 1.f), lamps), {lean(side, glm::dot(all, luminance)), lean(open, share)}};
}

namespace detail {
// 31 bits as a float that is never zero, subnormal, infinite or NaN, so it passes through a
// buffer and a shader unchanged on every backend. Read by baked.slang.
[[nodiscard]] inline float bakedWord(std::uint32_t bits) {
    return std::bit_cast<float>((bits & 0x7fffffu) | (((bits >> 23) & 127u) + 1u) << 23 | (bits >> 30) << 31);
}
// Six bits a component, 31 for zero. A value that is not a number counts as zero.
[[nodiscard]] inline std::uint32_t packLean(glm::vec3 lean) {
    std::uint32_t bits = 0;
    for (int i = 0; i < 3; ++i) {
        const float v = std::isnan(lean[i]) ? 0.f : std::clamp(lean[i] / maxBakedLean, -1.f, 1.f);
        bits |= static_cast<std::uint32_t>(v * 31 + 31.5f) << (6 * i);
    }
    return bits;
}
// The value of one draw in the three spare words of its normal matrix: the bounce as
// R7G7B7E5, seven bits of sky, six for each lamp and 36 for the lean.
[[nodiscard]] inline glm::vec3 packBaked(const BakedLight& light, const BakedLean& lean = {}) {
    std::uint32_t exponent = light.bounce >> 27, bounce = 0;
    const auto channel = [&](int i) { return (light.bounce >> (9 * i)) & 511u; };
    if (exponent < 31 && std::max({channel(0), channel(1), channel(2)}) >= 510) { // Would round up to 128.
        ++exponent;
        for (int i = 0; i < 3; ++i)
            bounce |= (channel(i) + 4) / 8 << (7 * i);
    } else
        for (int i = 0; i < 3; ++i)
            bounce |= std::min((channel(i) + 2) / 4, 127u) << (7 * i);
    std::uint32_t shares =
        static_cast<std::uint32_t>((std::isnan(light.sky) ? 0.f : std::clamp(light.sky, 0.f, 1.f)) * 127 + .5f);
    for (int i = 0; i < 4; ++i)
        shares |= (std::uint32_t(light.lamps[std::size_t(i)]) * 63u + 127u) / 255u << (7 + 6 * i);
    const auto toBounce = packLean(lean.bounce), toSky = packLean(lean.sky);
    return {bakedWord(bounce | exponent << 21 | (toBounce >> 13) << 26), bakedWord(shares),
            bakedWord(toSky | (toBounce & 0x1fffu) << 18)};
}
} // namespace detail
} // namespace engine::render
