# Screen-space reflections

A moving lamp can leave the screen and stay in a polished floor. Supply the floor as a rectangle for a mirrored view. A glass lens can transmit the scene in the same build. Both players can fall back to a screen trace, a [room probe](local-probes.md) and the sky.

## Turn it on

**Screen-space reflections are on at High** when the scene has a material under the `.5f` roughness cutoff or one with a roughness map. Low and Medium skip the extra surface draw. To turn them off, write `false` after `.01f` in the High row of `raster.hpp`. For a wet yard, lower Paving to `.3f`. Keep `raysynapse_stage_reflections(game)` in CMakeLists.txt. In your loop set `q.screenReflections = true;` and `fx.reflections = 1;`. Keep glass and occlusion enabled. Zero strength restores the baked reflection.

This first setup uses the screen alone. The robot’s dark visor picks up its orange body. With Paving at `.3f`, rebuild with `./dev check --all --json`, select High and look for the two lamps on the paving. In [District](../examples/district/README.md), set the environment variable `DISTRICT=wet` before launch or add `?district=wet` to the browser address.

### In your own loop

Stage these programs for your game target in CMake.

```cmake
raysynapse_stage_pipeline(my_game)
raysynapse_stage_photometric(my_game)
raysynapse_stage_reflections(my_game)
```

Reserve the effect when you create the pipeline. Choose its strength each frame.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.screenReflections = true;
const raysynapse::gpu::ReflectionPlane floor[]{
    {.center = {0, 0, 0}, .halfExtent = {14, 14}, .maxRoughness = .35f}
};
q.reflectionPlanes = floor;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

