# Distance fog and a flashlight

Every surface fades toward a fog colour with distance, and the one point light of the forward `Device` can become a soft cone that follows the camera. The photometric `Pipeline` takes the same fog and its spots from a light list. Both are off by default.

## Turn it on

### Forward Device

Attach the cone to the player camera and draw as usual. The fields are in [`Lighting`](../raysynapse/device/device.hpp). The host supplies every value each frame.

```cpp
raysynapse::gpu::Lighting lighting{};
lighting.pointPosition = camera.eye + camera.forward * .2f; // Source position in world units.
lighting.pointIntensity = glm::vec3(60, 55, 45);             // Linear intensity, inverse-square falloff.
lighting.spotDirection = camera.forward;                     // Unit world direction of the beam.
lighting.spotInnerCos = std::cos(glm::radians(14.f));        // Full intensity inside this angle.
lighting.spotOuterCos = std::cos(glm::radians(24.f));        // Zero intensity outside this angle.
lighting.fogColor = glm::vec3(.05f, .06f, .08f);              // Linear radiance of fully fogged geometry.
lighting.fogDensity = .06f;                                  // Extinction per world unit.
device.render(packet, lighting);
```

Expect a lit disc with a smooth edge where the camera points and dimmer, bluer geometry with distance. Set `spotOuterCos = -1` to restore the ordinary omnidirectional point light. Set `fogDensity = 0` to remove fog. Both work on Direct3D 12 and WebGPU.

| Field | Default | Accepted values and effect |
|---|---|---|
| `spotDirection` | (0, 0, −1) | Finite. Unit length within 0.001 when the cone is active. Normalized before upload |
| `spotInnerCos` | 1 | −1 to 1, checked even while the cone is off. Cosine of the half angle with full intensity |
| `spotOuterCos` | −1 | −1 to 1. Values above −1 activate the cone and must be below `spotInnerCos` |
| `fogColor` | (0, 0, 0) | Finite, non-negative linear radiance before exposure |
| `fogDensity` | 0 | Finite, non-negative extinction per world unit. Zero disables fog |

The cone reuses `pointPosition` and `pointIntensity`. An inactive cone keeps a stored direction of any finite length, so you can toggle it without rewriting the axis. A cone wider than a hemisphere is accepted.

The background is the clear colour and is not fogged. `Lighting::clear` is written to the target without conversion. To make the horizon meet fully fogged geometry, encode the fog colour the way the forward shader encodes surfaces.

```cpp
glm::vec4 fogClear(glm::vec3 fog, float exposure) { // Mirrors toDisplay in display.slang.
    const auto encode = [](float x) {
        const float m = x / (1 + x);
        return m <= .0031308f ? 12.92f * m : 1.055f * std::pow(m, 1 / 2.4f) - .055f;
    };
    const glm::vec3 c = fog * exposure;
    return {encode(c.x), encode(c.y), encode(c.z), 1};
}
lighting.clear = fogClear(lighting.fogColor, lighting.exposure);
```

### Photometric Pipeline

Stage `raysynapse_stage_pipeline(my_player)` and `raysynapse_stage_photometric(my_player)`. Create the pipeline once with your scene and configuration.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Pipeline pipeline(scene, config, {.photometric = true});

// Each frame.
raysynapse::gpu::Lighting lighting;
lighting.fogColor = {.05f, .06f, .08f};
lighting.fogDensity = .06f;
lighting.clear = glm::vec4(lighting.fogColor, 1); // Linear in the Pipeline. Do not use fogClear.

const raysynapse::render::lights::Light torch{
    .position = camera.eye, .range = 12, .intensity = {60, 55, 45}, // Metres and candela.
    .direction = camera.forward, .outer = glm::radians(24.f), .inner = glm::radians(14.f)};
pipeline.setLights(std::span(&torch, 1));

raysynapse::gpu::Effects effects;
effects.continuousLighting = true; // Keep history while the torch or fog changes smoothly.
pipeline.draw({.camera = camera, .width = width, .height = height,
               .sampling = raysynapse::render::Sampling::temporal}, lighting, effects);
