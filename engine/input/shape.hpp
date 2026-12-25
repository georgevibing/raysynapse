#pragma once
// The feel of sticks, triggers and cameras as plain functions. They take numbers and give numbers, so they work
// with any source of input and need nothing else from this module.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace engine::input {
// How a stick answers. Sticks never rest exactly in the middle and rarely reach the full edge.
struct StickShape {
    float inner = .12f; // Share of the way that does nothing. New pads rest up to 5% off the middle, worn ones more.
    float outer = .08f; // Share at the edge that already counts as full.
    float curve = 1;    // 1 is even. 2 is finer near the middle.
    bool invertX = false, invertY = false;
    bool operator==(const StickShape&) const = default;
};
// Round dead zones that keep the direction and grow from 0 without a jump.
[[nodiscard]] inline glm::vec2 shapeStick(glm::vec2 raw, const StickShape& shape = {}) {
    const float length = std::hypot(raw.x, raw.y), span = 1 - shape.inner - shape.outer;
    if (!(length > shape.inner) || !std::isfinite(length))
        return glm::vec2(0);
    const float way = span > 0 ? std::min((length - shape.inner) / span, 1.f) : 1.f;
    const float scale = (shape.curve == 1 ? way : std::pow(way, shape.curve)) / length;
    return {raw.x * scale * (shape.invertX ? -1.f : 1.f), raw.y * scale * (shape.invertY ? -1.f : 1.f)};
}
// The same for one axis, such as a pedal or a throttle.
[[nodiscard]] inline float shapeAxis(float raw, const StickShape& shape = {}) {
    return shapeStick({raw, 0}, shape).x;
}

// Where a trigger or a stick used as a button goes down and where it lets go. The gap keeps it from flickering.
struct PressPoints {
    float press = .5f, release = .375f;
    bool operator==(const PressPoints&) const = default;
};
[[nodiscard]] constexpr bool pressedAt(float value, bool was, PressPoints at = {}) {
    return was ? value > at.release : value >= at.press;
}

// Multiply a turn by this while the camera is zoomed in, and a thing on the screen passes at the same pace.
// Both angles are fields of view in radians, measured the same way.
[[nodiscard]] inline float zoomScale(float now, float usual) {
    return std::tan(now / 2) / std::tan(usual / 2);
}
} // namespace engine::input
