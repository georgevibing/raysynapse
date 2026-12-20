# Ambient occlusion

A photometric `gpu::Pipeline` can darken the light from the sky and from bounces where nearby geometry hides it: the floor under a character, the foot of a wall, the inside of a doorway. It never darkens the sun, local lights or emission. The default is off.

## Turn it on

```cpp
#include <engine/device/pipeline.hpp>

gpu::Quality quality{.photometric = true};
quality.ambientOcclusion = true; // Reserves it. Nothing runs until a frame asks for it.
gpu::Pipeline pipeline(scene, config, quality);

gpu::Effects effects;
effects.ambientOcclusion = {.enabled = true, .radius = .5f}; // Metres.
pipeline.draw(view, light, effects);
```

Link `engine::device` and stage the shaders with `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_ambient_occlusion(game)` in CMake. Surface shaders need their occlusion programs too: add `OCCLUSION` to each `engine_stage_material(game NAME toon SOURCE shaders/toon.slang OCCLUSION)`. A missing program throws at construction and names the file.

The [starter](../examples/starter/template/raster.hpp) and [District](../examples/district/main.cpp) leave it off, because with history a moving occluder leaves a trail (see [Cost and limits](#cost-and-limits)). To try it in the starter, add the staging lines above to `template/CMakeLists.txt` (`OCCLUSION` on toon, dissolve and wobble) and end the Medium and High entries of `levels` in `raster.hpp` with an occlusion setting:

```cpp
{1024, .15f, true, 3, 512, 40, 0, .01f, {.enabled = true}},
{2048, .15f, true, 4, 1024, 80, 0, .01f, {.enabled = true, .quality = engine::gpu::OcclusionQuality::high}}
```

In District, add `engine_stage_ambient_occlusion(district)` to its `CMakeLists.txt`, `quality.ambientOcclusion = true;` where it builds its `Quality`, and `effects.ambientOcclusion = {.enabled = true, .radius = 1};` where it builds its `Effects`. A metre reaches across a kerb and a doorway.

## What it darkens

| Light | Darkened |
|---|---|
| `Lighting::ambient` | Yes |
| The environment (`Quality::environment`, the atmosphere's sky) | Yes, including its reflections and clear coat. Reflections take the same factor as diffuse light, with the bounce colour of the base colour: a crude specular occlusion |
| [Room probes](local-probes.md) | Yes, by the same factor. Not yet run on hardware |
| One-bounce light (`Effects::indirect`) | Yes. Not yet run on hardware |
| The sun, local lights and emission | No |

With `Lighting::ambient`, the environment and bounce at zero, a frame is the same with occlusion on and off, byte for byte.

## Controls

Every field is in `gpu::AmbientOcclusion`. Rejected values throw `std::invalid_argument` naming the field. The previous frame stays drawable.

| Field | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `enabled` | | `false` | | Off records nothing. A view that never turned it on allocates nothing; one that did keeps its buffers until it is resized or the pipeline is destroyed |
| `radius` | m | 0.5 | (0, 16] | Geometry further than this from a surface does not darken it. 0.5 m suits a person-sized scene: a foot on a floor, a chair against a wall. Occluders fade out between 0.9 and 1.1 times the radius |
| `strength` | | 1 | [0, 1] | 1 applies the whole term, 0 none |
| `quality` | | `medium` | `low`, `medium`, `high` | Directions × steps per pixel on each side: 2 × 4, 3 × 6, 4 × 10 |

On the screen a radius never reaches further than a quarter of the view's height, so a large radius close to the camera costs no more than a small one.

## How it works

The pass follows ground-truth ambient occlusion (GTAO, [Jimenez et al. 2016](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf)) as [Intel's XeGTAO](https://github.com/GameTechDev/XeGTAO) implements it, with three differences listed below.

1. The camera pass writes depth as before. With `Quality::ambientOcclusion` the depth buffer is created readable (D3D12 `R32_TYPELESS`; WebGPU stores it instead of discarding it). At 4× samples the pass reads sample 0 of depth and motion, so occlusion is per pixel, not per sample.
2. After the camera pass, a compute pass finds, for each pixel and each of a few directions about the view vector, the highest horizon on either side within the radius. It integrates cosine-weighted visibility in closed form between the two horizons and divides by the same integral with nothing above the surface, so a flat open plane gives exactly 1 at every pixel and every angle. Depth is read bilinearly where the four pixels around a sample lie on one plane and from the nearest pixel at an edge, so samples stay on the surface. The normal comes from depth, from the side that predicts the centre better, so a crease or a silhouette does not bend it.
3. A second compute pass filters 5 × 5 pixels with weights that respect depth and normal edges and cancel the 4 × 4 noise pattern. With temporal sampling it blends the view's last field, found through the camera motion and depth, clipped to what this frame's neighbourhood allows. A surface whose depth does not match starts again. Up to 15 frames are blended. The pass also stores the camera that made the field.
4. The next frame's camera pass reads that field through the motion of each surface, tests its depth and scales the ambient, environment, probe and bounce light by the multiple-bounce fit of Jimenez et al. (equation 10) for the surface's base colour, so a white corner does not go grey. At 4× samples, where none of the four nearest field pixels has the surface's depth, the closest in depth of the nine around it is used, so no light outline appears between an object and its contact shadow.

Occlusion is one frame late: the field computed after frame n lights frame n + 1. This avoids a second depth pass. A moving object's contact shadow therefore trails it by one frame. A revealed surface whose depth does not match is lit fully for that frame, never darkened. The window and each render target keep their own field.

| On this frame | What it shows | Cost |
|---|---|---|
| Nothing changed but the camera and objects | Last frame's field through each surface's motion, blended with earlier fields under temporal sampling | Two dispatches |
| The renderer restarted motion: a change of lighting, of `Effects` other than the sun map's `center` and `extent`, of the lens, or anything else that clears the colour history | Last frame's field, found by projecting each surface's world position with the camera stored in the field, since motion is zero on such a frame. No blending: the new field is this frame's alone, and its noise pattern stays still | Two dispatches, without the history read |
| A cut: the view's first frame, `ViewInput::cut`, `Pipeline::reset()`, a new size or settings, a render target's first frame, or a camera jump of more than 0.25 m or about 20° | No occlusion. The next frame has it again | Two dispatches |

A frame on which the renderer restarts motion shows one frame's field. Moving `Effects::center` with a walking player does not restart it, so a walking game blends the field on every frame, and the trail behind a moving occluder that blending leaves (see [Cost and limits](#cost-and-limits)) is there whenever something moves. In kit-check, a ball rolling past a camera with the centre following it measures the same as with a fixed centre.

### Why GTAO

| Approach | Used by | Result here |
|---|---|---|
| The near-field obscurance kernel in `shaders/obscurance.slang` | Application passes in this repository | Point samples in a sphere, no cosine weight. It has no reference to match and darkens open planes at grazing angles |
| Scalable Ambient Obscurance ([McGuire et al. 2012](https://research.nvidia.com/publication/2012-06_scalable-ambient-obscurance)) | Many engines since 2012 | Cheaper per sample, but an obscurance estimate with a tuned falloff. The 90° crease would be matched by tuning, not by construction |
| GTAO (chosen) | Call of Duty, XeGTAO, Unreal Engine's GTAO option | Horizon integration has a closed-form cosine weight, so a double-precision reference with the same depth image decides the error. The crease is within 0.035 of it on both backends |

Differences from XeGTAO: slices turn about the view vector, not the screen normal, so wide views stay unbiased away from the centre; each pixel is divided by its open-plane integral (above); and the field is applied in the next frame's camera pass instead of a separate composite, so only ambient terms are touched. XeGTAO's bent normals and specular occlusion are not exported.

## Cost and limits

Two compute dispatches per view and frame, after the camera pass. GPU time of the camera pass with the occlusion passes, from timestamps in a benchmark build at 1672 × 941 on an RTX 4090 under D3D12, a wall and floor filling the view, two runs. Indicative: the cost grows with the pixels covered and does not depend on the scene's triangles.

| Tier | Directions × steps | Added GPU time |
|---|---|---|
| Off, or not reserved | | 0 (camera pass 0.07–0.08 ms either way) |
| `low` | 2 × 4 | 0.45–0.46 ms |
| `medium` (default) | 3 × 6 | 0.82–0.85 ms |
| `high` | 4 × 10 | 1.48–1.55 ms |

Browser times were not measured. Re-measured on 20 December 2026 after the reset handling, two runs each: low 0.46–0.47 ms, medium 0.83–0.86 ms and high 1.47–1.52 ms with history; with motion restarted every frame, medium 0.83–0.87 ms and high 1.50–1.60 ms, the same within noise.

- Off costs nothing: with `Quality::ambientOcclusion` false the stock programs, root signature and bind groups are unchanged, and kit-check, stage-check, the starter and District draw the same bytes as before. With it reserved but `Effects::ambientOcclusion.enabled` false a view records no extra pass and allocates nothing new.
- Each view that turns it on holds 12 bytes a pixel: one 4-byte horizon buffer and two 4-byte fields, plus 128 bytes each for the stored camera, made on first use and again on a resize. 24.9 MB at 1920 × 1080. Turning it off keeps them; resizing a view replaces them and drains the GPU once.
- Download: the occlusion programs add to a browser player's preloaded `.data`, whether or not the player's quality uses them: 384 KB for District and 916,776 bytes for the starter when they stage them (measured in a fresh game with the lines above), the starter's 14 programs including 4× and atmosphere variants it never draws. Stage only the variants a host uses. The staging command empties `<target>-shaders` when the target links, so a program the host stops staging is not preloaded.
- Screen-space: geometry off the screen or behind the nearest surface does not occlude. A pillar just out of view stops darkening the floor beside it. Near the side of the screen a turning camera shows this most.
- Moving objects: occlusion is one frame late, and with temporal blending the field keeps a moving occluder's shadow for up to 15 frames. In kit-check, over six checkpoints and outside a 135-pixel strip at each side, a pan with a 2 cm sideways move a frame leaves 423 pixels more than 2 codes darker than the same frame held still, at most 5; a ball rolling 1 cm a frame leaves 12,196, at most 26, and 11,895, at most 20, while the camera pans. Before 20 December 2026, when a moving `Effects::center` restarted motion every frame, the roll left 1,680, at most 20: the one-frame lag alone. A moving centre now keeps history, so a walking game measures as above. A still view keeps every pixel but one within 1 code over 120 frames. These fail the moving-object limits: the trail and the one-frame lag both block the claim. A field without history of its own shortened the trail but varied the still view by more than its bound, and was not kept (see the test log). See the [parked entries](roadmap.md#parked-issues).
- Photometric raster only. Each of these throws at construction naming both settings: `Tracing::automatic` or `Tracing::required`, `Quality::alternateRaster`, `Quality::differentialMotion`, `Quality::jointFiltering`, `Quality::materialMaps` (live map replacement with `setMaterialMaps`; imported albedo, normal and ORM maps work), `Quality::sampleCutouts`, `Quality::separateCoverage`, `Quality::directionalRefinement` or `PageFilter::compact` or `hard`. [Textured terrain layers](terrain.md#layers) (`terrain_layers` in `Quality::shaders`) work with it, but layered ground gets no contact shade; stock-material terrain does; terrain still occludes other objects, because the horizon search reads its depth. Without photometric raster it throws `Quality::ambientOcclusion requires Quality::photometric`, and `Effects::ambientOcclusion` without the reservation throws `Effects::ambientOcclusion requires Quality::ambientOcclusion`.
- Works with 1× and 4× samples, perspective and orthographic cameras, temporal or single sampling, the atmosphere, sun cascades and shadow pages, volumetric fog (`Quality::fogTile`), render targets, surface shaders that move vertices, bends (`Quality::computeBend`), cutouts (`Material::cutoff`), CPU and GPU skinning and Stage edits. A moved or bent surface is occluded where it is drawn.
- Not with `Quality::screenReflections` yet: the pair throws at construction, `Quality::screenReflections cannot be combined with Quality::ambientOcclusion yet: turn one of them off`. No program both traces reflections and applies the field, and the field must darken the environment fallback once and leave the traced reflection alone, which is not yet checked. See [screen-space reflections](reflections.md#which-features-work-together).
- [Material lobes](meshes.md#glass-cloth-and-brushed-metal) (`Quality::lobes`) work with it, but lobed surfaces are not occluded: the lobe programs have no occlusion term. Stock surfaces in the same frame are occluded as without lobes, within 1 code, and a blended surface drawn after glass is occluded as it is without the glass. Kit-check `--lobes` measures all three on D3D12 and WebGPU. On WebGPU the lobed pass reads one more storage buffer for the field.
- Turning it on changes `Effects`, so like any other effect change it starts the view's colour history again for one frame.
- HDR output (`Pipeline::setOutput({.hdr = ...})`) with occlusion has not been run.

## Recovery

Set `effects.ambientOcclusion.enabled = false` to draw the next frame without it. A rejected setting throws before anything is recorded and the last frame stays presentable.

## Tests

- `engine-ambient-occlusion-tests` checks the settings, the history, reset and cut rules, the constants the devices upload, and the horizon kernel against a double-precision reference that marches cosine-weighted rays through the same depth image: an open plane from 90° down to 5°, also for each pixel on its own and beside the sky, a 90° crease, a thin post in front of a far wall and an orthographic view. The reference reads the same depth model as the kernel, so it checks the integration, not the depth reconstruction. It runs in `make check`.
- `kit-check <new folder> --occlusion --debug` then `node examples/kit-check/check.mjs --occlusion <folder>` checks the GPU on Windows. `node examples/kit-check/check.mjs --occlusion --web <player> <new folder>` checks Chromium. Both measure an open plane at four angles, a crease in perspective, orthographic and at 4× against the CPU reference, the halo beside a thin post, direct light alone at 1× and 4× and with a local light, a still view, a pan and a rolling ball against the same frames held still, each with a fixed and with a moving `Effects::center` (which must measure the same), each kind of cut, the contact under a ball at 1× and 4×, a surface moved by its vertex function and a bent stalk against the same shapes placed there, the atmosphere, sun cascades, volumetric fog, a render target, a surface shader, layered terrain (unchanged by occlusion while the wall and ball beside it darken), the low and high tiers and every refused combination. The still view, the pan and the rolls fail their frozen limits and are parked: the check prints each one with its recorded figure and its limit, and names a figure above its record as a regression. It exits with an error while any limit fails.
- `kit-check <new folder> --terrain --debug` (or `--web`) ends its Stage mode with a trench 3 m wide and a cliff 8 m high in a stock material, drawn with occlusion off and on: at least 1,000 pixels must be 3 codes darker and none lighter. 20,173 pixels on D3D12 and 20,172 in Chromium, at most 19 codes, in the trench and at the cliff's foot. The layered ground in `--occlusion` stays byte-identical with occlusion on.
