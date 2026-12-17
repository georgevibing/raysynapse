#pragma once

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>
#include <cmath>
#include <numbers>
#include <optional>

namespace engine::render {
struct Ray {
    glm::vec3 origin, direction;
    float distance;
};

// A right-handed view with a [0,1] depth range. The host chooses the pose,
// vertical field of view (radians), width/height ratio and clipping depths.
struct Perspective {
    glm::vec3 eye, forward; // unit direction
    float fovY, aspect, nearClip, farClip;
    glm::vec3 up{0, 1, 0};

    [[nodiscard]] glm::mat4 view() const { return glm::lookAtRH(eye, eye + forward, up); }
    [[nodiscard]] glm::mat4 projection() const {
        return glm::perspectiveRH_ZO(fovY, aspect, nearClip, farClip);
    }

    // Top-left normalized coordinates. Use the unjittered lens so a stationary
    // cursor keeps the same ray as temporal samples move across a pixel.
    [[nodiscard]] std::optional<Ray> ray(float u, float v) const {
        if (!(u >= 0 && u <= 1 && v >= 0 && v <= 1 && aspect > 0 && std::isfinite(aspect) && fovY > 0 &&
              fovY < std::numbers::pi_v<float> && nearClip > 0 && farClip > nearClip))
            return std::nullopt;
        const auto side = glm::cross(forward, up);
        if (!(glm::dot(side, side) > 0))
            return std::nullopt;
        const auto right = glm::normalize(side);
        const auto vertical = glm::cross(right, forward);
        const auto halfHeight = std::tan(fovY * .5f);
        const auto delta =
            forward + right * ((2 * u - 1) * halfHeight * aspect) + vertical * ((1 - 2 * v) * halfHeight);
        // Clip planes measure forward depth. Off-axis rays travel farther.
        const auto length = glm::length(delta);
        const auto distance = (farClip - nearClip) * length;
        if (!std::isfinite(distance) || distance <= 0)
            return std::nullopt;
        return Ray{eye + delta * nearClip, delta / length, distance};
    }
};

// One-based Halton sample in pixel units, centred on the pixel.
[[nodiscard]] inline glm::vec2 haltonJitter(unsigned sample) {
    auto radical = [sample](unsigned base) {
        float a = 0, power = 1;
        for (unsigned n = sample; n > 0; n /= base) {
            power /= static_cast<float>(base);
            a += power * static_cast<float>(n % base);
        }
        return a - .5f;
    };
    return {radical(2), radical(3)};
}
} // namespace engine::render
