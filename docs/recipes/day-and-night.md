# Day and night lighting cycle

Rotate the sun direction and blend sky and sun radiance smoothly while keeping temporal history continuous.

```cpp
#include <engine/device/pipeline.hpp>
#include <algorithm>
#include <cmath>

// cycle is [0, 1): 0 = dawn, 0.25 = noon, 0.5 = dusk, 0.75 = midnight.
inline void applyDayNight(float cycle, engine::gpu::Lighting& light, engine::gpu::Effects& effects) {
    const float angle = cycle * glm::two_pi<float>();
    const float sunY = std::sin(angle);
    const float day = glm::smoothstep(-0.1f, 0.35f, sunY);
    const float sunset = std::exp(-std::pow((sunY - 0.08f) / 0.18f, 2.f));

    // Keep direction above the horizon slightly at night for cool moonlight shadows.
    light.direction = glm::normalize(glm::vec3(std::cos(angle), std::max(sunY, 0.15f), 0.35f));
    const glm::vec3 noon{3.6f, 3.3f, 2.9f}, warm{3.2f, 1.3f, 0.5f}, moon{0.18f, 0.24f, 0.42f};
    light.radiance = glm::mix(moon, glm::mix(noon, warm, sunset * 0.75f), day);
    light.clear = glm::vec4(glm::mix(glm::vec3(0.02f, 0.03f, 0.08f), glm::vec3(0.32f, 0.48f, 0.75f), day), 1.f);
    effects.environmentScale = glm::mix(0.15f, 0.65f, day);
    effects.continuousLighting = true; // Avoid resetting temporal history every frame as the sun moves.
}
```

## What you should see

Shadows sweep smoothly across the ground as the sky shifts from deep night blue through warm amber dawn/dusk to bright daylight, without temporal shimmer.

## Likely mistakes

- **Leaving `effects.continuousLighting = false`**: changing `light.direction` or `light.radiance` every frame resets temporal history on every tick, making anti-aliasing flicker.
- **Passing a zero-length `light.direction`**: always normalize `light.direction`; a zero or non-finite vector throws `std::invalid_argument` during draw validation.
