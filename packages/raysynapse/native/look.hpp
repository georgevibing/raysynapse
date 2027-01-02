#pragma once
// Drawing options for the particles that fx::World simulates, for the effects of the package.

#include <raysynapse/render/weather.hpp>

namespace package {
// Appearance of the particles of an effect. The sprites are those of weather::Field and weather::Plume.
struct Look {
    // A streak is aligned with the velocity of its particle and has its head at the position.
    raysynapse::render::weather::Facing facing = raysynapse::render::weather::Facing::camera;
    // Length of a streak in seconds of flight. It is never shorter than its width.
    float streakSeconds = 0;
    // Maximum roll rate of a sprite in rad/s, in either direction. Each particle has a random fraction of it.
    float spin = 0;
    // Fractions of the particle lifetime. edge is ignored.
    raysynapse::render::weather::Fade fade{};
    raysynapse::render::weather::Atlas atlas{};
    // Play the cells of the atlas in order over the lifetime, instead of one random cell per particle.
    bool flipbook = false;
};
} // namespace package
