# Screen-space reflections

A moving lamp can leave the screen and stay in a polished floor. Supply the floor as a rectangle for a mirrored view. A glass lens can transmit the scene in the same build. Both players can fall back to a screen trace, a [room probe](local-probes.md) and the sky.

## Turn it on

**Screen-space reflections are off** because they cost another surface draw and can lose moving objects outside the view. In `raster.hpp` replace High with `{2048, .15f, true, 4, 1024, 80, 0, .01f, true}`. Add `engine_stage_reflections(game)` to CMakeLists.txt. Lower the floor's roughness below the `.5f` cutoff. In your loop set `q.screenReflections = true;` and `fx.reflections = 1;`. Keep glass and occlusion enabled. Zero strength restores the baked reflection.

This first setup uses the screen alone. Try `.3f` for Paving in the yard. The legacy Ground in `host/world.hpp` appears only without a level. Leave `switchQuality = false`. Rebuild with `./dev check --all --json`, select High and look for the two lamp reflections on the paving. The wheel reflection can be faint. In [District](../examples/district/README.md), set the environment variable `DISTRICT=wet` before launch or add `?district=wet` to the browser address.

### In your own loop

Stage these programs for your game target in CMake.

```cmake
engine_stage_pipeline(my_game)
engine_stage_photometric(my_game)
engine_stage_reflections(my_game)
```

