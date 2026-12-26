# Ray-traced shadows

Ray-traced shadows follow the exact shape of what throws them. A foot meets the ground, rough stone gets every small shadow, and edges grow softer with distance. The sun and up to four lamps have them, on Windows with a graphics card that can trace rays. Every other device draws the same scene with shadow maps and contact shadows.

## Turn it on

Link `engine::device`. In CMake call `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_ray_shadows(game)`. Keep `engine_stage_contact_shadows(game)` for the devices that cannot trace.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality q{.photometric = true};
q.rayShadows = true;     // Once, when you make the pipeline.
q.contactShadows = true; // For devices that cannot trace.
q.sunCascades = 4;
q.sunDistance = 80;
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
fx.rayShadows.enabled = true;
fx.contactShadows.enabled = true;
pipeline.draw(view, light, fx);
```

Ask the same on every platform. `pipeline.rayShadows()` says what the last view got:

| Field | What it says |
| --- | --- |
| `drawn` | True when rays drew the shadows |
| `lamps` | How many lamps were among them |
| `triangles`, `bytes` | The different meshes that rays can hit, and the memory for them |
| `reason` | Why the shadow maps drew instead |

### Light a scene with lamps

Every lamp with a [shadow map](display.md#cast-spotlight-shadows-in-every-view) can have them. The four that light the view most get rays and the others keep their map. A wider `lights::Light::radius` makes the edges of a lamp's shadow softer.

### Controls

| Field | Default | What to change |
| --- | --- | --- |
| `enabled` | `false` | Set to `true` after reserving them |
| `lamps` | 4 | How many lamps get rays at most. 0 leaves rays to the sun |
| `rays` | 8 | Rays for a pixel at the edge of a shadow. More make wide edges smoother and take longer. Above 32 no filter runs, for a picture to compare with |

`Effects::penumbra` sets how wide the sun is, as it does for the shadow maps.

## Cost

About 0.4 ms at 1920 × 1080 on an RTX 4090 for the sun in a street of 2,700 detailed objects. Four lamps take 0.4 to 1 ms, and lamps that reach little of the view cost less. A frame grows by less than that, because the picture no longer filters the maps. [Measured beside Unreal](progress.md#ray-traced-shadows).

The trees take about 30 bytes for each triangle of the different meshes. Copies of a mesh share one. The passes take 12 bytes for each pixel. Every animated body has a tree of its own that follows its pose, with all of its triangles, however small it is in the picture. A moving body of 210,000 triangles takes [0.15 to 0.17 ms and 12.5 MiB](progress.md#draw-animated-models-from-clusters) on an RTX 4090. While a crowd of them is near, set `effects.rayShadows.enabled = false;` and the maps draw.

## Limits

- **Windows only, with a card that can trace.** The game does not have to ask. `rayShadows().reason` says why the maps drew.
- **The maps still draw.** Hair, light through thin leaves and what comes in during a load read them. Set `movingShadows` to keep them cheap.
- **A scene comes in over some frames.** The card builds half a million triangles a frame, and the maps draw until all of it is there. A new object below that size has its shadow in its first frame.
- **Some objects keep their maps.** Rays see neither how a host shader bends grass or cuts holes, nor the finest pieces of a [model that streams](virtual-geometry.md#read-the-detail-while-you-play). While such an object casts, the maps count as well, so no shadow is missing.
- **Glass, thin lines and mirrors** show the shadow maps, because rays only look from what wrote the depth.
- **No contact shadows beside rays.** Lamps past `lamps` and objects that keep their maps go without them.
- **Memory.** The trees take at most half of the graphics memory that is free. A scene that needs more keeps its maps. They stay while `enabled` is off, so that rays return at once.
- **Holes come from the colour texture** and `Material::cutoff`.
- **Raster pipelines only,** with shadow pages. Layer inspection and `jointFiltering` draw the maps.

## When it fails

- **`Quality::rayShadows requires Quality::photometric`, or `requires raster`.** Set `q.photometric = true` and leave `Quality::tracing` at raster.
- **`Effects::rayShadows requires Quality::rayShadows`.** Reserve them when you make the pipeline.
- **`RayShadows::lamps` or `rays` must be in a range.** Correct the field and draw again. The last good frame stays.
- **A shader is missing.** Call `engine_stage_ray_shadows` for the target and build again.
- **`drawn` is false.** Read `reason`. A loading scene needs some frames. A view that neither the sun nor a lamp with a shadow map reaches has nothing to trace. When the card runs out of memory, the maps draw and rays try again after a few seconds.

[How it works](engineering/how-it-works.md#ray-traced-shadows) · [The plan and its sources](engineering/shadows.md)
