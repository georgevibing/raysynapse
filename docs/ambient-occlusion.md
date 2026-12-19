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

The [starter](../examples/starter/template/raster.hpp) turns it on in Medium and High through `raster::Level::occlusion`, High with the high tier. [District](../examples/district/main.cpp) uses a radius of 1 m so the foot of each building and kerb darkens.

## What it darkens

| Light | Darkened |
|---|---|
| `Lighting::ambient` | Yes |
| The environment (`Quality::environment`, the atmosphere's sky) and [room probes](local-probes.md) | Yes |
| One-bounce light (`Effects::indirect`) | Yes |
| The sun, local lights, emission and reflections | No |

With `Lighting::ambient`, the environment and bounce at zero, a frame is the same with occlusion on and off, byte for byte.

## Controls

Every field is in `gpu::AmbientOcclusion`. Rejected values throw `std::invalid_argument` naming the field. The previous frame stays drawable.

| Field | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `enabled` | | `false` | | Off records nothing and allocates nothing for the view |
| `radius` | m | 0.5 | (0, 16] | Geometry further than this from a surface does not darken it. 0.5 m suits a person-sized scene: a foot on a floor, a chair against a wall. Occluders fade out between 0.9 and 1.1 times the radius |
| `strength` | | 1 | [0, 1] | 1 applies the whole term, 0 none |
| `quality` | | `medium` | `low`, `medium`, `high` | Directions × steps per pixel on each side: 2 × 4, 3 × 6, 4 × 10 |

On the screen a radius never reaches further than a quarter of the view's height, so a large radius close to the camera costs no more than a small one.

## How it works

The pass follows ground-truth ambient occlusion (GTAO, [Jimenez et al. 2016](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf)) as [Intel's XeGTAO](https://github.com/GameTechDev/XeGTAO) implements it, with three differences listed below.

1. The camera pass writes depth as before. With `Quality::ambientOcclusion` the depth buffer is created readable (D3D12 `R32_TYPELESS`; WebGPU stores it instead of discarding it). At 4× samples the pass reads sample 0 of depth and motion, so occlusion is per pixel, not per sample.
2. After the camera pass, a compute pass finds, for each pixel and each of a few directions about the view vector, the highest horizon on either side within the radius. It integrates cosine-weighted visibility in closed form between the two horizons and divides by the same integral with nothing above the surface, so a flat open plane gives exactly 1 at every pixel and every angle. Depth is read bilinearly where the four pixels around a sample lie on one plane and from the nearest pixel at an edge, so samples stay on the surface. The normal comes from depth, from the side that predicts the centre better, so a crease or a silhouette does not bend it.
3. A second compute pass filters 5 × 5 pixels with weights that respect depth and normal edges and cancel the 4 × 4 noise pattern. With temporal sampling it blends the view's last field, found through the camera motion and depth, clipped to what this frame's neighbourhood allows. A surface whose depth does not match starts again. Up to 15 frames are blended.
4. The next frame's camera pass reads that field through the motion of each surface, tests its depth and scales the ambient, environment, probe and bounce light by the multiple-bounce fit of Jimenez et al. (equation 10) for the surface's base colour, so a white corner does not go grey.

Occlusion is one frame late: the field computed after frame n lights frame n + 1. This avoids a second depth pass. A revealed surface whose depth does not match is lit fully for that frame, never darkened. The first frame of a view, `ViewInput::cut`, a size change, new settings, `Pipeline::reset()` or a jump of the camera by more than 0.25 m or about 20° in one frame draws one frame without occlusion. A change of lighting or of other effects keeps the field, because it depends on depth alone. The window and each render target keep their own field.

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

Browser times were not measured.

- Off costs nothing: with `Quality::ambientOcclusion` false the stock programs, root signature and bind groups are unchanged, and kit-check, stage-check, the starter and District draw the same bytes as before. With it reserved but `Effects::ambientOcclusion.enabled` false a view records no extra pass and allocates nothing.
- Each view that turns it on holds 12 bytes a pixel: one 4-byte horizon buffer and two 4-byte fields, made on first use and again on a resize. 24.9 MB at 1920 × 1080. Resizing a view replaces them and drains the GPU once.
- Screen-space: geometry off the screen or behind the nearest surface does not occlude. A pillar just out of view stops darkening the floor beside it. Near the side of the screen a turning camera shows this most.
- Where a floor seen at a grazing angle meets the sky or the far clip plane, its last rows darken: by up to 3% at 15° and 5% at 5°. See the [parked entry](roadmap.md#parked-issues).
- Moving objects: occlusion is one frame late and the field blends up to 15 frames. In kit-check's pan, 19 to 89 pixels at each checkpoint, next to a moving card and ball, end more than 2 codes darker than the same view held still, at most 5 codes. A still view keeps every pixel but one within 1 code over 120 frames.
- On moving skinned characters the field is sensitive to small differences in depth and motion: District's GPU and CPU posing, which differ by at most one level without occlusion, differ by 2–30 codes in up to 7400 pixels with it. See the [parked entry](roadmap.md#parked-issues).
- Photometric raster only. Each of these throws at construction naming both settings: `Tracing::automatic` or `Tracing::required`, `Quality::alternateRaster`, `Quality::differentialMotion`, `Quality::computeBend`, `Quality::jointFiltering`, `Quality::materialMaps`, `Quality::sampleCutouts`, `Quality::separateCoverage`, `Quality::directionalRefinement` and `PageFilter::compact` or `hard`. Without photometric raster it throws `Quality::ambientOcclusion requires Quality::photometric`, and `Effects::ambientOcclusion` without the reservation throws `Effects::ambientOcclusion requires Quality::ambientOcclusion`.
- Works with 1× and 4× samples, perspective and orthographic cameras, temporal or single sampling, the atmosphere, sun cascades and shadow pages, render targets, surface shaders, cutouts (`Material::cutoff`), CPU and GPU skinning and Stage edits.
- Turning it on changes `Effects`, so like any other effect change it starts the view's colour history again for one frame.

## Recovery

Set `effects.ambientOcclusion.enabled = false` to draw the next frame without it. A rejected setting throws before anything is recorded and the last frame stays presentable.

## Tests

- `engine-ambient-occlusion-tests` checks the settings, the history rules, the constants the devices upload, and the horizon kernel against a double-precision reference that marches cosine-weighted rays through the same depth image: an open plane from 90° down to 5°, also for each pixel on its own, a 90° crease, a thin post in front of a far wall and an orthographic view. It runs in `make check`.
- `kit-check <new folder> --occlusion --debug` then `node examples/kit-check/check.mjs --occlusion <folder>` checks the GPU on Windows. `node examples/kit-check/check.mjs --occlusion --web <player> <new folder>` checks Chromium. Both measure an open plane at four angles, a crease in perspective, orthographic and at 4× against the CPU reference, the halo beside a thin post, direct light alone, a still view for 120 frames, a 120-frame pan with a sideways move against the same views held still, the atmosphere, sun cascades, a render target, a surface shader and the refused combinations.
