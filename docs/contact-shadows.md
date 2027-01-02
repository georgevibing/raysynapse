# Contact shadows

Contact shadows add the fine shadows of the sun and of lamps that a shadow map is too coarse for. A foot meets the ground, the joints of a stone wall get dark and a strap throws a thin line. They come from the picture itself, so they are sharp at any distance. The shadow map keeps drawing everything larger.

## Turn it on

**The starter draws them at Medium and High.** The `true` near the end of a row in `raster.hpp` turns them on or off. After a draw, read `rendering.contactShadows` and `rendering.contactLamps` in the [starter state](../examples/starter/template/AGENTS.md).

### Use your own loop

Link `RaySynapse::device`. In CMake call `raysynapse_stage_pipeline(game)`, `raysynapse_stage_photometric(game)` and `raysynapse_stage_contact_shadows(game)`.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.contactShadows = true; // Once, when you make the pipeline.
q.sunCascades = 3;       // Direct3D 12 needs shadow pages for them.
q.sunDistance = 40;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

raysynapse::gpu::Effects fx;
fx.contactShadows.enabled = true;
pipeline.draw(view, light, fx);
```

`pipeline.contactShadows()` is true when the last view drew them. Clear `enabled` to stop. The memory stays until you make a pipeline without the reservation.

### Light a scene with lamps

Every lamp with a [shadow map](display.md#cast-spotlight-shadows-in-every-view) can have them too. There is nothing more to turn on:

```cpp
pipeline.setLights(lamps);
pipeline.setShadowPages({.lights = {0, 1, 2}, .divisions = 1}); // Which lamps have a shadow map.
fx.contactShadows.enabled = true;
```

Up to four lamps get them, those that light the view most. A lamp fades out before another takes its place, so none jumps. `pipeline.contactLamps()` says how many the last view had.

### Controls

| Field | Default | What to change |
| --- | --- | --- |
| `enabled` | `false` | Set to `true` after reserving them |
| `strength` | 1 | 1 is as dark as the shadow map, 0 is nothing |
| `lamps` | 4 | How many lamps get them at most. 0 leaves them to the sun |
| `thickness` | 0.005 | How thick a surface counts, as a share of its distance to the camera. More catches thin things and can add a dark rim beside close objects. At most 0.1 |
| `length` | 0.06 | How long a shadow can get, as a share of the height of the view. At most 1 |

## Cost

About 0.1 ms at 1920 × 1080 on an RTX 4090 for the sun, and 0.1 to 0.15 ms for one lamp that lights the whole view. Four such lamps take about 0.3 ms, and lamps far away less. It does not grow with the scene or with the number of casters. It grows with `length`, and with more pixels twice: there are more of them, and each looks at more on its way. The shade takes 4 bytes for each pixel, and 4 more while lamps have a shadow map. A view that has no depth pass yet draws one first, so a scene that is heavy in triangles pays more. [Measured for the sun](progress.md#contact-shadows-from-the-sun) and [for lamps](progress.md#contact-shadows-from-lamps).

## Limits

- **Only what the picture shows can cast.** Something outside the view or behind another object throws no contact shadow. The shadow map still draws its own.
- **They reach 6% of the height of the view,** at every resolution the same. Beyond that the shadow map takes over. However large you set `length`, a pixel looks at 256 others at most.
- **Lamps need a shadow map.** One without it lights through everything, as before.
- **The first 25 cm around a lamp cast nothing,** so its own shade or bracket does not darken the room. The shadow map still draws them.
- **Hair and the far side of thin leaves** use the shadow map alone.
- **Glass** gets none. What stands behind it does.
- **The shadow map draws alone** in layer inspection, with `jointFiltering` and on Direct3D 12 without shadow pages. In a browser also where the picture needs a larger buffer than the device allows. If there is room for the sun but not for lamps, only the sun has them. Vulkan and WebGPU reserve room for the sun first, even when only lamps ask, and check again for each view. A smaller render size frees room for both. `pipeline.contactShadows()` and `contactLamps()` say what drew, and the picture stays complete.
- **Raster pipelines only.** Ray-traced pipelines trace the sun. Where [ray-traced shadows](ray-traced-shadows.md) draw, they take the place of these.

## When it fails

- **`Quality::contactShadows requires Quality::photometric`, or `requires raster`.** Set `q.photometric = true` and leave `Quality::tracing` at raster.
- **`Effects::contactShadows requires Quality::contactShadows`.** Reserve them when you make the pipeline.
- **`ContactShadows::strength`, `thickness`, `length` or `lamps` must be in a range.** Correct the field and draw again. The last good frame stays.
- **A shader is missing.** Call `raysynapse_stage_contact_shadows` for the target and build again.
- **A lamp has none.** Read `pipeline.contactLamps()`. If it is 0, the lamp is not in the list of `setShadowPages`, or its light does not reach the view.
- **Nothing changes.** Read `pipeline.contactShadows()`. If it is true, look at a small object in low sun from a few metres away. Large shadows look the same with and without them.

[How it works](engineering/how-it-works.md#contact-shadows-of-the-sun-and-of-lamps) · [The plan and its sources](engineering/shadows.md)
