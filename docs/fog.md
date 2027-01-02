# Volumetric fog and light shafts

Fill a street with low mist or let sunlight through a gap in a roof. Distant surfaces fade towards the colour of the lit fog. The sky turns hazy, and the light changes as you move through a beam.

## Turn it on

**Fog is off** because beams broaden during a pan. In `raster.hpp` change the `0` before `.01f` in the High row of `levels` to `8`. Use `16` for cheaper, wider cells. The `.01f` is extinction per metre. The starter stages `raysynapse_stage_fog(game)`. In your loop set `q.fogTile = 8;` before creating the Pipeline and `fx.fog.extinction = .01f;` each frame. Zero extinction removes the fog. Restore a zero tile on every tier to release the reservation on rebuild.

Rebuild and select High. The [starter state](../examples/starter/template/AGENTS.md) should report `rendering.fog`. In [District](../examples/district/README.md), use `DISTRICT=dusk,fog` on Windows or `?district=dusk,fog` in the browser to see a layer of street mist.

### Use your own loop

Stage the shaders in CMake.

```cmake
raysynapse_stage_pipeline(my_game)
raysynapse_stage_photometric(my_game)
raysynapse_stage_fog(my_game)
```

Reserve the grid before creating the pipeline. Choose the density each frame. This example adds a layer at ground level that thins as you climb.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.fogTile = 8;
q.fogSlices = 64;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

raysynapse::gpu::Effects fx;
fx.fog.extinction = .01f;
fx.fog.layerExtinction = .05f;
fx.fog.layerHeight = 0;
fx.fog.layerFalloff = 6;
pipeline.draw(view, light, fx);
```

### The medium

Extinction describes how much light the fog absorbs or scatters per metre. At `.01f`, about 37% of the original light remains after 100 metres. Adjust these fields in `fx.fog`.

| Field | Default | Range | What it changes |
| --- | --- | --- | --- |
| `extinction` | 0 | 0–10 per metre | Density throughout the view |
| `albedo` | (1, 1, 1) | 0–1 per channel | Colour and brightness of scattered light |
| `anisotropy` | 0 | −0.95 to 0.95 | Positive values brighten beams when looking towards the light |
| `layerExtinction` | 0 | 0–10 per metre | Extra density at and below `layerHeight` |
| `layerHeight` | 0 | ±1,000,000 m | Height on the world Y axis |
| `layerFalloff` | 10 | 0.01–100,000 m | Height gain that reduces the layer to 37% of its density |
| `distance` | 64 | 1–4096 m | How far the grid extends |
| `ambientScale` | 1 | 0–16 | Brightness of ambient light in the fog |
| `volumes`, `volumeCount` | none | up to 8 | Extra patches of fog inside boxes or spheres |

For a local patch, set its `center` and `size` in metres. Use box half extents or the sphere radius in `size.x`. Give the patch its own `extinction` and a `falloff` distance to soften the boundary. Set `volumeCount` to the number of entries you use.

### What lights it

The sun and local lights use the same shadows as the surfaces. The environment also lights the fog, even inside a closed room. Lower `ambientScale` indoors. With no light at all, fog stays black.

### Scale a view with fog or sky

[Temporal reconstruction](lighting-motion.md) counts `fogTile` in scene pixels. At 67% of 1920 × 1080 the scene is 1287 × 724. A tile of 8 covers that view with 161 × 91 cells per depth slice. Both temporal techniques keep the fog aligned as the camera samples different parts of a pixel.

For a planetary sky, clear `fogTile`, stage `raysynapse_stage_atmosphere(game)` and supply an [atmosphere atlas](../raysynapse/render/README.md#atmospheric-scattering). Leave screen reflections off. The sky draws at output resolution even when the scene uses a smaller viewport.

### When the fog starts again

Set `view.cut = true` for one frame when teleporting. Fog also starts fresh after a resize, a camera jump, a change to the medium or a reset of shared temporal colour. Moving the shadow centre with the player keeps history. To keep a render target steady, draw it with `renderTo` in every window frame.

## Cost

The grid divides the view into square tiles and depth slices. Larger tiles or fewer slices save work and memory. Doubling `fogTile` roughly quarters both. The renderer runs up to three extra passes per fogged view.

Each grid cell uses eight bytes per buffer. The views share one integrated volume. Each view that reuses fog across frames keeps two history buffers. Direct3D 12 uses the integrated volume for temporary samples when history storage is available. Views without history share a separate sample buffer until a matching view adopts it for history. WebGPU always uses a separate shared sample buffer. Resizing can make the renderer wait while replacing buffers. The [engineering record](engineering/how-it-works.md#volumetric-fog-and-light-shafts) covers memory and how lighting reaches each cell.

## Limits

Beam edges soften during a pan. Shadows can leak across a cell or slice, and a moving blocker can leave a short trail. Try a smaller tile or more slices. For a clear view, set `fx.fog = {};` to disable the layer and local patches too. The pipeline then draws the original surfaces and sky.

Beyond `distance` the fog holds its last value. Increasing the distance makes far slices coarser. Sunlight outside the sun map or beyond the last [cascade](sun-shadows.md) reaches fog unshadowed. Dense fog does not cast shadows on itself. Fog over the sky can change automatic exposure. HDR output with fog remains unverified.

### Which features work together

Use photometric raster with one or four scene samples. Perspective and orthographic cameras, render targets, [glass](surfaces.md#glass-cloth-and-brushed-metal) and sun cascades can use fog. The [combined starter example](../examples/starter/README.md#check-the-combined-effects) uses contact shade and screen reflections with fog at 67%. Illuminance measurements skip fog.

## When it fails

- **The grid is missing.** Set `q.fogTile` before construction and stage the fog shaders. Check that `extinction` or `layerExtinction` is positive, or enable a local volume.
- **The settings conflict.** Select `Tracing::raster` and disable `Lighting::fogDensity`. Keep the optional Enter switch, atmosphere, supplied indirect panels, `sampleCutouts`, `jointFiltering` and `differentialMotion` off. Check the [compatibility table](game-api.md#which-features-work-together).
- **A value is rejected.** Use a tile size of 4–64 pixels and 8–256 slices. A tile of zero removes the reservation. Fix the named field before drawing again. Volume sizes must be positive and at most 100,000 metres. Keep centres within 1,000,000 metres of the origin and falloff between 0 and 100,000 metres.
- **WebGPU rejects a size.** The full output must fit even when using a smaller scene. Allow `64 + 8 × ceil(width / fogTile) × ceil(height / fogTile) × fogSlices` bytes in one storage binding and buffer. Keep the previous size after a refused `resize` or `setTargets`. Increase the tile size or reduce the slice count and rebuild.

[Compiled example](../examples/kit-check/fog.hpp) · [How this was measured](engineering/measurements.md#fog-103)
