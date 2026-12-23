# Ambient occlusion

Ambient occlusion adds shade where a character’s feet meet the floor or a wall meets the ground. It darkens indirect light where nearby objects block it. With probes it can also trace the soft shadow that a small object casts in bounce light. Sunlight, local lights and glowing surfaces keep their brightness.

## Turn it on

**Ambient occlusion is off** because contact shade arrives one frame late and trails behind fast, close objects. In `raster.hpp` change the empty `{}` in the High row to `{.enabled = true, .quality = engine::gpu::OcclusionQuality::high}`. Add `engine_stage_ambient_occlusion(game)` to CMakeLists.txt. Append `OCCLUSION` inside all three `engine_stage_material(...)` calls, keeping `VERTEX` on wobble. In your loop set `q.ambientOcclusion = true;` and `fx.ambientOcclusion = {.enabled = true, .quality = engine::gpu::OcclusionQuality::high};`. Clear the enabled flag to stop. Remove the reservation on every tier to reclaim memory.

After rebuilding, look under a chair or at the bottom of a doorway. Give the camera two frames to show the shade. Check `rendering.ambientOcclusion` in the [starter state](../examples/starter/template/AGENTS.md).

### Use your own loop

Link `engine::device`. In CMake call `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_ambient_occlusion(game)`. If a custom surface uses `engine_stage_material`, add `OCCLUSION` to that call too.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality q{.photometric = true};
q.ambientOcclusion = true;
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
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

[Probes](indirect-light.md#light-a-level-with-probes) stand 0.75 m apart, so a ball or a table leg casts no shadow in their light. Set `.quality = engine::gpu::OcclusionQuality::traced` to add it. Rays through the scene's meshes find what is close to each pixel and how much of each glowing panel it sees. Objects outside the picture count too.

It needs `Quality::diffuseGrid` and `DiffuseLight::probes`. Without them the same setting draws as `high`. Read `Pipeline::occlusionTraced()` after a draw to see which one ran. `radius` has no effect on rays. In the [light room](../examples/light-room/README.md) press **6** three times and look under the sphere.

### What it darkens

Ambient light, the environment, clear coat, [room probes](local-probes.md) and indirect light can all receive shade. A [screen reflection](reflections.md#ambient-occlusion) keeps the lighting at the reflected surface. Only the environment fallback receives contact shade at the mirror.

To combine reflections with occlusion in the [starter](../examples/starter/template/raster.hpp), stage `engine_stage_reflections(game)` too. Change the `false` just before the occlusion settings in High to `true`. Rebuild and look for both `rendering.ambientOcclusion` and `rendering.screenReflections`. The [combined effects example](../examples/starter/README.md#check-the-combined-effects) includes a glossy floor, fog and a scene drawn at 67%.

### How it works

The camera uses the previous frame’s depth to find nearby objects. Each view retains its own shade. With [temporal reconstruction](lighting-motion.md), occlusion follows the scene size and its subpixel shifts. Both `shared` and `supersampled` use the dimensions in `Pipeline::temporalState()`. The [engineering record](engineering/how-it-works.md#ambient-occlusion-on-visible-surfaces) explains the delay.

## Cost

Each active view makes two extra passes and uses about 12 bytes per scene pixel. The first draw allocates the buffers. Higher quality takes more samples. A smaller scene saves both work and memory. On the test PC `traced` cost less than `high`. On a MacBook Air it [costs more than the rest of the frame](progress.md#time-indirect-light-on-a-macbook-air) and does not hold 60 frames a second. A size change can make the renderer wait for the GPU while it replaces the buffers.

Disabling the effect skips both passes and keeps existing buffers. If your game changes its quality level in play, set `Quality::ambientOcclusion` in every level and switch only the effect. The camera programs then stay the same. In a browser a level without it compiles others, and in one flight that held the page for 4 seconds. Remove the reservation from all tiers to release them on rebuild. Omitting the staging calls also reduces the browser download.

## Limits

Contact shade arrives one frame late. Fast nearby objects can leave a trail. An object outside the screen or hidden behind the nearest surface cannot cast this shade. A newly revealed surface gets full indirect light until a matching view is available. Animated characters cast no `traced` shadow. If that delay affects play, turn the effect off. The scene keeps its ordinary lighting and cast shadows.

A first frame, a new size, changed occlusion settings, a camera jump or `view.cut = true` clears contact shade for a frame. A reset of shared temporal colour also clears it. Moving the shadow centre with the player keeps history.

Photometric raster supports one or four scene samples, single or temporal sampling, perspective and orthographic cameras, render targets, sun cascades, [fog](fog.md), vertex motion and skinning. The atmosphere can use occlusion on its own. [Layered terrain](terrain.md#layers) and [lobed materials](meshes.md#glass-cloth-and-brushed-metal) contribute depth but receive no contact shade. Use a stock surface where it matters. HDR output and room probes with occlusion remain unverified.

## When it fails

- **A shader is missing.** Check the staging calls, including `OCCLUSION` on toon, dissolve and wobble. Keep `VERTEX` on wobble. Rebuild the player.
- **The pipeline rejects a combination.** Use `Quality::photometric` and `Tracing::raster`. Turn off the starter’s Enter switch. Use the soft page filter. Keep `alternateRaster`, `differentialMotion`, `jointFiltering`, `materialMaps`, `sampleCutouts`, `separateCoverage` and `directionalRefinement` off. Ordinary imported maps and material cutouts still work. See the [compatibility table](game-api.md#which-features-work-together).
- **The draw rejects a setting.** Reserve `Quality::ambientOcclusion` before constructing the pipeline. Correct the named field using the ranges above, then draw again. The last good frame remains available.
- **The effect is hard to see.** Check that the view has ambient, environment or bounce light. Try a stock material and a stationary camera for several frames.

[Compiled example](../examples/kit-check/occlusion.hpp) · [How traced was measured](progress.md#ground-small-things-in-probe-light) · [How this was measured](engineering/measurements.md#ambient-occlusion-74)
