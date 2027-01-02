# Ambient occlusion

Ambient occlusion adds shade where a character’s feet meet the floor or a wall meets the ground. It darkens indirect light where nearby objects block it. With probes it can also trace the soft shadow that a small object casts in bounce light. Sunlight, local lights and glowing surfaces keep their brightness.

## Turn it on

**Ambient occlusion is off** to keep the frame short on small machines. In `raster.hpp` change the empty `{}` in the High row to `{.enabled = true, .quality = raysynapse::gpu::OcclusionQuality::high}`. Add `raysynapse_stage_ambient_occlusion(game)` to CMakeLists.txt. Append `OCCLUSION` inside all three `raysynapse_stage_material(...)` calls, keeping `VERTEX` on wobble. In your loop set `q.ambientOcclusion = true;` and `fx.ambientOcclusion = {.enabled = true, .quality = raysynapse::gpu::OcclusionQuality::high};`. Clear the enabled flag to stop. Remove the reservation on every tier to reclaim memory.

After rebuilding, look under a chair or at the bottom of a doorway. Check `rendering.ambientOcclusion` in the [starter state](../examples/starter/template/AGENTS.md).

### Use your own loop

Link `RaySynapse::device`. In CMake call `raysynapse_stage_pipeline(game)`, `raysynapse_stage_photometric(game)` and `raysynapse_stage_ambient_occlusion(game)`. If a custom surface uses `raysynapse_stage_material`, add `OCCLUSION` to that call too.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.ambientOcclusion = true;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

