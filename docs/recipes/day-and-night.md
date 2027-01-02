# Day and night lighting cycle

Rotate the sun, blend the sky and let light bounce off the scenery. Light bounces at Medium and High.

1. Paste the helpers above `MyGame` in `main.cpp`. In `draw` remove `const` from `light` and `effects`. After creating them, call `applyDayNight(glm::fract(time / 60.f), light, effects, effects.diffuseLight);` for a one-minute day. That keeps the bounce light of the chosen quality.
2. Add `void state(host::StateWriter& out) const override { writeDaylight(out, *pipeline); }` to `MyGame`. If you already have a state method, call the helper from there.

```cpp
#include "host/state.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <algorithm>
#include <cmath>

// cycle is [0, 1): 0 = dawn, 0.25 = noon, 0.5 = dusk, 0.75 = midnight.
inline void applyDayNight(float cycle, raysynapse::gpu::Lighting& light, raysynapse::gpu::Effects& effects,
                          raysynapse::gpu::DiffuseLight bounce = raysynapse::gpu::DiffuseLight::off) {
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
    effects.diffuseLight = bounce;
    effects.indirect = bounce == raysynapse::gpu::DiffuseLight::off ? 0.f : 1.f;
}

inline void writeDaylight(host::StateWriter& out, const raysynapse::gpu::Pipeline& pipeline) {
    out.flag("probes", pipeline.diffuseLight() == raysynapse::gpu::DiffuseTechnique::probes);
    out.flag("surface", pipeline.diffuseLight() == raysynapse::gpu::DiffuseTechnique::surface);
    out.flag("diffuseLimited", pipeline.diffuseLimited());
}
```

## What you should see

Shadows sweep across the ground as the sky changes from night blue through warm dawn to bright daylight. Compare shaded ground beside a sunlit wall with the last argument set to `gpu::DiffuseLight::off` and `probes`. `shared` lights the nearest objects from their surfaces instead.

Run `./dev shot --input '[{"shot":"day"}]' --json`. In `day.json`, `game.probes` and `game.surface` report which technique drew the last view. If `game.diffuseLimited` is true the renderer reduced coverage or detail to fit the scene. Inspect nearby blockers for missing shade.

## Likely mistakes

- Keep `bounceLight` in `raster.hpp` true, or a draw that asks for bounce light is refused.
- Keep `effects.continuousLighting` true during the cycle to avoid resetting temporal history as the sun moves. A zero or non-finite `light.direction` fails draw validation.
