# Volumetric fog and light shafts

**Fog is off** because beams broaden during a pan. In `raster.hpp` replace the last High entry in `levels` with `{2048, .15f, true, 4, 1024, 80, 8, .01f}`. Use `16` instead of `8` for cheaper, wider cells. The last number is extinction per metre. The starter stages `engine_stage_fog(game)`. In your loop set `q.fogTile = 8;` before creating the Pipeline and `fx.fog.extinction = .01f;` each frame. Zero extinction removes the fog. Restore a zero tile on every tier to release the reservation on rebuild.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

A photometric `gpu::Pipeline` can fill the view with a participating medium: haze over a town, a layer of mist in the streets, dust in a shaft of sun through a slit roof. The sun lights it through the same shadows the surfaces use, so beams appear where the sun gets in and nowhere else. Local lights and the ambient light light it too. Surfaces, the sky and transparent surfaces are dimmed and lit by the fog in front of them. It runs on D3D12 and WebGPU from the same calls and is off by default.

## Turn it on

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality quality{.photometric = true};
quality.fogTile = 8;    // Froxels of 8 x 8 pixels. Zero builds no fog.
quality.fogSlices = 64; // Depth slices. The default.
engine::gpu::Pipeline pipeline(scene, config, quality);

// Every frame. The medium belongs to the game: change it whenever you like.
engine::gpu::Effects effects;
effects.fog.extinction = .01f;       // Per metre: light from 100 m away keeps exp(-1) = 37%.
effects.fog.layerExtinction = .05f;  // A denser layer at street level,
effects.fog.layerHeight = 0;         // full strength at y = 0 and below,
effects.fog.layerFalloff = 6;        // thinning by e every 6 m above it.
pipeline.draw(view, light, effects);
```

In CMake, stage the fog programs beside the pipeline's:

```cmake
engine_stage_pipeline(my_game)
engine_stage_photometric(my_game)
engine_stage_fog(my_game)
```

What you should see: distant surfaces fade toward the colour of the lit fog, the sky turns hazy, and a sunlit gap in a roof shows a beam. Leave `Effects::fog` empty (the default) and the pipeline draws exactly what it drew before, byte for byte, even with `fogTile` set.

The [starter](../examples/starter/README.md) has `fogTile` and `fogExtinction` in its [raster.hpp](../examples/starter/template/raster.hpp) level table, off at every level until beam edges hold still in a pan (see [Limits](#limits)). Set `fogTile` to 16 for Medium or 8 for High to try it. [District](../examples/district/README.md) shows a dusk haze with a street layer using `DISTRICT=dusk,fog` on Windows or `?district=dusk,fog` in the browser.

## Scale a view with fog or sky

[Shared temporal reconstruction](lighting-motion.md) counts the tile size in scene pixels. For example, 1920 × 1080 at 67% draws at 1287 × 724. Tile 8 gives 161 × 91 cells per slice. The fog grid follows the unjittered camera. The renderer accounts for the scene's subpixel shift when selecting local lights and looking up the volume. WebGPU validates the full output size too, since a single frame can request that size.

For a planetary sky, use [atmospheric scattering](../engine/render/README.md#atmospheric-scattering) and clear `fogTile`. Stage `engine_stage_atmosphere(game)` with the photometric pipeline. With a temporal scale enabled, surface scattering uses the jittered scene samples. The resolve integrates sky once along each uncovered output ray, weighting it by the missing coverage of the scene samples. The sky stays out of surface history. An atmosphere still excludes screen-space reflections and volumetric fog.

To check the combinations, configure a separate [kit-check](../examples/kit-check/README.md) build with `-DKIT_CHECK_TEMPORAL_EFFECTS=ON`. Run `--options` for fog, occlusion and reflections in pairs and `--exposure` for one and four scene samples with the atmospheric sky. The checks expect a 644 × 362 scene in a 960 × 540 output and verify the submitted technique and its storage. The default build keeps the original fixtures.

## The medium

All lengths are metres, all coefficients per metre. Extinction is absorption plus scattering: light crossing `d` metres of it keeps `exp(-extinction * d)`.

| Field | Default | Limits | Meaning |
|---|---|---|---|
| `extinction` | 0 | 0–10 /m | Everywhere in the grid |
| `albedo` | (1, 1, 1) | 0–1 per channel | Share of extinction that scatters. Below 1 the fog absorbs and darkens |
| `anisotropy` | 0 | −0.95–0.95 | Henyey-Greenstein g. Positive scatters forward, so looking toward the sun brightens beams |
| `layerExtinction` | 0 | 0–10 /m | A height layer, full strength at `layerHeight` and below |
| `layerHeight` | 0 | within 1e6 m | World y of the layer |
| `layerFalloff` | 10 | 0.01–1e5 m | Metres per e-fold of the layer above `layerHeight` |
| `distance` | 64 | 1–4096 m | View depth the grid covers. Beyond it the fog holds the value it has there |
| `ambientScale` | 1 | 0–16 | Scales the ambient the fog scatters. Lower it indoors, where walls hide the sky |
| `volumes`, `volumeCount` | none | up to 8 | Boxes (half extents) or spheres (`size.x` radius) that add `extinction`, fading in over `falloff` metres from their boundary |

On WebGPU the entire reserved grid must fit both the device's maximum buffer size and its maximum storage binding. The required bytes are `64 + 8 × ceil(width / fogTile) × ceil(height / fogTile) × fogSlices`. A 1024 × 1024 view with tile 4 and 256 slices exceeds a 128 MiB binding by 64 bytes. Use 255 slices or tile 8 for that view. Construction, `resize` and `setTargets` throw `std::invalid_argument` naming both settings before replacing images. Keep drawing at the previous size after a refused change, or rebuild with a coarser grid. Tile zero reserves no volume.

The fog is on when any extinction is positive or a volume is in use (`Fog::enabled()`). `Quality::fogTile` must be 0 or 4–64 pixels and `fogSlices` 8–256. An invalid value throws `std::invalid_argument` naming the field, for example `Fog::volumes[2].size must be above 0 and at most 100000 metres`, before anything is submitted. The last good frame stays on screen; fix the value and draw again.

## What lights it

- **The sun** through the shadow the pipeline already uses: the sun map, shadow pages, or [sun cascades](sun-shadows.md). With cascades, fog beyond the last cascade's `sunDistance` is lit as if nothing shadowed it, which is how the cascades fade the surfaces there too. Outside the sun map's box it is lit. The fog adds no caster pass of its own.
- **Local lights** set with `setLights`, through the same clustered lists, with their shadow pages when the pipeline has them. The `Lighting::point` light too.
- **Ambient**: `Lighting::ambient` plus, with `Quality::environment`, the environment's mean radiance times `Effects::environmentScale`, scattered as a uniform sky, times `Fog::ambientScale`. It reaches every froxel, indoors too: a closed room in an outdoor environment gets sky-lit fog. Lower `Fog::ambientScale` in such a room; it changes only the fog, where `environmentScale` changes the surfaces too.
- Each light is scattered once with the Henyey-Greenstein phase and the albedo. Light paths are not dimmed by the fog on their way in, and surfaces are not dimmed on their light path either: only the path to the eye is.

A froxel far from any light, with no ambient, stays exactly black. Fog cannot lift the black level of an unlit room.

## How it works

Each frame and view with fog, three compute passes run before the scene pass:

1. **Inject.** One thread per froxel takes a jittered point in it (a 16-step Halton sequence rotated per froxel), evaluates the medium there and the light scattered toward the eye. On a frame without history it averages the first 8 points of the sequence instead, so that frame has the settled mean: at the default grid a slice 10 m away is 0.66 m deep, deeper than the halo of a light beside the ray, and one point in it would miss or hit the peak.
2. **History.** Blends this frame's sample with last frame's, reprojected by world position to the froxel centre with trilinear filtering and limited to the range of this frame's 11 neighbouring samples. Weight 0.9.
3. **Integrate.** One thread per column walks the slices front to back with the closed forms of [render/emission.hpp](../engine/render/emission.hpp) and [render/medium.hpp](../engine/render/medium.hpp), and stores what reaches the eye and the transmittance at each slice.

### When the fog starts again

Fog keeps its own history and reprojects by world position. Moving the shadow centre with `Effects::center` keeps that history. Each of these signals restarts it with the eight-sample frame.

| Signal | What causes it |
|---|---|
| Host | First frame, `Pipeline::reset`, `ViewInput::cut`, a change of exposure mode or a reset of shared temporal history |
| Size | The view's size in pixels changes |
| Jump | In one frame the eye moves more than a sixteenth of `Fog::distance` (4 m at 64 m), turns more than 45 degrees, or switches between perspective and orthographic |
| Settings | Any `Fog` field changes. Drawing one frame with empty fog discards that view’s fog history. Restoring even the same settings starts fresh. |
| Exposure | The pre-exposure gain changes by more than a factor of 2 in one frame. Smaller changes rescale the history |

With `TemporalScale::off`, changes in zoom and lighting keep fog history. The neighbourhood limit holds old light to this frame's neighbours. With shared reconstruction, a lens or lighting change large enough to reset scene colour resets fog too. Set `ViewInput::cut` for an abrupt scene change.

A window draw resets each target's colour history. A target using shared reconstruction therefore starts its next fogged frame fresh. Use `renderTo` and `present` on consecutive frames to maintain history.
Slices are spaced as `d(w) = k((1 + D/k)^w − 1)` with `k = D/32`: about `0.11 D/slices` thick near the eye and `3.5 D/slices` at the far end. For `D = 64` and 64 slices, the first slice is 11 cm and the last 3.5 m.

In the scene pass every photometric surface program reads the integrated volume at its pixel and depth, with trilinear interpolation, and applies `colour · T + S`. This happens before the temporal resolve, bloom, exposure and the output pass, so the fog is scene-linear radiance like everything else. Order in a frame:

| Step | Fog |
|---|---|
| Shadow passes (sun map, pages, cascades) | Read later by the inject pass |
| Fog inject, history, integrate | Compute, once per view |
| Opaque surfaces | Fogged in their pixel shader |
| Background | A full-screen draw at the far plane adds the fog in front of the sky and writes its transmittance as alpha; the resolve adds the clear colour behind it |
| Transparent surfaces | Fogged in their pixel shader, so a pane is dimmed by the fog in front of it and keeps the fogged background behind it |
| Temporal resolve, bloom, exposure metering, output pass | See the fogged image |

Orthographic cameras are supported: the grid then spans the camera's box with slices along its axis. Each render target keeps its own fog history; the window's is never reprojected into a target.

## Cost

On the RTX 4090 tile 16 adds about 0.05 ms at 1672 × 941 with 64 slices.

**Memory.** Each froxel is 8 bytes. One sample buffer and one integrated volume are shared by all views, sized to the largest grid. Each view that keeps fog history (the window and each render target) adds two history buffers, made on its second fogged frame without a cut, the first that can reuse them. A view drawn once, or cut every frame, holds none. At 1672 × 941 with tile 8 and 64 slices a buffer is 12.6 MB: 50.5 MB for the window, 25.3 MB more per target of the same size drawn every frame. Tile 16 is a quarter of that.

**What reruns.** The three passes run every frame for every view with fog; a view without history buffers skips the history pass. Nothing is cached between frames apart from the history. Changing the medium starts the history again but compiles and allocates nothing. A new view size frees that view's history (D3D12 waits for the GPU first) and makes it again on the next frame that can keep it. `fogTile` builds three compute programs and the background program when the pipeline is created.

## Which features work together

Checked with fog in kit-check on both backends, each with a control: 1 and 4 scene samples, the sun map, shadow pages and sun cascades, local lights with and without a shadow page, `Lighting::point` with and without its page, render targets including one that changes size, orthographic cameras, the bloom pyramid's off path, and `Effects::measurement` exposed readback (the illuminance measurement skips it). `Quality::outputPass` with automatic exposure is drawn but has no numeric check. Glass and cloth with [material lobes](meshes.md#glass-cloth-and-brushed-metal) (`Quality::lobes`) were checked at 1 and 4 samples with the sun map and with sun cascades, and at 1 sample with a point light's shadow pages: a clear pane over fogged terrain shows the fogged scene behind it within 1 code, because the glass takes the fog in front of it out of the scene copy, which already holds it.

Not run with fog: HDR output, casters moved by a surface shader's vertex function or by skinning, and a fogged image through the bloom pyramid beyond its off path. They use the same shadow maps and scene programs, so they are expected to work, but nothing checks them.

These are refused when the pipeline is created, naming both settings:

| Combination | Why |
|---|---|
| `fogTile` with `Quality::atmosphere` | The atmosphere has its own aerial perspective. Choose one |
| `fogTile` with `Quality::alternateRaster` | A second profile would need its own grid |
| `fogTile` without `Quality::photometric` and `Tracing::raster` | The fog lives in the photometric raster programs |
| `fogTile` with `sampleCutouts`, `jointFiltering` or `differentialMotion` | Those programs do not read the volume |
| `Effects::fog` without `Quality::fogTile` | There is no grid to fill |
| `Effects::fog` with `Lighting::fogDensity` | The simple fog would apply twice. Choose one |

## Limits

Beam edges soften when you pan. Use a smaller tile if the storage budget permits or turn fog off.

- **Resolution.** A shaft edge is as wide as a froxel at that depth: 1.5 froxels from 10% to 90% was measured, centred on the slit's edge within 1 pixel. Light leaks past a shadow by up to one froxel across and one slice deep. Measured: one froxel outside a shaft's edge the fog is below a millionth of the beam. In front of a wall that hides a paged light 2 m behind it, the fog is 6–7% of what it would be unshadowed, all of it gathered by the slice the wall cuts through, and within that slice's unshadowed in-scatter.
- **Accuracy near a light.** A light's halo is within 10% of single scattering at 0.5 m to 2 m from it, but only just at 2 m: 9.7% with history and 10.0% on the first frame after a cut, against a 10% limit. Expect up to that much nearer the edge of a halo.
- **Motion.** While the camera pans, each frame's history is resampled, which softens beam edges: 3 frames after a 5 cm/frame orthographic pan stopped, a beam edge was still 16.6 SDR codes from the settled image against a 2-code limit. Panning in whole froxels it is 1.5 codes, so this is the resampling. A sharper Catmull-Rom history filter reduced it to 12.5 and was not kept. This is why the starter leaves fog off. Moving occluders without a cut leave light for up to the 11-neighbour limit; a cut clears it in one frame.
- **Distance.** Beyond `Fog::distance` the fog keeps its last value, so a long view needs a larger distance and the far slices get coarser.
- **No self-shadowing.** Light paths are not attenuated by the fog, so a very dense volume does not darken its own far side.
- **Ambient.** The environment is scattered as one mean colour, without occlusion.
- **Exposure.** Fog in front of the sky raises the meter, which changes automatic exposure as it should.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#fog-103)

### Choosing this method

[Technical notes](engineering/measurements.md#fog-103)

### Check it

[Technical notes](engineering/measurements.md#fog-157)
