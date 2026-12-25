# Contact shadows

Contact shadows add the fine shadows of the sun that a shadow map is too coarse for. A foot meets the ground, the joints of a stone wall get dark and a strap throws a thin line. They come from the picture itself, so they are sharp at any distance. The shadow map keeps drawing everything larger.

## Turn it on

**The starter draws them at Medium and High.** The `true` near the end of a row in `raster.hpp` turns them on or off. After a draw, read `rendering.contactShadows` in the [starter state](../examples/starter/template/AGENTS.md).

### Use your own loop

Link `engine::device`. In CMake call `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_contact_shadows(game)`.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality q{.photometric = true};
q.contactShadows = true; // Once, when you make the pipeline.
q.sunCascades = 3;       // Direct3D 12 needs shadow pages for them.
q.sunDistance = 40;
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
fx.contactShadows.enabled = true;
pipeline.draw(view, light, fx);
```

`pipeline.contactShadows()` is true when the last view drew them. Clear `enabled` to stop. The memory stays until you make a pipeline without the reservation.

### Controls

| Field | Default | What to change |
| --- | --- | --- |
| `enabled` | `false` | Set to `true` after reserving them |
| `strength` | 1 | 1 is as dark as the shadow map, 0 is nothing |
| `thickness` | 0.005 | How thick a surface counts, as a share of its distance to the camera. More catches thin things and can add a dark rim beside close objects. At most 0.1 |

## Cost

About 0.1 ms at 1920 × 1080 on an RTX 4090. It does not grow with the scene or with the number of casters. The shade takes 4 bytes for each pixel. A view that has no depth pass yet draws one first, so a scene that is heavy in triangles pays more. [Measured](progress.md#contact-shadows-from-the-sun).

## Limits

- **Only what the picture shows can cast.** Something outside the view or behind another object throws no contact shadow. The shadow map still draws its own.
- **They reach 60 pixels.** Beyond that the shadow map takes over.
- **The sun only.** Lamps keep their [shadow maps](many-lights.md).
- **Hair and the far side of thin leaves** use the shadow map alone.
- **Glass** gets none. What stands behind it does.
- **The shadow map draws alone** in a view without the sun's shadows, in layer inspection, with `jointFiltering` and on Direct3D 12 without shadow pages. In a browser also where the picture needs a larger buffer than the device allows. `pipeline.contactShadows()` is then false and the picture stays complete.
- **Raster pipelines only.** Ray-traced pipelines trace the sun.

## When it fails

- **`Quality::contactShadows requires Quality::photometric`, or `requires raster`.** Set `q.photometric = true` and leave `Quality::tracing` at raster.
- **`Effects::contactShadows requires Quality::contactShadows`.** Reserve them when you make the pipeline.
- **`ContactShadows::strength` or `thickness` must be in a range.** Correct the field and draw again. The last good frame stays.
- **A shader is missing.** Call `engine_stage_contact_shadows` for the target and build again.
- **Nothing changes.** Read `pipeline.contactShadows()`. If it is true, look at a small object in low sun from a few metres away. Large shadows look the same with and without them.

[How it works](engineering/how-it-works.md#contact-shadows-of-the-sun) · [The plan and its sources](engineering/shadows.md)
