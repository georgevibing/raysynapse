# Light and bend a volume

**Experimental.** Supply the density, lighting and refractive index of your material. These small functions work on a ray you already trace. You choose the field, camera, sample count and draw pass. They allocate no buffers and enable no effect by default.

The Pipeline's [volumetric fog](fog.md) integrates its froxel columns with these closed forms, and its CPU tests compare against them.

## Send light through a coloured slab

Link [`engine::render`](fx-runtime.md) and try this C++23 program. A filter between a lamp and the slab transmits half the lamp's power. The slab scatters green more strongly than red and absorbs blue.

~~~cpp
#include <engine/render/medium.hpp>
#include <engine/render/emission.hpp>
#include <iostream>

int main() {
    using namespace engine::render;
    const volumes::Medium material{2.f, {.25f, .5f, 0.f}, 0.f};
    const glm::dvec3 beam{2., 4., 1.};
    const auto source = volume::singleScatter(beam, std::log(2.), material, 0.);
    const auto slab = volume::integrate(source, material.extinction, .5);
    std::cout << slab.radiance.r << ' ' << slab.radiance.g << ' '
              << slab.radiance.b << ' ' << slab.transmission << '\n';
}
~~~

Expect about `0.012576 0.050303 0 0.367879`. The last number is the fraction of background light that survives the slab. Compose several slabs with `volume::frontToBack`. Add the remaining background once at the end.

## Add a light in a shader

Include [medium.slang](../engine/device/shaders/medium.slang) and [emission.slang](../engine/device/shaders/emission.slang) in your Slang pass. For each visible segment, sum one source per light, add emission, then integrate once.

~~~hlsl
float cosine = dot(viewRay, toLight);
float3 source = singleScatter(irradiance, opticalDepth, extinction, albedo, cosine, g);
float4 segment = emittingSegment(emission + source, extinction, stepMetres);
result = accumulateSegment(result, segment);
~~~

Start `result` at `float4(0,0,0,1)`. Stop at the opaque surface. Both rays are unit vectors. The view ray points from the camera into the scene and `toLight` points from the sample to the light.

| Input | Meaning |
| --- | --- |
| `irradiance` | Linear RGB incident power per area normal to the beam. Apply distance falloff and solid visibility here. For RGB albedo multiply it into this value and pass scalar albedo 1. |
| `opticalDepth` | Dimensionless integral of extinction from this sample to the light. Use zero if the beam already includes that attenuation. |
| `extinction` | Absorption plus scattering per metre. Zero gives no scattering. |
| `albedo` | Fraction of extinction that scatters, from 0 to 1. |
| `cosine`, `g` | Cosine in [−1, 1]. Asymmetry strictly between −1 and 1. Zero is isotropic. Positive values favour forward scattering. |
| `stepMetres` | Visible length of this segment in metres. |

`singleScatter` returns radiance **per metre**. Use `volume::integrate` for this quantity. The [homogeneous volume API](../engine/render/volumes.hpp) expects a source already divided by extinction. The [C++ reference](../engine/render/medium.hpp) accepts the same six arguments as Slang or the coloured material above. Invalid domains throw `std::invalid_argument`. Validate finite, nonnegative energy, depths and lengths on the host. Keep shader coefficients within float precision and clamp roundoff in a computed cosine.

## Follow a second bounce

Use `indirectIncident` when light reaches a point through surrounding fog. Start with six directions, one per face of a cube. For each direction, walk away from the point. Keep the optical depth between the point and the start of the current interval. Reset that depth when you change direction.

~~~cpp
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
~~~

Here every direction sees the same two intervals. Replace `beam` with the angular mean of incident radiance at each interval, already shadowed on the path from the light. Supply radiance in linear RGB, single-scattering albedo from 0 to 1, optical depths, and positive solid angles in steradians summing to 4π. The result includes scattering into the return path and extinction along it. Multiply the sum by the scattering coefficient at the receiver. Add the direct term before integrating the view segment once.

This is an isotropic approximation for indirect light. Dense white media and narrow shafts need more directions and orders. A single angular mean loses directionality. Use [the analytic shell test](../engine/render/medium-tests.cpp) to check weights and units.

## Trace a curved ray

Use `advanceRay` for smooth changes in refractive index. Both C++ and Slang take the current ray, the gradient of log index per metre and the length of one step. The direction must have length one.

