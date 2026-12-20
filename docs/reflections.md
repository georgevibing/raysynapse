# Screen-space reflections

A photometric raster `gpu::Pipeline` can reflect what is already on screen in glossy surfaces: a wet street showing the robots walking on it, a polished floor under a lamp, a metal panel showing the room. The reflection is traced in the previous frame's image and blended with the environment and [room probe](local-probes.md) reflection, so where the trace finds nothing the surface keeps the reflection it had before. It runs on D3D12 and WebGPU from the same calls and is off by default.

## Turn it on

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality quality{.photometric = true};
quality.screenReflections = true; // Reserve the pass: four programs and a pyramid per view.
engine::gpu::Pipeline pipeline(scene, config, quality);

// Every frame. Strength 0 to 1; 0 draws exactly what a pipeline without the pass draws.
engine::gpu::Effects effects;
effects.reflections = 1;
effects.screenReflections.maxRoughness = .5f; // Rougher surfaces keep the environment only.
effects.screenReflections.maxDistance = 20;   // Metres along the ray.
effects.screenReflections.thickness = .3f;    // Metres a surface is assumed to extend behind its depth.
effects.screenReflections.edgeFade = .1f;     // Share of the image over which hits fade at its edges.
effects.screenReflections.quality = engine::gpu::ReflectionQuality::medium;
pipeline.draw(view, light, effects);
```

In CMake, stage the reflection programs beside the pipeline's:

```cmake
engine_stage_pipeline(my_game)
engine_stage_photometric(my_game)
engine_stage_reflections(my_game)
```

Try it in District: `DISTRICT=wet out/district/player/district.exe` on Windows, or `?district=wet` in the browser. The streets become wet asphalt at roughness 0.25 and reflect the walking robots and the blocks. See [District](../examples/district/README.md).

## Settings

| Setting | Unit and range | Default | What it does |
|---|---|---|---|
| `Quality::screenReflections` | on or off | off | Reserves the programs and a pyramid per view. Off, nothing is built or staged. |
| `Effects::reflections` | 0 to 1 | 1 | Strength of the traced reflection when reserved (on the DXR path it is the ray-traced reflection's strength, as before). 0 skips the trace and the pyramid. |
| `ScreenReflections::maxRoughness` | 0.05 to 1 | 0.5 | Surfaces at or above it keep the environment only. The trace fades out over the top quarter of the range. |
| `ScreenReflections::maxDistance` | 0.1 to 1000 m | 20 | Length of a ray in the world. Hits fade over the last fifth. |
| `ScreenReflections::thickness` | 0.01 to 100 m | 0.3 | How far behind its stored depth a surface counts as solid. Thicker joins more, but thin objects smear further. |
| `ScreenReflections::edgeFade` | 0.01 to 0.5 | 0.1 | Share of the image, from each edge, over which hits fade to the environment. |
| `ScreenReflections::quality` | `low`, `medium`, `high` | `medium` | Steps and refinements per ray: 16 and 4, 32 and 5, 64 and 6. |

A value outside its range throws `std::invalid_argument` naming the setting, for example `ScreenReflections::maxDistance must be 0.1 to 1000 metres`. `Effects::screenReflections` set away from its defaults without `Quality::screenReflections` throws `Effects::screenReflections requires Quality::screenReflections`. A refused draw leaves the pipeline as it was, and the next valid draw works.

Changing a `ScreenReflections` setting compiles and allocates nothing and keeps the temporal history. Changing `Effects::reflections` restarts the temporal history, as any other effect change does, so fade it over a few frames rather than switching it every frame.

## How it works

1. **Source.** After each frame's temporal resolve the pass builds a pyramid from the history image: half size, up to six levels, RGBA16F, each texel premultiplied by how much of it is covered by geometry (sky counts as empty). The history holds the exposed colour and the axial depth of each pixel. The pass keeps the camera, exposure gain and size of that frame per view, so the window and each [render target](display.md) trace their own previous frame.
2. **Trace.** In the next frame's scene pass, each opaque pixel below `maxRoughness` reflects the view ray about its normal and marches the reflected ray in the previous frame's image, in homogeneous screen coordinates so that perspective and orthographic cameras both work ([McGuire and Mara 2014](https://jcgt.org/published/0003/04/04/)). A step hits where the ray reaches a stored surface and is not yet `thickness` behind it; binary refinement then finds the crossing. Steps are dithered per pixel and per frame, so the temporal resolve averages them. Near grazing the ray must pass a surface by its own depth change over a pixel and a half, so a floor does not reflect itself through the jitter of its stored depth.
3. **Rough surfaces.** A mirror traces one ray. From roughness 0.2 four rays at half the steps fan out around the mirror direction by the lobe's tangent α = roughness², turning each frame. Each hit reads the pyramid at the level of a cone of that tangent at its image distance ([Uludag 2014](https://www.crcpress.com/GPU-Pro-5-Advanced-Rendering-Techniques/Engel/p/book/9781482208634)), so the reflection blurs with distance and roughness.
4. **Blend.** The confidence of a hit falls to zero over `edgeFade` at the image edges, over the last fifth of `maxDistance`, over the top quarter of the roughness range and where the pyramid is empty. With an environment the traced radiance replaces the environment's base-lobe reflection by that confidence; clear coat keeps the environment. Without one it adds the traced radiance times the split-sum weight of the base lobe ([Karis 2014](https://www.unrealengine.com/en-US/blog/physically-based-shading-on-mobile)). Either way the result is never brighter than the source times the Fresnel weight.

### One frame late

The source is the previous frame, traced through the previous camera. A moving object's reflection trails its image by one frame of its motion. Measured with a ball rolling at 2.4 m/s over a mirror: its reflection's centre is 4.4 px behind the analytic image, against 3.6 px for one frame of its motion. A cut, a size change, or a frame drawn for illuminance measurement or surface inspection gives the next frame no source: that frame keeps the environment, and the pass starts again from it.

### Fog

With [volumetric fog](fog.md) the history already contains fog, and the fog in front of the reflecting surface is applied again. The reflection is therefore darker than the true path through the fog. Measured with an absorbing fog of 0.08 per metre and the post 10 m away: the reflection is 23.5% darker than the post's true mirror image in the same fog. The pass accepts this rather than refusing fog; in light fog the error is proportional to the fog's density along the view ray. To avoid it lower `Effects::reflections` in dense fog.

### Choosing this method

| Method | Why not here |
|---|---|
| Stochastic ray reuse ([Stachowiak 2015](https://www.ea.com/frostbite/news/stochastic-screen-space-reflections)) | Best for rough surfaces, but needs a resolve pass and its own history to be stable. This pass uses the existing temporal resolve and one pyramid. |
| Hierarchical depth tracing ([Uludag 2014](https://www.crcpress.com/GPU-Pro-5-Advanced-Rendering-Techniques/Engel/p/book/9781482208634)) | Faster long rays, but needs a depth pyramid. The linear march fits the existing history, which already holds depth. The prefiltered colour pyramid from the same chapter is used for the cone. |
| Godot's screen-space reflections | Same ingredients: previous frame colour, a depth tolerance, an edge-margin fade and a roughness cutoff of 0.7. This pass uses a fade over the top of `maxRoughness` instead of a hard cut, and traces in the pixel shader rather than a separate pass. |
| Planar reflections | Exact for one plane, but redraws the scene. Out of scope. |
| Ray tracing | Available on Windows DXR through `Tracing`. Not available on WebGPU. |

## Cost

Indicative D3D12 GPU times on an RTX 4090 at 1672 × 941 from `kit-check --reflections-cost` (a build with `-DKIT_CHECK_COST=ON`; median of 300 frames after 60). The mirror or rough floor fills the lower half of the view; the GPU was shared with other work, so read them as indicative. WebGPU has no timestamps in this build and was not timed.

| Setting | Frame GPU time | Added |
|---|---|---|
| Not reserved | 0.075 ms | – |
| Reserved, strength 0 | 0.078 ms | 0.003 ms |
| `low`, mirror floor | 0.177 ms | 0.10 ms |
| `medium`, mirror floor (default) | 0.217 ms | 0.14 ms |
| `high`, mirror floor | 0.299 ms | 0.22 ms |
| `low`, roughness 0.4 | 0.415 ms | 0.34 ms |
| `medium`, roughness 0.4 | 0.559 ms | 0.48 ms |
| `high`, roughness 0.4 | 0.877 ms | 0.80 ms |

Rough floors cost more because from roughness 0.2 each pixel traces four rays at half the steps. Making the pipeline took 230 to 300 ms on the CPU clock with the pass reserved. The first pipeline of the run, without it, took 393 ms including warm-up, so the setup cost of the reservation was not separated.

**Memory.** Each view (the window and each render target) holds one pyramid: half its size, six levels, 8 bytes a texel. At 1920 × 1080 that is 5.5 MB, 2.7 bytes per full-size pixel. The constants are 128 bytes per view and frame in flight. The history is the temporal resolve's, which the pass only reads.

**What reruns.** With strength above 0 the pyramid is rebuilt from the history every frame: one compute dispatch per level. The trace runs in the scene pass for opaque glossy pixels only. Strength 0 skips both. A new view size makes a new pyramid on the next frame. `Quality::screenReflections` builds a reflecting variant of the scene program and two compute programs when the pipeline is created.

**Bindings.** On WebGPU the scene pass gains two sampled textures, one uniform buffer and one sampler, and no storage buffer: the stock scene layout goes from 7 to 9 of the 16 sampled textures a fragment stage may use, and the largest layout counted, with material maps, from 14 to 16, at the limit. On D3D12 the scene root signature gains one table of two shader resources (t9 and t10 in space1), one constant buffer (b2) and one static sampler (s3). Fog keeps binding 12 and t8, and binding 13 and t5 stay free for ambient occlusion.

## Which features work together

Checked in kit-check on both backends, each with a control: 1 and 4 scene samples, an environment, a perspective and an orthographic camera, render targets drawn in the same batch, cuts, volumetric fog (with the error above), refused settings and recovery, and the off path (strength 0 draws exactly what a pipeline without the pass draws). District draws it with GPU skinning, sun cascades in shadow pages, the bloom pyramid and a display target over 501 frames on both backends, with fixed exposure (`DISTRICT=manual,wet`) and no D3D12 debug messages.

Not checked: automatic exposure in motion (District's default; only drawn), HDR output, room probes (the traced reflection replaces the probe's base lobe the same way as the environment's), transparent surfaces (they are neither traced nor seen in reflections), and casters moved by a surface shader's vertex function.

These are refused when the pipeline is created, naming both settings:

| Combination | Why |
|---|---|
| `screenReflections` without `Quality::photometric` and `Tracing::raster` | The pass lives in the photometric raster programs |
| `screenReflections` with `Quality::atmosphere` | The atmosphere's programs do not read the pyramid |
| `screenReflections` with `Quality::alternateRaster` | A second profile would need its own variant |
| `screenReflections` with `sampleCutouts`, `jointFiltering` or `differentialMotion` | Those programs do not read the pyramid |
| `screenReflections` with `directionalRefinement` or a compact or hard `pageFilter` while `shadowPages` is set | Those page programs have no reflecting variant |

### Ambient occlusion

The trace returns its radiance and confidence before the environment block in `transport.slang`. Screen-space ambient occlusion, when it is merged, should scale the environment's share only: `specular = lerp(envSpecular * specularOcclusion, traced, confidence)`. A traced hit already shows what occludes it, so occluding it again would darken it twice. The merge needs the occlusion's binding (13 and t5 in space1, kept free) in the reflecting scene program, and one line where `reflectSpecular` is blended in `environment.slang`. On WebGPU the largest scene layout already uses 16 sampled textures with reflections, so the occlusion texture there needs a slot freed first, for example by reading the full-size history as level 0 of the pyramid instead of binding it separately.

## Limits

- **Thin objects smear.** A ray that passes behind an object thinner than `thickness` counts as a hit, so an 8 cm post reflected with the default 0.3 m draws wider in its reflection: in kit-check 344 red pixels fall outside its 592-pixel analytic reflection (58%), against a 0.5% limit ([parked](roadmap.md#parked-issues)). Lower `thickness` for scenes of thin objects; gaps behind thick objects then appear.
- **The far tip of a mirror reflection.** A ray that meets a surface within a pixel and a half of its silhouette misses it, so the last rows of a reflection from contact can fall short or jag by up to 8 px (the rest is within 1 px of the analytic image). Measured on the 1.6 m post: the last 4 of 117 rows ([parked](roadmap.md#parked-issues)).
- **Rough reflections keep the width of their object in a single frame.** The fan widens the reflection only after the temporal resolve averages it; one frame shows four shifted copies. Measured on a single frame of a roughness-0.4 floor, the edge is 28 px wide near contact and 28 px far from it, against a requirement to widen 1.5 times ([parked](roadmap.md#parked-issues)). With temporal sampling the reflection widens visibly and is stable: 0.66 SDR codes per-pixel deviation (99th percentile) over 30 frames.
- **Only what was on screen.** Objects outside the previous frame, behind others or off the image edges cannot be reflected; the reflection fades to the environment there.
- **Opaque only.** Transparent surfaces do not reflect and are not reflected.
- **Stock materials only.** Surfaces drawn by a [surface shader](shaders.md) keep the environment reflection: the material programs have no reflecting variant. They are still seen in other surfaces' reflections.
- **One frame late.** See [above](#one-frame-late).

## Check it

[kit-check](../examples/kit-check/README.md#screen-space-reflections) runs the measured checks on both backends: `kit-check <new folder> --reflections --debug` then `node examples/kit-check/check.mjs --reflections <folder>`, or `node examples/kit-check/check.mjs --reflections --web <player folder> <new folder>` in Chromium. The CPU tests in [reflections-tests.cpp](../engine/device/reflections-tests.cpp) march a synthetic depth image: a wall hit within a pixel in perspective and orthographic views, misses, a ray behind a thin post, and no floor self-hits with jittered depth.

See also [room probes](local-probes.md) for the environment reflection the trace blends with, and [the rendering paths](game-api.md).
