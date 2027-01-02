#pragma once
// Dead zones, response curves and hysteresis as pure functions. They are independent of the rest of the module.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace raysynapse::input {
// Response of a stick.
struct StickShape {
    float inner = .12f; // Dead zone at the centre, as a fraction of the range. Unworn sticks rest up to 5% off centre.
    float outer = .08f; // Dead zone at the edge, as a fraction of the range. Values beyond it count as 1.
    float curve = 1;    // Exponent of the response. 1 is linear, 2 is finer near the centre.
    bool invertX = false, invertY = false;
    bool operator==(const StickShape&) const = default;
};
// Radial dead zone. Keeps the direction and starts at 0 without a step.
[[nodiscard]] inline glm::vec2 shapeStick(glm::vec2 raw, const StickShape& shape = {}) {
    const float length = std::hypot(raw.x, raw.y), span = 1 - shape.inner - shape.outer;
    if (!(length > shape.inner) || !std::isfinite(length))
        return glm::vec2(0);
    const float way = span > 0 ? std::min((length - shape.inner) / span, 1.f) : 1.f;
    const float scale = (shape.curve == 1 ? way : std::pow(way, shape.curve)) / length;
    return {raw.x * scale * (shape.invertX ? -1.f : 1.f), raw.y * scale * (shape.invertY ? -1.f : 1.f)};
}
// The same for a single axis, such as a pedal or a throttle.
[[nodiscard]] inline float shapeAxis(float raw, const StickShape& shape = {}) {
    return shapeStick({raw, 0}, shape).x;
}

// Thresholds with hysteresis for a trigger or a stick used as a button.
struct PressPoints {
    float press = .5f, release = .375f;
    bool operator==(const PressPoints&) const = default;
};
[[nodiscard]] constexpr bool pressedAt(float value, bool was, PressPoints at = {}) {
    return was ? value > at.release : value >= at.press;
}

// Factor on camera rotation while zoomed, which keeps the speed of objects on the screen constant. Both angles are
// fields of view in radians along the same axis.
[[nodiscard]] inline float zoomScale(float now, float usual) {
    return std::tan(now / 2) / std::tan(usual / 2);
}
} // namespace raysynapse::input
