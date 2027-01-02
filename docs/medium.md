# Light and bend a volume

Light smoke and fog from your own pass, give them a soft second bounce, bend the view through shimmering heat and mix reflection at a water surface. These are small C++ and Slang functions that work on a ray you already trace.

## Use it

**Experimental.** Supply the density, lighting and refractive index of your material. You choose the field, camera, sample count and draw pass. The functions allocate no buffers and enable no effect by default. The Pipeline's [volumetric fog](fog.md) integrates its froxel columns with these closed forms.

### See it move

In [The Last Coal](../examples/last-coal/README.md), **L** changes how smoke catches the sky and light from the fuel. **T** changes the shimmer over the stones. With **B** off, the optics use single scattering and a projected gradient. With **B** on, the same switches use the diffuse second bounce and a curved ray.

### Send light through a coloured slab

Link [`RaySynapse::render`](fx-runtime.md) and try this C++23 program. A filter passes half the lamp's power. The slab scatters green more strongly than red and absorbs blue.

```cpp
#include <raysynapse/render/medium.hpp>
#include <raysynapse/render/emission.hpp>
#include <iostream>

int main() {
    using namespace raysynapse::render;
    const volumes::Medium material{2.f, {.25f, .5f, 0.f}, 0.f};
    const glm::dvec3 beam{2., 4., 1.};
    const auto source = volume::singleScatter(beam, std::log(2.), material, 0.);
    const auto slab = volume::integrate(source, material.extinction, .5);
    std::cout << slab.radiance.r << ' ' << slab.radiance.g << ' '
              << slab.radiance.b << ' ' << slab.transmission << '\n';
}
```

Expect about `0.012576 0.050303 0 0.367879`. The last number is the fraction of background light that survives the slab. Compose several slabs with `volume::frontToBack`. Add the remaining background once at the end.

### Add a light in a shader

Include [medium.slang](../raysynapse/device/shaders/medium.slang) and [emission.slang](../raysynapse/device/shaders/emission.slang) in your Slang pass. For each visible segment, sum one source per light, add emission, then integrate once.

```hlsl
float cosine = dot(viewRay, toLight);
float3 source = singleScatter(irradiance, opticalDepth, extinction, albedo, cosine, g);
float4 segment = emittingSegment(emission + source, extinction, stepMetres);
result = accumulateSegment(result, segment);
```

Start `result` at `float4(0,0,0,1)`. Stop at the opaque surface. Both rays are unit vectors. The view ray points from the camera into the scene and `toLight` points from the sample to the light.

| Input | Meaning |
| --- | --- |
| `irradiance` | Linear RGB incident power per area normal to the beam. Apply distance falloff and solid visibility here. For RGB albedo multiply it into this value and pass scalar albedo 1. |
| `opticalDepth` | Dimensionless integral of extinction from this sample to the light. Use zero if the beam already includes that attenuation. |
| `extinction` | Absorption plus scattering per metre. Zero gives no scattering. |
| `albedo` | Fraction of extinction that scatters, from 0 to 1. |
| `cosine`, `g` | Cosine in [−1, 1]. Asymmetry strictly between −1 and 1. Zero is isotropic. Positive values favour forward scattering. |
| `stepMetres` | Visible length of this segment in metres. |

`singleScatter` returns radiance **per metre**. Use `volume::integrate` for this quantity. The [homogeneous volume API](../raysynapse/render/volumes.hpp) expects a source already divided by extinction. The [C++ reference](../raysynapse/render/medium.hpp) accepts the same six arguments as Slang or the coloured material above.

### Follow a second bounce

Use `indirectIncident` when light reaches a point through surrounding fog. Start with six directions, one per face of a cube. For each direction, walk away from the point. Keep the optical depth between the point and the start of the current interval. Reset that depth when you change direction.

```cpp
// Inside the slab example above, after computing source
glm::dvec3 mean(0.);
for (int i = 0; i < 6; ++i) {
    double nearer = 0.;
    for (double tau : {.1, .2}) {
        mean += volume::indirectIncident(beam, .7, tau, nearer, 4. * std::numbers::pi / 6.);
        nearer += tau;
    }
}
auto lit = volume::integrate(source + mean * (2. * glm::dvec3(material.albedo)), 2., .5);
```

Here every direction sees the same two intervals. In your pass, replace `beam` with the angular mean of incident radiance at each interval, already shadowed on the path from the light. Supply linear RGB, albedo from 0 to 1, optical depths, and solid angles in steradians summing to 4π. Multiply the sum by the scattering coefficient at the receiver. Add the direct term before integrating the view segment once.

### Trace a curved ray

Use `advanceRay` for smooth changes in refractive index. Both C++ and Slang take the current ray, the gradient of log index per metre and the length of one step. The direction must have length one.

```cpp
using namespace raysynapse::render::volume;
RefractedRay ray{{0., 0., 0.}, {0., 0., 1.}};
for (int i = 0; i < 128; ++i)
    ray = advanceRay(ray, {.37, 0., 0.}, 3. / 128.);
```

