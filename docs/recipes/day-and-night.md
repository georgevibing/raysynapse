# Day and night lighting cycle

Rotate the sun, blend the sky and let light bounce off the scenery. The scene lighting is optional and experimental.

1. In `CMakeLists.txt` put `engine_stage_diffuse_grid(game)` after the last `engine_stage_material`. In `raster.hpp`, add `q.diffuseGrid = true;` after `q.shaders = looks::shaders;` in `prepared` so reloads also reserve the shaders.
2. Paste the helpers above `MyGame` in `main.cpp`. In `draw` remove `const` from `light` and `effects`. After creating them, call `applyDayNight(glm::fract(time / 60.f), light, effects, gpu::DiffuseLight::shared);` for a one-minute day.
3. Add `void state(host::StateWriter& out) const override { writeDaylight(out, *pipeline); }` to `MyGame`. If you already have a state method, call the helper from there.

```cpp
#include "host/state.hpp"
#include <engine/device/pipeline.hpp>
#include <algorithm>
#include <cmath>

// cycle is [0, 1): 0 = dawn, 0.25 = noon, 0.5 = dusk, 0.75 = midnight.
inline void applyDayNight(float cycle, engine::gpu::Lighting& light, engine::gpu::Effects& effects,
                          engine::gpu::DiffuseLight bounce = engine::gpu::DiffuseLight::off) {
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
    effects.indirect = bounce == engine::gpu::DiffuseLight::off ? 0.f : 1.f;
}

inline void writeDaylight(host::StateWriter& out, const engine::gpu::Pipeline& pipeline) {
    out.flag("surface", pipeline.diffuseLight() == engine::gpu::DiffuseTechnique::surface);
    out.flag("diffuseLimited", pipeline.diffuseLimited());
}
```

## What you should see

Shadows sweep across the ground as the sky changes from night blue through warm dawn to bright daylight. Compare shaded ground beside a sunlit wall with the last argument set to `off`, `shared` and `automatic`. Shared and automatic both select the surface technique on Windows and WebGPU.

Run `./dev shot --input '[{"shot":"day"}]' --json`. In `day.json`, `game.surface` reports whether that technique drew the last view. If `game.diffuseLimited` is true the renderer reduced coverage or detail to fit the scene. Inspect nearby blockers for missing shade.

## Likely mistakes

- If a `grid-` program is missing, move the staging call after every material and rebuild.
- Keep `effects.continuousLighting` true during the cycle to avoid resetting temporal history as the sun moves. A zero or non-finite `light.direction` fails draw validation.