raysynapse::gpu::Effects fx;
fx.ambientOcclusion = {.enabled = true, .radius = .5f};
pipeline.draw(view, light, fx);
```

[District](../examples/district/main.cpp) stages these programs. Its browser build needs `-DDISTRICT_TRACED=ON`. Try a radius of one metre to reach across a kerb or a doorway.

### Controls

Set these fields in `fx.ambientOcclusion`. Start with `medium` for a walking character.

| Field | Default | What to change |
| --- | --- | --- |
| `enabled` | `false` | Set to `true` after reserving the effect |
| `radius` | 0.5 m | Use more than 0 and at most 16 metres. The reach on screen stops at a quarter of the view height |
| `strength` | 1 | Choose 0 to 1. Reduce it to lighten contact shade |
| `quality` | `medium` | Try `low` for speed, `high` for smoother shade or `traced` with probes |

### Contact shadows for probes

[Probes](indirect-light.md#light-a-level-with-probes) stand 0.75 m apart, so a ball or a table leg casts no shadow in their light. Set `.quality = raysynapse::gpu::OcclusionQuality::traced` to add it. Rays through the scene's meshes find what is close to a surface and how much of each glowing panel it sees. Objects outside the picture count too.

It needs `Quality::diffuseGrid` and active probes. Keep `fx.ambientOcclusion` enabled and set `fx.indirect = 0` or `fx.diffuseLight = raysynapse::gpu::DiffuseLight::off` to fall back to `high` in the same view. Restore `DiffuseLight::probes` and a positive indirect strength to trace again. Read `Pipeline::occlusionTraced()` after each draw to see which one ran. `radius` has no effect on rays. In the [light room](../examples/light-room/README.md) press **6** three times and look under the sphere.

Windows [hardware probes](indirect-light.md#try-hardware-tracing-for-probes) accelerate contact with [back-face retries](progress.md#look-past-a-close-back-face). [Compare both paths](../examples/sponza-gi/README.md#compare-hardware-and-software).

### Try one rectangular light

Rebuild player and shaders with `-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=ON`. Use traced contact, probes and automatic light points. After drawing, `pipeline.lightPoints().panel` reports separate visibility and bounce sampling. Watch the [moving block](../examples/kit-check/indirect-images.hpp) and the wall as tracing switches back to points.

Use one flat, one-sided emissive rectangle of two triangles, complete geometry, no local or point lights and over 230,400 pixels. Otherwise ordinary lighting applies. A fixed camera without jitter can also track a translating solid box.

### What it darkens

Ambient light, the environment, clear coat, [room probes](local-probes.md) and indirect light can all receive shade. A [screen reflection](reflections.md#ambient-occlusion) keeps the lighting at the reflected surface. Only the environment fallback receives contact shade at the mirror.

To combine reflections with occlusion in the [starter](../examples/starter/template/raster.hpp), stage `raysynapse_stage_reflections(game)` too. Change the `false` just before the occlusion settings in High to `true`. Rebuild and look for both `rendering.ambientOcclusion` and `rendering.screenReflections`. The [combined effects example](../examples/starter/README.md#check-the-combined-effects) includes a glossy floor, fog and a scene drawn at 67%.

### How it works

After a depth prepass, **light points** spread nearby shade across the picture. Check `pipeline.lightPoints().occlusion` after drawing. Direct3D 12 [shares samples between neighbours](progress.md#share-light-points-within-a-group). Vulkan and WebGPU read them directly. All three keep your ray count.

Set `fx.lightPoints = raysynapse::gpu::LightPoints::everyPixel;` to compare [one-frame-late](#limits) filtering. Traced light points also retain a field. After a cut, a full depth prepass lets the renderer refresh it immediately.

The [field](engineering/how-it-works.md#ambient-occlusion-on-visible-surfaces) survives rejected draws and failed resize allocations. After a late WebGPU allocation or submission error, recreate the pipeline and restore the scene.

## Cost

Panel sampling shares the traced buffers. Partial shadows can use a second ray. Fully open or blocked pixels store finer bounce light instead. Check the [newly exposed floor](progress.md#keep-the-moving-shadow-attached-to-the-floor) for flashes and dark streaks. Rebuild and restage all shaders together.

Light points need depth, three compute steps and about 6.5 bytes per scene pixel. At Medium on a MacBook Air they took [a third of the time](progress.md#shade-corners-at-a-few-points-without-a-trail) of [per-pixel shading](#limits), which needs two passes and about 12 bytes per pixel. The first draw allocates buffers. Lower resolution saves time and memory. Higher quality adds samples. On a MacBook Air at 1920 × 1080 `traced` adds [3 ms to probes in a room and 4.5 ms on a street](progress.md#trace-contact-from-light-points). District does not hold 60 frames a second with it.

A fresh `traced` view at light points needs about 9.5 bytes per pixel for history and scratch, saving 5.18 MB at 1920 × 1080 over per-pixel tracing. Count shared probe points separately. Check `pipeline.occlusionTraced()` and `pipeline.lightPoints().occlusion` after drawing.

A switch to rays at every pixel grows the scratch buffer to about 12 bytes per pixel including history. Direct3D 12 can wait for the GPU at that switch or on resize. WebGPU rebuilds the two compute bind groups. The larger scratch stays until the view releases its buffers or changes internal size. If a view will use both paths, warm it at the intended size with `fx.lightPoints = raysynapse::gpu::LightPoints::everyPixel;` and then with `raysynapse::gpu::LightPoints::automatic` before play.

Disabling the effect skips its passes and keeps existing buffers. If your game changes its quality level in play, set `Quality::ambientOcclusion` in every level and switch only the effect. The camera programs then stay the same. In a browser a level without it compiles others, and in one flight that held the page for 4 seconds. Remove the reservation from all tiers to release them on rebuild. Omitting the staging calls also reduces the browser download.

## Limits

Panel sampling is experimental. Moving shadows can lag and dark surfaces can look mottled. Rebuild with `-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=OFF` to restore defaults.

An object outside the screen or hidden behind the nearest surface cannot cast this shade. Animated characters cast no `traced` shadow. Give them [body shade](body-shade.md).

**These views look at every pixel:** `traced` in a view of up to 640 × 360 pixels, layer inspection, a view that has shown [layered terrain](terrain.md#layers) or a surface shader that cuts its own holes, and on Direct3D 12 a pipeline without [sun cascades](sun-shadows.md) or with widened thin parts. Once a pipeline has shown such a surface, it looks at every pixel until you make it again. With history, traced shade arrives one frame late and can trail behind a fast object. A newly revealed surface can get full indirect light for a frame.

**On a cut**, resize or first draw, [traced light points](progress.md#keep-contact-on-the-first-frame) use current depth at two thirds strength before returning to full strength. Fine shade can look coarse and a sudden increase in sunlight can take longer to reach a dark fold. Per-pixel tracing and views with a mirror still skip contact for one frame when the field resets.

Photometric raster supports one or four scene samples, single or temporal sampling, perspective and orthographic cameras, render targets, sun cascades, [fog](fog.md), vertex motion and skinning. The atmosphere can use occlusion on its own. [Skin](skin.md), [hair](hair.md), [eyes](eyes.md), [car paint](surfaces.md#car-paint-and-lacquer) and cloth receive it like any other surface. [Glass](surfaces.md) receives none. The shade at its pixels belongs to what is behind it. [Layered terrain](terrain.md#layers) contributes depth but receives no contact shade. Use a stock surface where it matters. HDR output and room probes with occlusion remain unverified.

## When it fails

- **A shader is missing.** Check the staging calls, including `OCCLUSION` on toon, dissolve and wobble. Keep `VERTEX` on wobble. Rebuild the player.
- **The pipeline rejects a combination.** Use `Quality::photometric` and `Tracing::raster`. Turn off the starter’s Enter switch. Use the soft page filter. Keep `alternateRaster`, `differentialMotion`, `jointFiltering`, `materialMaps`, `sampleCutouts`, `separateCoverage` and `directionalRefinement` off. Ordinary imported maps and material cutouts still work. See the [compatibility table](game-api.md#which-features-work-together).
- **The draw rejects a setting.** Reserve `Quality::ambientOcclusion` before constructing the pipeline. Correct the named field using the ranges above, then draw again. The last good frame remains available.
- **The effect is hard to see.** Check that the view has ambient, environment or bounce light. Try a stock material and a stationary camera for several frames.

[Compiled example](../examples/kit-check/occlusion.hpp) · [How traced was measured](progress.md#ground-small-things-in-probe-light) · [How this was measured](engineering/measurements.md#ambient-occlusion-74)