Reserve the effect when you create the pipeline. Choose its strength each frame.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality q{.photometric = true};
q.screenReflections = true;
const engine::gpu::ReflectionPlane floor[]{
    {.center = {0, 0, 0}, .halfExtent = {14, 14}, .maxRoughness = .35f}
};
q.reflectionPlanes = floor;
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
fx.reflections = 1;
fx.screenReflections.maxRoughness = .5f;
fx.screenReflections.quality = engine::gpu::ReflectionQuality::medium;
pipeline.draw(view, light, fx);
auto active = pipeline.reflectionState();
auto name = engine::gpu::reflectionName(active.technique);
```

The pipeline copies the rectangles during construction. Each centre and pair of positive half extents is in metres. The front normal defaults to +Y and the first axis to +X. Supply perpendicular unit vectors in `normal` and `tangent` for a wall. The other axis is their cross product. Both the rectangle and the view must allow the material's roughness.

### Settings

Set the last five fields on `fx.screenReflections`.

| Field | Default | Range and effect |
|---|---|---|
| `fx.reflections` | 1 | Strength from 0 to 1. Zero skips the effect. On DXR this controls ray-traced reflections. |
| `maxRoughness` | 0.5 | 0.05 to 1. Surfaces at or above this value keep the environment. |
| `maxDistance` | 20 m | 0.1 to 1000 m. Reflections fade near the end of this distance. |
| `thickness` | 0.3 m | 0.01 to 100 m. How far an object is assumed to extend behind its visible surface. |
| `edgeFade` | 0.1 | 0.01 to 0.5. Fraction of the image over which the reflection fades at each edge. |
| `quality` | `medium` | `low`, `medium` or `high`. Higher settings search more finely for a hit. |

### Ambient occlusion

To add [contact shade](ambient-occlusion.md), stage `engine_stage_ambient_occlusion(my_game)` and add `OCCLUSION` to each `engine_stage_material` call. Set `q.ambientOcclusion = true` before construction and `fx.ambientOcclusion.enabled = true` before drawing. Contact shade affects environment reflections. A screen hit already carries the shade at its own surface. The mirrored camera reuses the shadows and lights without another contact-shade pass.

For [indirect light](indirect-light.md) from nearby panels, stage `engine_stage_indirect_light(my_game)`, reserve `q.indirectSurfaces` and supply the panels. If you use the diffuse grid, stage that grid last.

### Check it

Run `node examples/starter/review/tier.mjs ../my-game --compose` from the renderer root with a fresh starter. The [replay](../examples/starter/README.md#check-the-combined-effects) combines reflections with glass, contact shade, fog and [temporal reconstruction](lighting-motion.md) at 67%. Add `--native --four --screen` to try four scene samples at native resolution on the shared path. On both players look for `rendering.screenReflections` and `rendering.ambientOcclusion` set to true. The scene draws at the requested scale. The mirrored floor draws the current scene. The screen trace reads the previous image at output size.

After a draw, `pipeline.temporalState().technique` tells you which history fits. The starter reports `rendering.temporal` as `supersampled` with the larger history or `shared` with output-sized history. Fine lines can look softer on the fallback. Reflections remain enabled in both cases. Read `pipeline.reflectionState().technique` for the floor itself. The combination to look for at High is `planar` and `supersampled`. A moving view or a glass draw keeps stationary coverage at `none`. At 67%, [the reflected lamp](progress.md#combine-a-mirrored-floor-with-67-history) can shimmer at the rim even when its centre stays bright.

## Cost

Each window or render target reserves about 13.3 bytes per output pixel, or 26.4 MiB at 1920 × 1080. The pass reuses the camera attachments. Resizing recreates the view resources. Changing strength or march quality keeps the reservation.

### Tiers

**Shared screen trace.** Both players need a photometric raster pipeline. At High, [Meridian took about 1.4 ms GPU](progress.md#final-reflection-budgets) and District exceeded the CPU budget. Start at `medium` and try `low` if the floor slows the game down. At zero strength the pipeline skips both the search and the image copies. To free the reservation, recreate the pipeline with `q.reflectionPlanes = {};` and `q.screenReflections = false;`.

**Mirrored view.** Supply a plane and choose `automatic`. The nearest eligible rectangle gets one extra scene draw. Medium draws at half width and height over 75% of the range. High draws at three quarters over the full range. Low, a missing plane or a view over the memory budget uses the shared screen trace. At 1080p allow another 28.2 MiB for a compact mirror, 75.1 MiB for the combined WebGPU pass or 89.0 MiB at four samples. The cap is 128 MiB per view. At 1080p High the [median GPU cost ranged from 0.56 to 1.46 ms](progress.md#final-reflection-budgets). District still exceeded 0.30 ms CPU and WebGPU allocates pass handles. With [both effects at 67%](progress.md#combine-a-mirrored-floor-with-67-history), the High mirror and larger history together added about 0.62–0.66 ms GPU. District added 0.46 ms CPU on Windows. Ray queries and triangle traversal remain [experiments](progress.md#reflect-a-lamp-beyond-the-screen).

## Limits

- **Moving sources.** Curved glossy surfaces and the screen fallback still lose moving objects that leave the screen. A plane needs matching flat geometry. A roughness map or a hidden draw can still cost a mirrored view.
- **Off screen.** Set `q.environment` for the sky, `q.probeEnvironment` for a room bake of the same size, and `fx.probes` for the box. A miss shows the corrected room inside the box and the sky outside. A bake contains only the light captured at bake time.
- **Glass.** The glass and the floor behind it reflect at their own depths. A lit lens can show bright flecks while moving. With a parallel camera the glass keeps the room or sky. The mirrored camera draws a glass object as an opaque surface. It cannot show transmission through stacked panes. Surface shaders can supply a normal and roughness too.
- **Thin objects.** The screen can hide a back face. The size estimate can still miss a long, narrow object. A stable mirror traces more accurately than a jittered view.
- **Rough surfaces.** The screen trace can show diagonal grain. A mirrored view can show steps along a soft reflection as the object moves. Try `maxRoughness = .3f` to leave rougher surfaces to the environment.

In [Meridian](progress.md#keep-the-lamp-in-the-floor) the lit lens still differs from the ray reference. Choose the `glass` build to isolate transmission.

### Read the result

After each view, read `reflectionState()` or the starter's `rendering.reflectionTechnique` and `rendering.reflectionProbe`. A mirrored view reports `planar` and a zero-based `plane` index. With no mirror the index is `UINT32_MAX`. The shared tier reports `screen`, even when a pixel falls back to the room or sky. Use `q.reflectionTechnique = engine::gpu::ReflectionTechnique::screen;` to force this path. With the effect disabled the technique is `off`. A rejected request leaves the previous state intact. Prepare a replacement pipeline before releasing the old one.

### One frame late

On the screen path a moving object's reflection follows one frame behind. A cut, resize or reset of shared temporal history leaves the view with the environment reflection for one frame while the next source is prepared.

### Fog

[Volumetric fog](fog.md) can darken a reflection twice. Lower `fx.reflections` in dense fog.

### Which features work together

Use a photometric raster pipeline. Leave `atmosphere` and `alternateRaster` off. The atmosphere needs a separate camera layout. Switching raster profiles would invalidate the sample count of the prepared trace. See the [compatibility table](game-api.md#which-features-work-together).

## When it fails

- **The plane stays on `screen`.** Check the normal faces the camera, the receiver is inside the rectangle, quality is at least Medium and both roughness limits exceed the material value. A smaller view may fit when a larger one does not.
- **A shader is missing.** Check the staging calls on your executable target and rebuild.
- **Creation names two settings.** Remove the conflicting reservation from every tier, then create the pipeline again.
- **A draw throws `std::invalid_argument`.** Give the named field a finite value within its [range](#settings). If the message says `Effects::screenReflections requires Quality::screenReflections`, restore `fx.screenReflections = {}` or reserve the pass at creation. The last valid frame remains available. Retry the draw with corrected settings.
- **The floor shows only the sky.** Check `pipeline.hasScreenReflections()`, strength, the active floor material and its roughness. In an orthographic view, raise the camera or aim it farther down if the lower rays start below the floor.

[Compiled example](../examples/district/main.cpp) · [How this was measured](engineering/measurements.md#reflections-151) · [How it works](engineering/how-it-works.md#screen-space-reflections)
