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

To keep [diffuse light from nearby surfaces](indirect-light.md) on the same glossy floor, also call `engine_stage_indirect_light(my_game)`, reserve `Quality::indirectSurfaces` and supply the surfaces. Either staging order includes both camera programs. Leave `Quality::ambientOcclusion` off when using reflections.

Try it in District: `DISTRICT=wet out/district/player/district.exe` on Windows, or `?district=wet` in the browser. The streets become wet asphalt at roughness 0.25 and reflect the walking robots and the blocks. See [District](../examples/district/README.md).

## Settings

| Setting | Unit and range | Default | What it does |
|---|---|---|---|
| `Quality::screenReflections` | on or off | off | Reserves the programs and a pyramid per view. Off, nothing is built or staged. |
| `Effects::reflections` | 0 to 1 | 1 | Strength of the traced reflection when reserved (on the DXR path it is the ray-traced reflection's strength, as before). 0 skips the trace and the pyramid. |
| `ScreenReflections::maxRoughness` | 0.05 to 1 | 0.5 | Surfaces at or above it keep the environment only. The trace fades out over the top quarter of the range. |
| `ScreenReflections::maxDistance` | 0.1 to 1000 m | 20 | Length of a ray in the world. Hits fade over the last fifth. |
| `ScreenReflections::thickness` | 0.01 to 100 m | 0.3 | How far behind its stored depth a surface counts as solid. Thicker joins more, but objects thinner than it draw wider in their reflection. |
| `ScreenReflections::edgeFade` | 0.01 to 0.5 | 0.1 | Share of the image, from each edge, over which hits fade to the environment. |
| `ScreenReflections::quality` | `low`, `medium`, `high` | `medium` | Steps and refinements per ray: 16 and 4, 32 and 5, 64 and 6. |

A value outside its range throws `std::invalid_argument` naming the setting, for example `ScreenReflections::maxDistance must be 0.1 to 1000 metres`. `Effects::screenReflections` set away from its defaults without `Quality::screenReflections` throws `Effects::screenReflections requires Quality::screenReflections`. A refused draw leaves the pipeline as it was, and the next valid draw works.

Changing a `ScreenReflections` setting or, with `Quality::screenReflections` reserved, `Effects::reflections` compiles and allocates nothing and keeps the temporal history, so a strength change fades in over a few frames. Checked in kit-check: one frame after a change from 1 to 0.8, the rows no reflection reaches match the same frame at strength 1 exactly (0 codes; with a cut, 183). Without the reservation a change of `Effects::reflections` still restarts the history, as before.

## How it works

1. **Source.** After each frame's temporal resolve the pass builds a pyramid from the history image: half size, up to six levels, RGBA16F, each texel premultiplied by how much of it is covered by geometry (sky counts as empty). The history holds the exposed colour and the axial depth of each pixel. The pass keeps the camera, exposure gain and size of that frame per view, so the window and each [render target](display.md) trace their own previous frame.
2. **Trace.** In the next frame's scene pass, each opaque pixel below `maxRoughness` reflects the view ray about its normal and marches the reflected ray in the previous frame's image, in homogeneous screen coordinates so that perspective and orthographic cameras both work ([McGuire and Mara 2014](https://jcgt.org/published/0003/04/04/)). A step that reaches a stored surface is refined by bisection, and the refined sample must lie between the surface and `thickness` behind it; otherwise the ray passed behind something and the march goes on. Confidence falls from 1 to 0 across that window ([FidelityFX SSSR](https://gpuopen.com/fidelityfx-sssr/)), starting after the grazing margin below. Steps are dithered per pixel and per frame, so the temporal resolve averages them. Near grazing the ray must pass a surface by its own depth change over a pixel and a half, so a floor does not reflect itself through the jitter of its stored depth.
3. **Rough surfaces.** A mirror traces one ray. From roughness 0.2 four rays at half the steps spread over the cone of the lobe's tangent α = roughness² around the mirror direction: at radius α·√u with a stratified u and golden-angle turns, rotated each frame, so they cover the disc rather than its rim. Each hit reads the pyramid at the level of a cone of that tangent at its image distance ([Uludag 2014](https://www.crcpress.com/GPU-Pro-5-Advanced-Rendering-Techniques/Engel/p/book/9781482208634)), so the reflection blurs with distance and roughness.
4. **Blend.** The confidence of a hit falls to zero over `edgeFade` at the image edges, over the last fifth of `maxDistance`, over the top quarter of the roughness range and where the pyramid is empty. With an environment the traced radiance replaces the environment's base-lobe reflection by that confidence; clear coat keeps the environment. Without one it adds the traced radiance times the split-sum weight of the base lobe ([Karis 2014](https://www.unrealengine.com/en-US/blog/physically-based-shading-on-mobile)). Either way the result is never brighter than the source times the Fresnel weight.

### One frame late

The source is the previous frame, traced through the previous camera, rather than reprojected with motion vectors. A moving object's reflection trails its image by one frame of its motion. Measured with a ball rolling at 2.4 m/s over a mirror: its reflection's centre is 4.4 px behind the analytic image, against 3.6 px for one frame of its motion, and it leaves a trail of about 200 green pixels outside the exact ball, where the analytic ball under the same temporal resolve leaves 17 (limit 1.5 × 17 plus one frame of motion across the ball, 230 px). A moving glossy reflector, as opposed to a moving reflected object, is not tested. A cut, a size change, or a frame drawn for illuminance measurement or surface inspection gives the next frame no source: that frame keeps the environment, and the pass starts again from it.

### Fog

With [volumetric fog](fog.md) the history already contains fog, and the fog in front of the reflecting surface is applied again. The reflection is therefore darker than the true path through the fog. Measured with an absorbing fog only (extinction 0.08 per metre, albedo 0) and the post 10 m away; scattering fog was not measured: the reflection is 23.5% darker than the post's true mirror image in the same fog. The pass accepts this rather than refusing fog; in light fog the error is proportional to the fog's density along the view ray. To avoid it lower `Effects::reflections` in dense fog.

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

**Bindings.** On WebGPU the scene pass gains two sampled textures (14, 15), one uniform buffer (16) and one sampler (17), and no storage buffer. Counted from the camera pass layouts in `webgpu/transport.cpp` and `webgpu/terrain-layers.hpp`, fragment stage, against the limits of 16 sampled textures, 8 storage buffers and 4 bind groups:

| Configuration | Sampled (of 16) | Storage (of 8) | Groups |
|---|---|---|---|
| Photometric, no pages | 6 (group 0: 3, 4, 6; group 1: 0–2) | 3 (1, 5, 12) | 2 |
| + reflections | 8 | 3 | 2 |
| Shadow pages | 7 | 4 | 2 |
| Shadow pages + reflections | 9 | 4 | 2 |
| Terrain layers + pages | 11 | 5 | 3 |
| Terrain layers + pages + reflections | 13, the largest in this tree | 5 | 3 |
| Ambient occlusion (refused with reflections for now) | +0 | +1 (13) | – |
| Material lobes + pages | 14 | 4 (5 with ambient occlusion) | 4 |
| Material lobes + pages + reflections | 16, at the limit; refused | – | – |

On D3D12 the scene root signature gains one table of two shader resources (t9 and t10 in space1), one constant buffer (b2) and one static sampler (s3). Fog keeps binding 12 and t8; ambient occlusion takes storage binding 13 and t5 in space1, which do not collide.

**What is made per frame.** On WebGPU the scene bind group that holds the pyramid and the history is created every frame for each reflecting view, because the history image alternates; it is a small CPU object and was not cached.

## Which features work together

Checked in kit-check on both backends, each with a control: 1 and 4 scene samples, an environment, perspective cameras including one grazing the floor, orthographic cameras (see [Limits](#limits) for the grazing parallel view), render targets drawn in the same batch, cuts, volumetric fog (with the error above), refused settings and recovery, and the off path (strength 0 draws exactly what a pipeline without the pass draws). District draws it with GPU skinning, sun cascades in shadow pages, the bloom pyramid and a display target over 501 frames on both backends, with fixed exposure (`DISTRICT=manual,wet`) and no D3D12 debug messages.

Not checked: automatic exposure in motion (District's default; only drawn), HDR output, room probes (the traced reflection replaces the probe's base lobe the same way as the environment's), transparent surfaces (they are not traced; the history the trace reads already holds them composited over the opaque surface behind, so they are seen in reflections at that surface's depth, which was not measured), and casters moved by a surface shader's vertex function.

These are refused when the pipeline is created, naming both settings:

| Combination | Why |
|---|---|
| `screenReflections` without `Quality::photometric` and `Tracing::raster` | The pass lives in the photometric raster programs |
| `screenReflections` with `Quality::atmosphere` | The atmosphere's programs do not read the pyramid |
| `screenReflections` with `Quality::alternateRaster` | A second profile would need its own variant |
| `screenReflections` with `sampleCutouts`, `jointFiltering` or `differentialMotion` | Those programs do not read the pyramid |
| `screenReflections` with `directionalRefinement` or a compact or hard `pageFilter` while `shadowPages` is set | Those page programs have no reflecting variant |
| `screenReflections` with `Quality::ambientOcclusion` (the message says to turn one off) | No program both traces and applies the occlusion field yet, and the field must darken the environment fallback once and leave the traced reflection alone, which is not yet checked |
| `screenReflections` with `Quality::lobes` (the message names both and says to turn one off) | Material lobes use 14 sampled textures and all 4 bind groups on WebGPU, so the reflection history would take 16 of the 16 a stage allows, and lobed surfaces have no reflecting variant |

### Ambient occlusion

Ambient occlusion is refused together with screen-space reflections for now: `Quality::screenReflections cannot be combined with Quality::ambientOcclusion yet: turn one of them off`. In the occlusion programs the field multiplies the whole environment term, and with reflections the traced radiance is blended into that term, so the traced reflection would be occluded although it already shows what occludes it. A combined program should scale the environment's share only: `specular = lerp(envSpecular * specularOcclusion, traced, confidence)`. It needs a check that the fallback `(1 − confidence) · environment` is occluded exactly once. The bindings do not collide: occlusion is a storage buffer at binding 13 on WebGPU and t5 in space1 on D3D12.

## Limits

- **Thin objects draw a little wider.** One depth layer cannot tell an 8 cm post from a solid 0.3 m one: a ray that passes behind the post within `thickness` of its front counts as a hit. In kit-check 26 red pixels fall outside the post's 592-pixel analytic reflection (4.4%), against a 0.5% limit ([parked](roadmap.md#parked-issues); 58% before the refined sample was made exact). A thickness of 0.1 m leaves none outside (0.0%, reported). A block 1 m deep still stops rays at the default: 1.5% of its reflection shows the wall behind it (limit 5%), and 6.2% at 0.05 m. So lower `thickness` for scenes of thin objects, and keep it above the depth of the thickest objects that reflect.
- **Orthographic cameras below the floor.** An orthographic camera whose eye plane dips below the floor draws no floor below that row, with or without reflections: its parallel rays there meet the floor behind the camera. That is the camera's limit, not a reflection defect. kit-check's frozen orthographic view (eye 0.6 m high, 3.4° down, 5 m of image) is such a camera. Its reference draws a mirror image on those rows, so the check is recorded as not met: 108 of 168 rows missing, colour at 50% and 75% of the post's height 100% low. On the 59 rows where the floor is drawn the edges match the analytic image (0.00 px), a steeper parallel view measures within 0.15% in colour, and a perspective view from the same eye passes every check.
- **Floors must be glossy.** Surfaces at or above `maxRoughness` keep the environment. The starter's stock ground has roughness 0.9, so it shows no reflection; set the Ground material's `.roughness` to `.3f` in `host/world.hpp` for a reflective floor.
- **The far tip of a mirror reflection.** A ray that meets a surface within a pixel and a half of its silhouette misses it, so the last rows of a reflection from contact can fall short or jag by up to 8 px (the rest is within 1 px of the analytic image). Measured on the 1.6 m post: the last 4 of 117 rows ([parked](roadmap.md#parked-issues)).
- **Rough reflections are grainy.** Four rays per pixel cover the lobe, so a single frame is noisy and the temporal resolve averages it. Settled on a roughness-0.4 floor, the reflection of a post is one lobe that widens from 18 px at contact to 28 px far from it (10–90% edge, single frame), with one maximum across its width (largest rise after a fall 7.5% of the peak, limit 10%). After settling it shows a fine diagonal pattern across the lobe, speckled at its edge, and the per-pixel deviation over 30 frames is 1.36 SDR codes on D3D12 and 1.32 on WebGPU (99th percentile; limit 1.5, 0.67 before the rays covered the lobe). To avoid it, lower `maxRoughness` to 0.3: rougher surfaces then keep the environment reflection.
- **Only what was on screen.** Objects outside the previous frame, behind others or off the image edges cannot be reflected; the reflection fades to the environment there.
- **Opaque only.** Transparent surfaces do not reflect. They are seen in reflections as composited over the opaque surface behind them.
- **Stock materials only.** Surfaces drawn by a [surface shader](shaders.md) keep the environment reflection: the material programs have no reflecting variant. They are still seen in other surfaces' reflections.
- **One frame late.** See [above](#one-frame-late).

## Check it

[kit-check](../examples/kit-check/README.md#screen-space-reflections) runs the measured checks on both backends: `kit-check <new folder> --reflections --debug` then `node examples/kit-check/check.mjs --reflections <folder>`, or `node examples/kit-check/check.mjs --reflections --web <player folder> <new folder>` in Chromium. The CPU tests in [reflections-tests.cpp](../engine/device/reflections-tests.cpp) march a synthetic depth image: a wall hit within a pixel in perspective and orthographic views, misses, a ray behind a thin post, a ray 0.1 m behind a thin box that reaches the wall at a thickness of 0.05 m and stops on the box at 0.3 m, and no floor self-hits with jittered depth.

See also [room probes](local-probes.md) for the environment reflection the trace blends with, and [the rendering paths](game-api.md).
