# Volumetric fog and light shafts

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

The [starter](../examples/starter/README.md) uses it on Medium (tile 16) and High (tile 8) through `fogTile` and `fogExtinction` in its [raster.hpp](../examples/starter/template/raster.hpp) level table. [District](../examples/district/README.md) shows a dusk haze with a street layer: `DISTRICT=dusk,fog` on Windows, `?district=dusk,fog` in the browser.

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
| `volumes`, `volumeCount` | none | up to 8 | Boxes (half extents) or spheres (`size.x` radius) that add `extinction`, fading in over `falloff` metres from their boundary |

The fog is on when any extinction is positive or a volume is in use (`Fog::enabled()`). `Quality::fogTile` must be 0 or 4–64 pixels and `fogSlices` 8–256. An invalid value throws `std::invalid_argument` naming the field, for example `Fog::volumes[2].size must be above 0 and at most 100000 metres`, before anything is submitted. The last good frame stays on screen; fix the value and draw again.

## What lights it

- **The sun** through the shadow the pipeline already uses: the sun map, shadow pages, or [sun cascades](sun-shadows.md). With cascades, fog beyond the last cascade's `sunDistance` is lit as if nothing shadowed it, which is how the cascades fade the surfaces there too. Outside the sun map's box it is lit. The fog adds no caster pass of its own.
- **Local lights** set with `setLights`, through the same clustered lists, with their shadow pages when the pipeline has them. The `Lighting::point` light too.
- **Ambient**: `Lighting::ambient` plus, with `Quality::environment`, the environment's mean radiance times `Effects::environmentScale`, scattered as a uniform sky. It reaches every froxel, indoors too: a closed room in an outdoor environment gets sky-lit fog. Set `environmentScale` lower in such a room.
- Each light is scattered once with the Henyey-Greenstein phase and the albedo. Light paths are not dimmed by the fog on their way in, and surfaces are not dimmed on their light path either: only the path to the eye is.

A froxel far from any light, with no ambient, stays exactly black. Fog cannot lift the black level of an unlit room.

## How it works

Each frame and view with fog, three compute passes run before the scene pass:

1. **Inject.** One thread per froxel takes a jittered point in it (a 16-step Halton sequence rotated per froxel), evaluates the medium there and the light scattered toward the eye.
2. **History.** Blends this frame's sample with last frame's, reprojected to the froxel centre with trilinear filtering and limited to the range of this frame's 11 neighbouring samples. Weight 0.9. A cut (`ViewInput::cut`, resize, a projection change, a lighting change without `continuousLighting`) drops the history.
3. **Integrate.** One thread per column walks the slices front to back with the closed forms of [render/emission.hpp](../engine/render/emission.hpp) and [render/medium.hpp](../engine/render/medium.hpp), and stores what reaches the eye and the transmittance at each slice.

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

### Choosing this method