~~~cpp
using namespace engine::render::volume;
RefractedRay ray{{0., 0., 0.}, {0., 0., 1.}};
for (int i = 0; i < 128; ++i)
    ray = advanceRay(ray, {.37, 0., 0.}, 3. / 128.);
~~~

This example uses an exponential index ramp. For a varying field, sample the gradient at `ray.position + ray.direction * (0.5 * step)` before **every** step. The product of gradient magnitude and step must stay below one. Subdivide large steps and check convergence. Validate the range before GPU submission. C++ rejects invalid inputs. Use separate interface intersection logic for abrupt boundaries such as a glass surface.

The [fire example](../examples/last-coal/coal.slang) follows 24 steps through a normalized heat field, then reprojects the ray onto the visible depth plane. It approximates the logarithm of air index by its small departure from one. The example cannot reveal hidden geometry or recover light outside the frame. Use the cheaper projected gradient below if you only have two screen derivatives.

## Refract a background

1. Stop the ray at the nearest opaque surface. Let `D` be the distance to that surface along the ray. Sample your field between the camera and `D`.
2. At each midpoint `t`, project the transverse gradient of log refractive index onto the image axes. Add `refractiveStep(gradient, t, D, stepMetres)` to the displacement. A uniform index gives zero. A change at the surface itself has no distance left to bend the ray.
3. Multiply the sum by the focal length in pixels. For example, a constant gradient `(.0002, -.0001)` per metre over six metres gives `(.72, -.36)` pixels at focal length 1200 pixels.
4. Sample the linear background at the shifted location. Multiply each bilinear weight by `refractionWeight(centerDepth, tapDepth, tolerance)`. Use positive, linear view depths and a positive tolerance in the same units. Zero depth means sky. The weight fades from half the tolerance to zero at the tolerance. Give rejected or off-screen weight to the original pixel. For multisampling, reject a tap if any sample crosses the depth limit.

The [example shader](../examples/last-coal/coal.slang) projects central differences onto the two perspective axes. It takes 16 midpoints, four trilinear heat reads per midpoint, and up to four neighbouring pixels with four samples each. It smoothly bounds the shift below one pixel. This weak-bending approximation cannot reveal hidden geometry or trace caustics. Closely spaced surfaces within the depth tolerance may still mix. Skip the offset to recover the original background.

## Reflect at a dielectric surface

Include [dielectric.slang](../engine/device/shaders/dielectric.slang) in a custom pass. For a flat pool at height `level`, mirror the eye or the geometry across the water. Use your own reflected view and your own sample of the pool floor.

~~~hlsl
float3 up = float3(0., 1., 0.);
float3 mirrorEye = reflectPoint(eye, up, level);
float eta = 1. / 1.333;
float F = dielectricReflectance(-dot(viewRay, up), eta);
float3 colour = lerp(underwater, reflected, F);
~~~

`viewRay` points from the camera toward the water. Use unit vectors and face the normal toward the camera. Supply the ratio of the incident to transmitted refractive indices. Both indices must be finite and positive. Looking straight down from air, about 2% of the light reflects. At a grazing angle almost all of it reflects. For a view from below, reverse the normal and invert the ratio. If the light cannot cross the boundary, use the reflected view alone. Equal indices give zero reflection.

For a tilted plane, pass a unit normal and `dot(normal, pointOnPlane)` as the last two arguments of `reflectPoint`. Reversing the normal also reverses that signed distance. Mirroring geometry flips winding. Adjust culling and clip geometry on the wrong side of the plane. Keep both colours in linear light and account for absorption along the underwater path before mixing. The [example pass](../examples/last-coal/water.slang) perturbs the shading normal and keeps the mirrored view planar. Ripples can shift a reflection beyond the available image. Supply a fallback such as an environment sample, or skip the pass and draw the original surface.

