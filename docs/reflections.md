# Screen-space reflections

A wet street can reflect the robots walking over it. On D3D12 and WebGPU, glossy surfaces show objects visible in the previous frame. Where the image ends, the reflection fades back to the environment or a [room probe](local-probes.md).

## Turn it on

**Screen-space reflections are off** because thin objects widen and the far tip can fall short. In `raster.hpp` replace High with `{2048, .15f, true, 4, 1024, 80, 0, .01f, true}`. Add `engine_stage_reflections(game)` to CMakeLists.txt. Lower the visible floor's roughness below the `.5f` cutoff. The yard uses Paving. The legacy Ground in `host/world.hpp` appears only without a level. In your loop set `q.screenReflections = true;` and `fx.reflections = 1;`. Zero strength restores environment reflections. Remove the reservation on all tiers before enabling material lobes for glass.

Try `.3f` for Paving. Leave `switchQuality = false`. Rebuild with `./dev check --all --json`, select High and look for the robot's reflection under its feet. In [District](../examples/district/README.md), set the environment variable `DISTRICT=wet` before launch or add `?district=wet` to the browser address.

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
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
fx.reflections = 1;
fx.screenReflections.maxRoughness = .5f;
fx.screenReflections.quality = engine::gpu::ReflectionQuality::medium;
pipeline.draw(view, light, fx);
```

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

To add [contact shade](ambient-occlusion.md), stage `engine_stage_ambient_occlusion(my_game)` and add `OCCLUSION` to each `engine_stage_material` call. Set `q.ambientOcclusion = true` before construction and `fx.ambientOcclusion.enabled = true` before drawing. Contact shade affects environment reflections. A reflected object already carries the shade at its own surface.

For [indirect light](indirect-light.md) from nearby panels, stage `engine_stage_indirect_light(my_game)`, reserve `q.indirectSurfaces` and supply the panels. If you use the diffuse grid, stage that grid last.

### Check it

The [starter replay](../examples/starter/README.md#check-the-combined-effects) combines reflections with contact shade, fog and [temporal reconstruction](lighting-motion.md) at 67%. On both players look for `rendering.screenReflections` and `rendering.ambientOcclusion` set to true. The scene draws at the requested scale. Reflections still read the previous image at output size.

After a draw, `pipeline.temporalState().technique` tells you which history fits. The starter reports `rendering.temporal` as `supersampled` with the larger history or `shared` with output-sized history. Fine lines can look softer on the fallback. Reflections remain enabled in both cases.

## Cost

Each window or render target reserves a set of smaller copies of the previous image, about 2.7 bytes per output pixel. Resizing recreates them. Changing strength or quality with the effect reserved keeps history and needs no allocation or compilation. A strength change can take a few frames to settle.

### Tiers

A large, rough floor costs more to draw than a small mirror. Start at `medium` and try `low` if the floor slows the game down. At zero strength the pipeline skips both the search and the image copies. To free the reservation, recreate the pipeline with `q.screenReflections = false`.

## Limits

- **Only visible objects appear.** The previous image cannot supply hidden objects or objects outside the frame. Use the environment when you need close agreement between players.
- **Only opaque stock materials reflect the scene.** [Surface shaders](shaders.md) keep their environment reflection. Their surfaces can appear in other reflections. Transparent objects can appear at the depth of the opaque surface behind them.
- **Thin objects can widen.** Lower `thickness` for posts. Raise it if you see through a thick block. The far tip of a mirror reflection can still fall short or look jagged.
- **Rough reflections can look grainy.** Try `maxRoughness = .3f` to leave rougher surfaces to the environment.

### One frame late

A moving object's reflection follows one frame behind. A cut, resize or reset of shared temporal history leaves the view with the environment reflection for one frame while the next source is prepared.

### Fog

[Volumetric fog](fog.md) can darken a reflection twice. Lower `fx.reflections` in dense fog.

### Which features work together

Use a photometric raster pipeline. Leave `atmosphere`, `alternateRaster`, `sampleCutouts`, `jointFiltering`, `differentialMotion`, `directionalRefinement` and `lobes` off. With shadow pages use the soft filter. See the [compatibility table](game-api.md#which-features-work-together).

## When it fails

- **A shader is missing.** Check the staging calls on your executable target and rebuild.
- **Creation names two settings.** Remove the conflicting reservation from every tier, then create the pipeline again.
- **A draw throws `std::invalid_argument`.** Give the named field a finite value within its [range](#settings). If the message says `Effects::screenReflections requires Quality::screenReflections`, restore `fx.screenReflections = {}` or reserve the pass at creation. The last valid frame remains available. Retry the draw with corrected settings.
- **The floor shows only the sky.** Check `pipeline.hasScreenReflections()`, strength, the active floor material and its roughness. In an orthographic view, raise the camera or aim it farther down if the lower rays start below the floor.

[Compiled example](../examples/district/main.cpp) · [How this was measured](engineering/measurements.md#reflections-151) · [How it works](engineering/how-it-works.md#screen-space-reflections)
