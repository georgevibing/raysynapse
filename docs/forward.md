# Add a flashlight cone and fog to the forward Device

**Experimental** · [Hardware renderer](../engine/device/README.md) · [Lighting fields](../engine/device/device.hpp) · [Contract tests](../engine/device/tests.cpp)

The single-pass forward `engine::gpu::Device` can turn its one point light into a soft cone and blend every surface toward a fog colour with distance. Both are off by default. The host supplies every value each frame. Nothing here adds a light, a scene object or a preset.

The photometric HDR `Pipeline` accepts the same fog fields and takes its spots from a light list. See [use fog and spots in the Pipeline](#use-fog-and-spots-in-the-pipeline). For fog lit by the sun through its shadows, with light shafts, use the Pipeline's [volumetric fog](fog.md) instead. The two cannot be combined.

## Try it

Attach the cone to the player camera and draw as usual.

```cpp
engine::gpu::Lighting lighting{};
lighting.pointPosition = camera.eye + camera.forward * .2f; // Source position in world units.
lighting.pointIntensity = glm::vec3(60, 55, 45);             // Linear intensity, inverse-square falloff.
lighting.spotDirection = camera.forward;                     // Unit world direction of the beam.
lighting.spotInnerCos = std::cos(glm::radians(14.f));        // Full intensity inside this angle.
lighting.spotOuterCos = std::cos(glm::radians(24.f));        // Zero intensity outside this angle.
lighting.fogColor = glm::vec3(.05f, .06f, .08f);              // Linear radiance of fully fogged geometry.
lighting.fogDensity = .06f;                                  // Extinction per world unit.
device.render(packet, lighting);
```

Expect a lit disc with a smooth edge where the camera points and dimmer, bluer geometry with distance. Set `spotOuterCos = -1` to restore the ordinary omnidirectional point light. Set `fogDensity = 0` to remove fog. Both work on Direct3D 12 and WebGPU because both backends pack the same uniforms and run the same forward shader.

The background is the clear colour and is not fogged. To make the horizon meet fully fogged geometry, encode the fog colour the same way the forward shader encodes surfaces. `Lighting::clear` is written to the target without conversion.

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

## Fields

| Field | Default | Accepted values and effect |
|---|---|---|
| `spotDirection` | (0, 0, −1) | Finite. Unit length within 0.001 when the cone is active. Normalized before upload |
| `spotInnerCos` | 1 | −1 to 1, checked even while the cone is off. Cosine of the half angle with full intensity |
| `spotOuterCos` | −1 | −1 to 1. Values above −1 activate the cone and must be below `spotInnerCos` |
| `fogColor` | (0, 0, 0) | Finite, non-negative linear radiance before exposure |
| `fogDensity` | 0 | Finite, non-negative extinction per world unit. Zero disables fog |

The cone reuses `pointPosition` and `pointIntensity`. An inactive cone keeps a stored direction of any finite length so a host can toggle it without rewriting the axis. A cone wider than a hemisphere is accepted.

## Supported profiles

| Entry point | Cone and fog | Orthographic camera |
|---|---|---|
| `Device::render` on Direct3D 12 and WebGPU | Supported | Supported, with a constant view vector |
| `Device::renderTo` | Takes the same `Lighting`. Covered when it packs with `makeUniforms` and draws with the stock forward shaders | Same condition |
| `Pipeline::draw` and `renderTo` with `Quality::photometric` | Fog supported without an atmosphere. `Lighting` cones are rejected, so use `setLights` | Supported on raster without `reversedDepth` or an atmosphere |
| `Pipeline::draw` without `Quality::photometric` | Rejected | Rejected |

An unsupported combination throws `std::invalid_argument` before anything is drawn. It is never ignored.

## Use fog and spots in the Pipeline

Stage `engine_stage_pipeline(my_player)` and `engine_stage_photometric(my_player)`. Create the pipeline once with your scene and configuration.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Pipeline pipeline(scene, config, {.photometric = true});

// Each frame.
engine::gpu::Lighting lighting;
lighting.fogColor = {.05f, .06f, .08f};
lighting.fogDensity = .06f;
lighting.clear = glm::vec4(lighting.fogColor, 1); // Linear in the Pipeline. Do not use fogClear.

const engine::render::lights::Light torch{
    .position = camera.eye, .range = 12, .intensity = {60, 55, 45}, // Metres and candela.
    .direction = camera.forward, .outer = glm::radians(24.f), .inner = glm::radians(14.f)};
pipeline.setLights(std::span(&torch, 1));

engine::gpu::Effects effects;
effects.continuousLighting = true; // Keep history while the torch or fog changes smoothly.
pipeline.draw({.camera = camera, .width = width, .height = height,
               .sampling = engine::render::Sampling::temporal}, lighting, effects);
```

- **Spots.** `outer` and `inner` are half-angles in radians, up to 90°, and `inner` must be smaller. The Device fields are cosines. The Pipeline also shapes the edge differently and fades the light to zero at a nonzero `range`, so adjust the look when you move a torch across. Up to 4,096 [local lights](../engine/device/README.md#local-lights-and-shadow-pages) share the list. Send an empty list to remove them.
- **Shadows.** The directional shadow map works together with fog, spots and parallel cameras. Spots cast shadows only with [shadow pages](../engine/device/README.md#local-lights-and-shadow-pages) or DXR local shadows. Shadow pages also work with [render targets](display.md#cast-spotlight-shadows-in-every-view). DXR does not.
- **Fog.** Surfaces blend with the same exponential formula, before exposure. `clear` must stay in [0, 1], so a brighter fog colour cannot match the background exactly. Fog does not change an illuminance measurement. Objects seen in DXR reflections have no fog of their own.
- **History.** Set `ViewInput::cut` when lighting jumps. Without `continuousLighting`, any change to `Lighting` or the light list restarts history.
- **Several cameras.** Pass the same values to `renderTo`. [Night Shift](../examples/game/game.hpp) does this in `Game::draw`, with the flashlight added in `Game::lightRoom`.

For a physical sky with aerial perspective, use [`Quality::atmosphere`](../engine/device/README.md#draw-a-physical-sky) and leave `fogDensity` at 0.

## Recover from errors

Nonfinite, negative or out-of-range values throw `std::invalid_argument` from `makeUniforms` before anything is recorded. Typical messages are "An active spot needs a unit direction and spotOuterCos < spotInnerCos" and "Fog needs a finite non-negative colour and density". Normalize the direction, keep both cosines in [−1, 1] with the outer below the inner, then draw again.

| `Pipeline` message | Fix |
|---|---|
| Use Pipeline::setLights to supply photometric spots | Set `spotOuterCos = -1` and move the cone to `setLights` |
| Simple fog requires photometric rendering without atmosphere | Set `fogDensity = 0`, or recreate the pipeline with `photometric = true` and no atmosphere |
| Orthographic Pipeline views require photometric raster without reverse depth or atmosphere | Set `orthoHeight = 0`, or recreate the pipeline with supported settings |
| Local light lists require the photometric pipeline | Recreate the pipeline with `photometric = true` |
| Invalid spotlight axis or unresolved cone angle | Use a nonzero direction and keep `inner` below `outer`, with `outer` at most 90° |

## Math reference

This section describes the forward `Device`. The `Pipeline` uses the same fog formula and its own spot and parallel view code.

Let `l` be the unit vector from the receiver to `pointPosition`, `a` the unit spot axis, `d` the distance to the source and `f(v, l)` the material response used for every light.

- **Cone.** `c = dot(-l, a)`, `t = saturate((c - outer) / (inner - outer))` and `w = t² (3 − 2t)`. The point term becomes `w · I · f(v, l) / max(0.001, d²)`. With the cone inactive the shader skips `w` and the point term is computed exactly as before.
- **Fog.** Transmittance is `T = exp(−σ s)` with density `σ`. The shaded colour becomes `C_fog + T (L − C_fog)` before exposure and display mapping. Alpha is unchanged. Unlit and emissive surfaces are fogged too. For a perspective view `s` is the distance from the eye. For a parallel view `s = max(0, dot(v, eye − p))`, the distance from the eye plane along the view ray. Over fogged opaque geometry, source-over blending of a fogged translucent fragment gives the same result as fogging the composite, because the medium is homogeneous.
- **Parallel view vector.** Clip `w` is the dot product of the matrix W row with `(p, 1)`. A parallel projection has a zero world part in that row, so `w` is constant. Points that land on one pixel then differ only along `n = r0 × r1`, the cross product of the world parts of the X and Y rows. The shader uses `v = ±n / |n|`, oriented toward the eye side of the receiver. Each row is scaled by its largest component before normalization so very small or very large orthographic extents do not overflow. A singular matrix falls back to the eye vector. A lens shift only moves the translation column, so detection and the vector are unaffected. A perspective matrix keeps `normalize(eye − p)` with unchanged arithmetic.

The parallel rule lives in [forward.slang](../engine/device/shaders/forward.slang). The CPU mirror in [tests.cpp](../engine/device/tests.cpp) checks it against rolled and tilted orthographic cameras, shifted lenses and extreme extents.

## What to check on hardware

- Point the cone at a floor and rotate the camera. The edge should stay soft and follow the axis with no ring at the outer angle.
- Walk away from a lit wall with fog on. It should approach the clear colour from `fogClear`.
- Switch the camera to `orthoHeight > 0` over a flat glossy floor under the sun. The highlight should be uniform across the floor instead of a spot that follows the screen centre.

## Known limits

- The `Device` cone casts no shadow. The forward `Device` has no shadow maps.
- The `Device` has one cone because it reuses the single point light.
- Fog is homogeneous in both renderers. It has no height falloff, light shafts or in-scattering from the cone. The clear colour and anything drawn outside the scene shader are not fogged.
- `Pipeline` rejects `Lighting` cones everywhere, and rejects fog and orthographic cameras outside the [supported profiles](#supported-profiles).
- GPU cost has not been measured here. In the forward `Device`, the disabled cone and fog cost one uniform branch each per pixel.

## Cost

Forward shading cost grows with visible geometry and light coverage.

## Limits

Use the photometric Pipeline when you need material lobes.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