The [Fresnel equations](https://www.pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission) here assume unpolarized light and a smooth, lossless boundary. The [CPU check below](#check-the-shader-math-without-a-gpu) compares 42,069 samples with an independent double-precision angle calculation. It also checks the signed distance, tangent coordinates and round trip of mirrored points. Expect absolute errors up to 0.00003 in reflected fraction and 0.000005 in the plane checks on these inputs.

Three extra samples test the critical angle for total internal reflection. Rounding the cosine to a float can move a ray across the boundary. The check brackets each result with the values at the two adjacent representable cosines. At a ratio of 1.333 the translated shader returned 1 versus 0.999191 in double precision. Avoid using equality to 1 as a precise geometric test near that limit.

## See it move

In [The Last Coal](../examples/last-coal/README.md), **L** changes how smoke catches the sky and light from the fuel. **T** changes the shimmer over the stones. The direct link in the tutorial opens with **B**, **L** and **T** on. The unparameterized example starts with all three off. With **B** off, the optics use single scattering and a projected gradient. With **B** on, the same switches use the diffuse second bounce and a curved ray. Calibrated gas properties and long shadow paths remain open.

Run `make coal` for the [analytic controls](../engine/render/medium-tests.cpp) and [switch checks](../examples/last-coal/optics-tests.cpp). Follow the [hardware comparison](../examples/last-coal/review/README.md#compare-optics) for pixel and timing tests. Check silhouettes and moving detail in the original frames.

## Check the shader math without a GPU

After `make coal`, run these commands from a Visual Studio Developer PowerShell with Slang on PATH. The [test shader](../examples/last-coal/review/medium-oracle.slang) runs on the CPU. The [comparison](../examples/last-coal/review/medium-oracle.cpp) sweeps 50,652 combinations of optical depth, angle, asymmetry and sample position.

```powershell
New-Item -ItemType Directory -Force out/medium | Out-Null
slangc examples/last-coal/review/medium-oracle.slang -entry measureMedium -stage compute -I . -matrix-layout-column-major -O2 -target cpp -o out/medium/medium-cpu.hpp
if ($LASTEXITCODE -ne 0) { throw 'Shader translation failed' }
cl /nologo /O2 /std:c++latest /EHsc /I. /Iout/medium /Iout/coal-native/_deps/glm-src examples/last-coal/review/medium-oracle.cpp /Fo:out/medium/check.obj /Fe:out/medium/check.exe
if ($LASTEXITCODE -ne 0) { throw 'Reference build failed' }
out/medium/check.exe
```

Expect finite results. The maximum scattering error divided by the greater of 1 and the reference magnitude must be at most 0.00002. Absolute displacement and depth weight errors must stay within 1e−10 and 0.000005 respectively. The absolute tolerance for the additional indirect and curved-ray samples is 5e−7. Use the actual players to check shader compilation, displayed motion and cost on each GPU backend.

## Why these approximations

Research reviewed 18 December 2026. These references informed the implementation. No external shader code or assets are bundled.

- [PBRT on phase functions](https://pbr-book.org/4ed/Volume_Scattering/Phase_Functions) and [light transport](https://www.pbr-book.org/4ed/Light_Transport_II_Volume_Rendering/The_Equation_of_Transfer) separate camera transmission from the incoming light. The sign of our cosine follows propagation directions. The tests integrate the normalized Henyey–Greenstein function over the sphere and recover its first moment.
- [Sun et al.](https://cseweb.ucsd.edu/~ravir/papers/singlescat/scattering.pdf) derive a fast homogeneous point-light solution. The example's heterogeneous flow needs local density and shadow samples. [Godot](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/environment/volumetric_fog_process.glsl) evaluates the phase per light. [Unity HDRP](https://github.com/Unity-Technologies/Graphics/blob/master/Packages/com.unity.render-pipelines.high-definition/Runtime/Lighting/VolumetricLighting/VolumetricLighting.compute) separates direction-dependent shading from temporal history. This example evaluates the current field without history.
- [Teh et al., equation 2](https://imaging.cs.cmu.edu/adjoint_nonlinear_tracing/assets/AdjointNonlinearRayTracingAuthorCopy.pdf) describe the curved path in a varying index. Linearizing about the straight ray gives the remaining distance factor `1 − t/D`. Strong gradients need a curved-ray solver.
- [GPU Gems 2](https://developer.nvidia.com/gpugems/gpugems2/part-ii-shading-lighting-and-shadows/chapter-19-generic-refraction-simulation) checks a displaced sample against a mask. [Unreal](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-refraction-in-unreal-engine) uses a depth bias to suppress foreground bleed. Our tap weights use the available multisample depths and require no mask pass.