This example uses an exponential index ramp. For a varying field, sample the gradient at `ray.position + ray.direction * (0.5 * step)` before **every** step. The product of gradient magnitude and step must stay below one. The [fire example](../examples/last-coal/coal.slang) follows 24 steps through a heat field, then reprojects the ray onto the visible depth plane.

### Refract a background

1. **Stop at the surface.** Stop the ray at the nearest opaque surface. Let `D` be the distance to that surface along the ray. Sample your field between the camera and `D`.
2. **Sum the steps.** At each midpoint `t`, project the transverse gradient of log refractive index onto the image axes. Add `refractiveStep(gradient, t, D, stepMetres)` to the displacement. A uniform index gives zero.
3. **Convert to pixels.** Multiply the sum by the focal length in pixels. For example, a constant gradient `(.0002, -.0001)` per metre over six metres gives `(.72, -.36)` pixels at focal length 1200 pixels.
4. **Sample with a depth test.** Sample the linear background at the shifted location. Multiply each bilinear weight by `refractionWeight(centerDepth, tapDepth, tolerance)`, with linear view depths and a positive tolerance in the same units. Zero depth means sky. The weight fades from half the tolerance to zero at the tolerance. Give rejected or off-screen weight to the original pixel. For multisampling, reject a tap if any sample crosses the depth limit.

### Reflect at a dielectric surface

Include [dielectric.slang](../raysynapse/device/shaders/dielectric.slang) in a custom pass. For a flat pool at height `level`, mirror the eye or the geometry across the water. Use your own reflected view and your own sample of the pool floor.

```hlsl
float3 up = float3(0., 1., 0.);
float3 mirrorEye = reflectPoint(eye, up, level);
float eta = 1. / 1.333;
float F = dielectricReflectance(-dot(viewRay, up), eta);
float3 colour = lerp(underwater, reflected, F);
```

`viewRay` points from the camera toward the water. Use unit vectors and face the normal toward the camera. `eta` is the ratio of the incident to the transmitted refractive index, both finite and positive. Looking straight down from air, about 2% of the light reflects, and at a grazing angle almost all of it. For a view from below, reverse the normal and invert the ratio.

For a tilted plane, pass a unit normal and `dot(normal, pointOnPlane)` as the last two arguments of `reflectPoint`. Reversing the normal also reverses that signed distance. Mirroring geometry flips winding, so adjust culling and clip geometry on the wrong side of the plane. Mix both colours in linear light, after absorption along the underwater path. The [example pass](../examples/last-coal/water.slang) perturbs the shading normal and keeps the mirrored view planar.

## Cost

- **Memory.** None. The functions allocate no buffers.
- **Lighting.** One source per light for each visible segment, then one integration. A second bounce adds a walk along each direction, six to start.
- **Curved ray.** One gradient sample before every step. The fire example takes 24 steps.
- **Refraction.** The [example shader](../examples/last-coal/coal.slang) takes 16 midpoints, four trilinear heat reads per midpoint, and up to four neighbouring pixels with four samples each. A projected gradient from two screen derivatives is cheaper than a curved ray.

Follow the [hardware comparison](../examples/last-coal/review/README.md#compare-optics) for pixel and timing tests on your devices.

## Limits

- **Experimental.** Calibrated gas properties and long shadow paths remain open.
- **The second bounce is isotropic.** Dense white media and narrow shafts need more directions and orders. A single angular mean loses directionality.
- **Curved rays need smooth media.** Use separate interface intersection logic for abrupt boundaries such as a glass surface.
- **Refraction bends weakly.** It cannot reveal hidden geometry, recover light outside the frame or trace caustics. A change at the surface itself has no distance left to bend the ray. Closely spaced surfaces within the depth tolerance may still mix.
- **Fresnel assumes a smooth, lossless boundary** and unpolarized light. Ripples can shift a reflection beyond the available image.
- **Near total internal reflection** rounding the cosine to a float can move a ray across the boundary. Avoid using equality to 1 as a precise geometric test near that limit.

<a id="why-these-approximations"></a>
These functions use single scattering, an isotropic second bounce and a weak-bending approximation for refraction. The [references and derivations](engineering/how-it-works.md#scattering-and-refraction) explain each choice.

## When it fails

- **C++ throws `std::invalid_argument`** for an invalid domain and names it, for example `Phase cosine must be in [-1,1] and asymmetry in (-1,1)` or `Use finite nonnegative depths and a positive tolerance`. Correct the input.
- **Shaders do not check.** Validate finite, nonnegative energy, depths and lengths on the host. Keep shader coefficients within float precision and clamp roundoff in a computed cosine.
- **`Subdivide the ray step so ds * length(gradient) < 1`.** Subdivide large steps and check convergence. Validate the range before GPU submission.
- **Light cannot cross the boundary.** Use the reflected view alone.
- **The reflection needs pixels outside the image.** Supply a fallback such as an environment sample, or skip the pass and draw the original surface.
- **Turn it off.** Skip the offset to recover the original background. Skip the reflection pass to draw the original surface. In The Last Coal, turn **L** and **T** off.

[How it works](engineering/how-it-works.md#scattering-and-refraction)
