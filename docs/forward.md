# Add a flashlight cone and fog to the forward Device

**Experimental** · [Hardware renderer](../engine/device/README.md) · [Lighting fields](../engine/device/device.hpp) · [Contract tests](../engine/device/tests.cpp)

The single-pass forward `engine::gpu::Device` can turn its one point light into a soft cone and blend every surface toward a fog colour with distance. Both are off by default. The host supplies every value each frame. Nothing here adds a light, a scene object or a preset.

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
| `Pipeline::draw`, every `Quality` | Rejected with `std::invalid_argument` before any state changes | Rejected as an unsupported projection |

The `Pipeline` constant block has no free slot for these values, so an active cone or fog throws instead of being dropped. For cones there, use spot lights in `Pipeline::setLights` on the photometric pipeline. For distance haze there, use `Quality::atmosphere`. Use a perspective camera with `Pipeline`.

## Recover from errors

Nonfinite, negative or out-of-range values throw `std::invalid_argument` from `makeUniforms` before anything is recorded. Typical messages are "An active spot needs a unit direction and spotOuterCos < spotInnerCos" and "Fog needs a finite non-negative colour and density". Normalize the direction, keep both cosines in [−1, 1] with the outer below the inner, then draw again. If a `Pipeline` reports that the cone and fog are forward only, set `spotOuterCos = -1` and `fogDensity = 0` in the `Lighting` passed to that pipeline.

## Math reference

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

- The cone casts no shadow. The forward `Device` has no shadow maps.
- There is one cone because it reuses the single point light.
- Fog is homogeneous. It has no height falloff, light shafts or in-scattering from the cone. The clear colour and anything drawn outside the forward shader are not fogged.
- Orthographic cameras, the cone and fog are forward `Device` features only. `Pipeline` rejects all three.
- GPU cost has not been measured. The disabled cone and fog cost one uniform branch each per pixel.
