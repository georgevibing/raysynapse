#pragma once
// How an effect of the package draws the particles that fx::World moves. In C++ the game writes these few lines itself.

#include <engine/render/weather.hpp>

namespace package {
// How the particles of an effect look. The sprites are the same as those of a field or a plume.
struct Look {
    // A streak lies along its flight, with its head at the particle.
    engine::render::weather::Facing facing = engine::render::weather::Facing::camera;
    // Length of a streak, as the seconds it takes to fly that far. At least as long as it is wide.
    float streakSeconds = 0;
    // Most that a sprite turns, in rad/s. Each has its own share.
    float spin = 0;
    // Fractions of each life. edge is ignored.
    engine::render::weather::Fade fade{};
    engine::render::weather::Atlas atlas{};
    // Go through the cells of the atlas with age, in place of one at random.
    bool flipbook = false;
};
} // namespace package