```

- **Spots.** `outer` and `inner` are half-angles in radians, up to 90°, and `inner` must be smaller. The Device fields are cosines. The Pipeline also shapes the edge differently and fades the light to zero at a nonzero `range`, so adjust the look when you move a torch across. Up to 4,096 [local lights](../raysynapse/device/README.md#local-lights-and-shadow-pages) share the list. Send an empty list to remove them.
- **Shadows.** The directional shadow map works with fog, spots and parallel cameras. Spots cast shadows only with [shadow pages](../raysynapse/device/README.md#local-lights-and-shadow-pages) or DXR local shadows. Shadow pages also work with [render targets](display.md#cast-spotlight-shadows-in-every-view). DXR does not.
- **Fog.** Surfaces blend with the same exponential formula, before exposure. Fog does not change an illuminance measurement.
- **History.** Set `ViewInput::cut` when lighting jumps. Without `continuousLighting`, any change to `Lighting` or the light list restarts history.
- **Several cameras.** Pass the same values to `renderTo`. [Night Shift](../examples/game/game.hpp) does this in `Game::draw`, with the flashlight added in `Game::lightRoom`.

For a physical sky with aerial perspective, use [`Quality::atmosphere`](../raysynapse/device/README.md#draw-a-physical-sky) and leave `fogDensity` at 0. For fog lit by the sun through its shadows, with light shafts, use [volumetric fog](fog.md) instead.

## Cost

- **Forward Device.** The disabled cone and fog cost one uniform branch each per pixel.
- **Pipeline.** Without `continuousLighting`, a change to the fog or the torch restarts history.
- **Both.** Forward shading cost grows with visible geometry and light coverage. GPU cost has not been measured.

## Limits

**Experimental.** Supported entry points:

| Entry point | Cone and fog | Orthographic camera |
|---|---|---|
| `Device::render` on Direct3D 12 and WebGPU | Supported | Supported, with a constant view vector |
| `Device::renderTo` | Takes the same `Lighting`. Covered when it packs with `makeUniforms` and draws with the stock forward shaders | Same condition |
| `Pipeline::draw` and `renderTo` with `Quality::photometric` | Fog supported without an atmosphere. `Lighting` cones are rejected, so use `setLights` | Supported on raster without `reversedDepth` or an atmosphere |
| `Pipeline::draw` without `Quality::photometric` | Rejected | Rejected |

An unsupported combination throws `std::invalid_argument` before anything is drawn. It is never ignored.

- **One cone, no shadow, in the Device.** The cone reuses the single point light, and the forward `Device` has no shadow maps.
- **Homogeneous fog.** It has no height falloff, light shafts or in-scattering from the cone. The clear colour and anything drawn outside the scene shader are not fogged.
- **The background cannot always match.** `clear` must stay in [0, 1], so in the Pipeline a brighter fog colour cannot match the background exactly.
- **DXR reflections.** Objects seen in them have no fog of their own.
- **Not with volumetric fog.** The two cannot be combined.
- **Material lobes.** Use the photometric Pipeline when you need them.

## When it fails

Nonfinite, negative or out-of-range values throw `std::invalid_argument` from `makeUniforms` before anything is recorded.

- **`An active spot needs a unit direction and spotOuterCos < spotInnerCos`.** Normalize the direction, keep both cosines in [−1, 1] with the outer below the inner, then draw again.
- **`Fog needs a finite non-negative colour and density`.** Use a finite, non-negative `fogColor` and `fogDensity`.
- **The horizon does not meet the fog.** Set `clear` from `fogClear` in the Device, or from the linear fog colour in the Pipeline.

| `Pipeline` message | Fix |
|---|---|
| Use Pipeline::setLights to supply photometric spots | Set `spotOuterCos = -1` and move the cone to `setLights` |
| Simple fog requires photometric rendering without atmosphere | Set `fogDensity = 0`, or recreate the pipeline with `photometric = true` and no atmosphere |
| Orthographic Pipeline views require photometric raster without reverse depth or atmosphere | Set `orthoHeight = 0`, or recreate the pipeline with supported settings |
| Local light lists require the photometric pipeline | Recreate the pipeline with `photometric = true` |
| Invalid spotlight axis or unresolved cone angle | Use a nonzero direction and keep `inner` below `outer`, with `outer` at most 90° |

**Turn it off.** Set `spotOuterCos = -1` and `fogDensity = 0`. In the Pipeline, send an empty light list.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#distance-fog-and-a-flashlight)