raysynapse::gpu::Effects fx;
fx.reflections = 1;
fx.screenReflections.maxRoughness = .5f;
fx.screenReflections.quality = raysynapse::gpu::ReflectionQuality::high;
pipeline.draw(view, light, fx);
auto active = pipeline.reflectionState();
auto name = raysynapse::gpu::reflectionName(active.technique);
```

The pipeline copies the rectangles during construction. Each centre and pair of positive half extents is in metres. The front normal defaults to +Y and the first axis to +X. Supply perpendicular unit vectors in `normal` and `tangent` for a wall. The other axis is their cross product. Both the rectangle and the view must allow the material's roughness.

### Settings

Set the last five fields on `fx.screenReflections`.

| Field | Default | Range and effect |
|---|---|---|
| `fx.reflections` | 1 | Strength from 0 to 1. Zero skips the effect. On DXR this controls ray-traced reflections. |
| `maxRoughness` | 0.5 | 0.05 to 1. Surfaces at or above this value keep the environment. |
| `maxDistance` | 20 m | 0.1 to 1000 m. Reflections fade near the end of this distance. |
| `maxThickness` | 3 m | 0.01 to 100 m. How far a wide object such as a car extends behind its visible surface, at most. A narrow one such as a post counts as deep as it is wide. The same on dry and on [wet](rain-and-snow.md) ground. |
| `edgeFade` | 0.1 | 0.01 to 0.5. Fraction of the image over which the reflection fades at each edge. |
| `quality` | `medium` | `low`, `medium` or `high`. Higher settings search more finely for a hit. |

### Leave out what never mirrors

The renderer draws what can reflect once more. It leaves out a plain material rougher than `maxRoughness` by itself. It cannot know what a roughness map or [your shader](shaders.md) returns, so say it in the draw policy:

```cpp
void configure(unsigned id, const raysynapse::render::Material& m, raysynapse::render::DrawStyle& style) const {
    if (m.name.starts_with("Ground"))
        style.reflects = false; // Default true. Keeps the light of the sky and the room.
}
```

Such a draw still hides what is behind it and shows in the reflections of others.

### Ambient occlusion

To add [contact shade](ambient-occlusion.md), stage `raysynapse_stage_ambient_occlusion(my_game)` and add `OCCLUSION` to each `raysynapse_stage_material` call. Set `q.ambientOcclusion = true` before construction and `fx.ambientOcclusion.enabled = true` before drawing. Contact shade affects the fallback. Hits retain their own shading.

For [indirect light](indirect-light.md) from nearby panels, stage `raysynapse_stage_indirect_light(my_game)`, reserve `q.indirectSurfaces` and supply the panels. If you use the diffuse grid, stage that grid last.

### Check it

Run `node examples/starter/review/tier.mjs ../my-game --compose` from the renderer root with a fresh starter. The [replay](../examples/starter/README.md#check-the-combined-effects) combines glass, reflections, shade, fog and [reconstruction](lighting-motion.md) at 67%. Add `--native --four --screen` to try four scene samples at native resolution on the shared path. Expect `rendering.screenReflections` and `rendering.ambientOcclusion` on both players.

At High look for `planar` in `pipeline.reflectionState().technique` and `supersampled` in `pipeline.temporalState().technique`. The starter reports the latter as `rendering.temporal`. On `shared`, output-sized history can soften fine lines. A moving view or a glass draw keeps stationary coverage at `none`.

## Cost

The time grows with what can reflect. `reflectionState()` counts it as `draws` and `triangles`. [Measured in a large scene](progress.md#draw-only-what-reflects-a-second-time).

Each window or render target reserves about 26.5 MiB at 1920 × 1080. Changing strength or march quality keeps the reservation.

### Tiers

**Shared screen trace.** Both players need a photometric raster pipeline. Use High with one scene sample. For [temporal reconstruction](lighting-motion.md), use native or 67% with automatic history. Try `medium` then `low` if the floor slows the game down. To free the reservation, recreate the pipeline with `q.reflectionPlanes = {};` and `q.screenReflections = false;`.

**Mirrored view.** Supply a plane and choose `automatic`. The nearest eligible rectangle gets one extra scene draw. Medium draws at half width and height over 75% of the range. High draws at three quarters over the full range. Low, a missing plane or a view without memory for the mirror uses the shared screen trace. At 1080p allow another 28.2 MiB for a compact mirror, 75.1 MiB for the combined WebGPU pass or 89.0 MiB at four samples. When [temporal reconstruction](lighting-motion.md) is reserved, allow another 17.8 MiB for mirror history at 1080p and reduced levels at four samples. A browser allows 128 MiB per view. `reflectionState().missingMirrorBytes` is above 0 when it did not fit.

[Last measured additions](progress.md#follow-a-reflection-through-the-lens) in milliseconds at 1080p High on an RTX 4090, before the [new rough filter](progress.md#compare-detail-and-reflections-in-play) and the rebuilt Meridian.

| View | Screen GPU / CPU | Mirrored GPU / CPU |
|---|---:|---:|
| Meridian, Windows | 1.223 / 0.050 | 1.195 / 0.078 |
| Meridian, Chromium | 2.185 / 0.053 | 1.839 / 0.045 |
| District, Windows | 0.720 / 0.175 | 0.598 / 0.050 |
| District, Chromium | 0.578 / 0.386 | 0.626 / 0.430 |

## Limits

- **Moving sources.** Curved glossy surfaces and the screen fallback still lose moving objects that leave the screen. A plane needs matching flat geometry. A roughness map or a hidden draw can still cost a mirrored view.
- **Off screen.** Set `q.environment` for the sky, `q.probeEnvironment` for a room bake of the same size, and `fx.probes` for the box. A miss shows the corrected room inside the box and the sky outside. A bake contains only the light captured at bake time.
- **Glass.** With reconstruction, `active.glassFallback` reflects the room or sky. The floor shows through it, without moving highlights on the glass. Without reconstruction the pane traces its own reflection and its edge can sparkle. Screen-space transmission can shift a lit edge or miss objects hidden behind the pane. Parallel views of the glass use the room or sky. The mirrored camera sees glass as opaque. Stacked transmission is unavailable.
- **Smoke and blending.** The mirrored camera leaves out what is less than half opaque and draws the rest solid. A dim hologram is missing from the floor.
- **Thin objects.** The screen hides the back of an object, so a wide sign counts as deep. Lower `maxThickness` there.
- **Rough surfaces.** A screen trace can show diagonal grain. At high quality, half rough metal can show faint level bands where rays step over what they should mirror. When `active.roughFallback` is true, broad reflections fade into the room probe or sky. This can soften or hide moving objects far from contact. A wheel can show a narrow stripe at contact. A seam can step on a wet street. Lower the plane’s `maxRoughness` to leave rougher materials to the screen trace.
- **Motion.** `active.movingMirror` marks a matched mirror grid for moving solids fully inside both views. The ordinary mirrored view covers the rest, including objects off screen. A rolling object can leave a short trail. At native with one sample, a view using planes without lobes or marked widths selects `stock` temporal resolve to keep the edge tight. You lose finer history for that view. Read `pipeline.temporalState().technique`. Check the moving rim of a light at 67%. At 50% thin reflections lose contrast. Four samples without reconstruction use the raw mirrored samples and can show hard edges.

### Read the result

After each view, read `reflectionState()` or the starter's `rendering.reflectionTechnique` and `rendering.reflectionProbe`. A mirrored view reports `planar` and a zero-based `plane` index. Without a mirror, `plane` is `UINT32_MAX`. The shared tier reports `screen` even for room or sky fallback. Force it with `q.reflectionTechnique = raysynapse::gpu::ReflectionTechnique::screen;`. Disabled views report `off`. Rejected requests preserve the previous state.

### One frame late

Screen reflections use the previous frame. Cuts, resizes and history resets show the environment for one frame. If a callback throws before submission, [retry the same view](progress.md#retain-the-reflection-sample-on-a-refused-view).

### Fog

[Volumetric fog](fog.md) can darken a reflection twice. Lower `fx.reflections` in dense fog.

### Which features work together

Use photometric raster. Leave `atmosphere` off. A second profile in `alternateRaster` may change the sun map size and must keep the same sample count. See the [compatibility table](game-api.md#which-features-work-together).

## When it fails

- **The plane stays on `screen`.** Face the normal toward the camera. Check the rectangle covers the receiver, quality is at least Medium and both roughness limits exceed the material value. Try a smaller view.
- **A shader is missing.** Check the staging calls on your executable target and rebuild.
- **Creation names two settings.** Remove the conflicting reservation from every tier, then create the pipeline again.
- **A draw throws `std::invalid_argument`.** Give the named field a finite value within its [range](#settings). If the message says `Effects::screenReflections requires Quality::screenReflections`, restore `fx.screenReflections = {}` or reserve the pass at creation. The last valid frame remains available. Retry the draw with corrected settings.
- **The floor shows only the sky.** Check `pipeline.hasScreenReflections()`, strength, the active floor material and its roughness. In an orthographic view, raise the camera or aim it farther down if the lower rays start below the floor.

[Compiled example](../examples/district/main.cpp) · [How this was measured](engineering/measurements.md#reflections-151) · [How it works](engineering/how-it-works.md#screen-space-reflections)
