# Smooth third-person follow camera

Orbit around the player with mouse/stick `input.look` and smoothly damp the camera position behind the character.

```cpp
#include "host/game.hpp"
#include <algorithm>
#include <cmath>

struct FollowCamera {
    float yaw = 0.f, pitch = 0.35f, distance = 4.6f;
    glm::vec3 eye{0.f, 2.2f, 4.6f};

    engine::render::Perspective update(const host::Input& input, glm::vec3 targetPos,
                                       float aspect, float seconds) {
        yaw += input.look.x;
        pitch = std::clamp(pitch - input.look.y, 0.08f, 1.15f);
        const glm::vec3 focus = targetPos + glm::vec3(0.f, 0.9f, 0.f);
        const glm::vec3 offset(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                               std::cos(yaw) * std::cos(pitch));
        const glm::vec3 desiredEye = focus + offset * distance;
        const float blend = 1.f - std::exp(-8.f * std::max(seconds, 0.f));
        eye = glm::mix(eye, desiredEye, blend);
        const glm::vec3 forward = glm::normalize(focus - eye);
        return {eye, forward, 0.75f, aspect, 0.05f, 120.f};
    }
};
```

## What you should see

The camera smoothly trails behind the character as it runs and orbits freely when dragging the mouse or right stick, never flipping upside down or clipping through the floor.

## Likely mistakes

- **Allowing `pitch` to reach `+-pi/2`**: when `forward` becomes parallel to `up` (`{0, 1, 0}`), `Perspective::valid()` returns `false` and `Pipeline::draw` rejects the camera.
- **Using linear `eye += (desired - eye) * rate * dt` without clamping**: a slow frame with large `dt` overshoots; use exponential damping `1 - exp(-rate * dt)`.
