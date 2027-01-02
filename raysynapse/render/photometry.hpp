#pragma once
#include <glm/glm.hpp>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace raysynapse::render::photometry {
// A manual, ideal on-axis camera. Seconds, f-number and arithmetic ISO.
// Positive compensation brightens the image by one stop per unit.
struct Camera {
    double aperture = 8, seconds = 1. / 125, iso = 100, compensation = 0;

    [[nodiscard]] double ev100() const {
        if (!(aperture > 0 && seconds > 0 && iso > 0) || !std::isfinite(aperture) ||
            !std::isfinite(seconds) || !std::isfinite(iso))
            throw std::invalid_argument("Invalid aperture, shutter time or ISO");
        return 2 * std::log2(aperture) - std::log2(seconds) + std::log2(100.) - std::log2(iso);
    }
    [[nodiscard]] float exposure() const {
        const double gain = std::exp2(compensation - ev100()) / 1.2;
        if (!(gain >= std::numeric_limits<float>::min() && gain <= std::numeric_limits<float>::max()))
            throw std::invalid_argument("Unrepresentable camera exposure");
        return static_cast<float>(gain);
    }
};

// Ratios in linear sRGB. Preserve the achromatic photometric measurement
// after tinting. An RGB intensity already scaled by its author needs no conversion.
inline glm::vec3 tint(float amount, glm::vec3 ratios = glm::vec3(1)) {
    const glm::dvec3 color(ratios);
    const double y = glm::dot(color, glm::dvec3(.2126, .7152, .0722));
    if (!(amount >= 0 && std::isfinite(amount) && y > 0 && std::isfinite(y)) ||
        glm::any(glm::lessThan(ratios, glm::vec3(0))))
        throw std::invalid_argument("Invalid intensity or chromaticity");
    const auto value = color * (amount / y);
    if (glm::any(glm::greaterThan(value, glm::dvec3(std::numeric_limits<float>::max()))))
        throw std::invalid_argument("Photometric RGB overflow");
    return glm::vec3(value);
}

inline float pointCandela(float lumens) {
    if (!(lumens >= 0 && std::isfinite(lumens)))
        throw std::invalid_argument("Invalid luminous flux");
    return lumens / (4 * std::numbers::pi_v<float>);
}

// Constant inner cone with a squared ramp between the outer and inner
// cosines. Integrating over solid angle gives one third of the ramp width.
inline float spotCandela(float lumens, float inner, float outer) {
    if (!(lumens >= 0 && std::isfinite(lumens) && inner >= 0 && inner < outer &&
          outer <= std::numbers::pi_v<float> / 2 && std::cos(inner) > std::cos(outer)))
        throw std::invalid_argument("Invalid flux or unresolved spot cone");
    const double a = std::cos(double(inner)), b = std::cos(double(outer));
    const double result = lumens / (2 * std::numbers::pi * ((1 - a) + (a - b) / 3));
    if (result > std::numeric_limits<float>::max())
        throw std::invalid_argument("Spot intensity overflow");
    return static_cast<float>(result);
}
} // namespace raysynapse::render::photometry