The froxel volume follows [Wronski 2014](https://bartwronski.files.wordpress.com/2014/08/bwronski_volumetric_fog_siggraph2014.pdf) and [Hillaire 2015](https://www.ea.com/frostbite/news/physically-based-unified-volumetric-rendering-in-frostbite) (energy-conserving integration of each slice, `S·(1 − T)/σ`). The shipped [Godot volumetric fog](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/environment/volumetric_fog_process.glsl) uses the same structure: power-curve slices, a 16-entry jitter, one sun shadow tap per froxel, history mixed by a constant and front-to-back accumulation. This one adds a neighbourhood limit on the history.

The alternative compared was a per-pixel ray march in the style of [Bevy's volumetric fog](https://github.com/bevyengine/bevy/blob/main/crates/bevy_pbr/src/volumetric_fog/volumetric_fog.wgsl): sharper shafts, but its cost grows with pixels times steps for every light, and transparent surfaces need a second march. A froxel grid costs the same for any number of surfaces and transparent layers and runs at a fixed resolution, which keeps the frame cost predictable. Its price is resolution: lighting changes faster than a froxel are blurred.

## Cost

Indicative D3D12 GPU times on an RTX 4090 at 1672 × 941 from `kit-check --fog-cost` (median of 300 frames, sun only, a small room):

| Grid | Froxels | Frame GPU time | Added |
|---|---|---|---|
| No `fogTile` | – | 0.151 ms | – |
| Tile 16, fog empty | 105 × 59 × 64 | 0.151 ms | 0 |
| Tile 16 × 64 | 105 × 59 × 64 | 0.200 ms | 0.05 ms |
| Tile 8 × 64 | 209 × 118 × 64 | 0.249 ms | 0.10 ms |
| Tile 8 × 128 | 209 × 118 × 128 | 0.367 ms | 0.22 ms |
| Tile 4 × 64 | 418 × 236 × 64 | 0.642 ms | 0.49 ms |
| Tile 8 × 64 with three sun cascades | 209 × 118 × 64 | 0.336 ms | 0.11 ms |

More local lights in a cluster add to the inject pass. The first frame with fog allocates the buffers, about 2.4 ms more on the CPU clock.

**Memory.** Each froxel is 8 bytes. A pipeline keeps two history buffers per view that draws fog (the window and each render target) and one sample buffer and one integrated volume shared by all views, sized to the largest grid. At 1672 × 941 with tile 8 and 64 slices a buffer is 12.6 MB: 50.5 MB for the window alone, 25.3 MB more per fogged target of the same size. Tile 16 is a quarter of that.

**What reruns.** The three passes run every frame for every view with fog. Nothing is cached between frames apart from the history. Changing the medium changes nothing else: no programs are compiled and nothing is allocated. A new view size reallocates that view's history (D3D12 waits for the GPU first) and drops it. `fogTile` builds three compute programs and the background program when the pipeline is created.

## Which features work together

Fog works with 1 or 4 scene samples, the sun map, shadow pages and sun cascades, local lights, surface shaders and moving vertices, CPU and GPU skinning, `Pipeline::edit` and Stage, render targets, orthographic cameras, `Quality::outputPass` with automatic exposure and HDR output, and `Effects::measurement` exposed readback (the illuminance measurement skips it). These are refused when the pipeline is created, naming both settings:

| Combination | Why |
|---|---|
| `fogTile` with `Quality::atmosphere` | The atmosphere has its own aerial perspective. Choose one |
| `fogTile` with `Quality::alternateRaster` | A second profile would need its own grid |
| `fogTile` without `Quality::photometric` and `Tracing::raster` | The fog lives in the photometric raster programs |
| `fogTile` with `sampleCutouts`, `jointFiltering` or `differentialMotion` | Those programs do not read the volume |
| `Effects::fog` without `Quality::fogTile` | There is no grid to fill |
| `Effects::fog` with `Lighting::fogDensity` | The simple fog would apply twice. Choose one |

## Limits

- **Resolution.** A shaft edge is as wide as a froxel at that depth: 1.5 froxels was measured. Light from a source smaller than a froxel leaks into its neighbours, up to one froxel across and one slice deep.
- **Motion.** While the camera pans, each frame's history is resampled, which softens beam edges: 3 frames after a 5 cm/frame orthographic pan stopped, a beam edge was still 17.8 SDR codes from the settled image. Moving occluders without a cut leave light for up to the 11-neighbour limit; a cut clears it in one frame.
- **Distance.** Beyond `Fog::distance` the fog keeps its last value, so a long view needs a larger distance and the far slices get coarser.
- **No self-shadowing.** Light paths are not attenuated by the fog, so a very dense volume does not darken its own far side.
- **Ambient.** The environment is scattered as one mean colour, without occlusion.
- **Exposure.** Fog in front of the sky raises the meter, which changes automatic exposure as it should.

## Check it

[kit-check](../examples/kit-check/README.md#volumetric-fog) runs the measured checks on both backends: `kit-check <new folder> --fog --debug` then `node examples/kit-check/check.mjs --fog <folder>`, or `--fog --web <player folder> <new folder>` in Chromium. The CPU tests in [fog-tests.cpp](../engine/device/fog-tests.cpp) check the slice spacing and the column integration against closed forms.

See also [weather](weather.md) for sprite and per-draw fog, [volume transport](medium.md) for the reference math, and the [forward Device's fog](forward.md).
