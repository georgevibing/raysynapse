# Ray-traced shadows

Ray-traced shadows follow the exact shape of what throws them. A foot meets the ground, rough stone gets every small shadow, and edges grow softer with distance. The sun and up to four lamps can use them on Direct3D 12 and [native Vulkan](../raysynapse/device/README.md#try-vulkan). Every other device draws the same scene with shadow maps and contact shadows.

## Turn it on

Link `RaySynapse::device`. In CMake call `raysynapse_stage_pipeline(game)`, `raysynapse_stage_photometric(game)` and `raysynapse_stage_ray_shadows(game)`. Keep `raysynapse_stage_contact_shadows(game)` for the devices that cannot trace. The order of the calls does not matter.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.rayShadows = true;     // Once, when you make the pipeline.
q.contactShadows = true; // For devices that cannot trace.
q.sunCascades = 4;
q.sunDistance = 80;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

raysynapse::gpu::Effects fx;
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

The trees take about 30 bytes for each triangle of the different meshes. Copies of a mesh share one. The passes take 12 bytes for each pixel.

Every animated body has a tree of its own that follows its pose. Close to the camera the tree has all of its triangles. Further away it takes one of the [simpler versions](lod.md#animated-models-on-a-stage) that the importer made, as long as its shadow stays within a pixel. `Stage::detail` sets that number. A body of 210,000 triangles takes 12.5 MiB at any distance. A frame with thirty of them takes [3.8 to 5.9 ms](progress.md#simpler-trees-for-bodies-in-traced-shadows) on an RTX 4090, and 1.6 to 1.8 with the maps. The first frame after a cut takes 2.4 to 3.6 ms longer for such a crowd, and a respawn has that frame too, because the renderer takes [a sudden jump of the camera](cameras.md#history-and-jitter) for a cut. While a crowd is near, set `effects.rayShadows.enabled = false;` and the maps draw.

A pipeline that reserves rays takes 3 to 5% longer for its scene pass on such a card, also while `enabled` is off. When a player turns them off for good, make the pipeline again without `Quality::rayShadows`. A game that does not reserve them pays nothing.

The Windows build compiles a second version of each camera program with shadow pages. That is three more programs and 0.5 MB for each material shader of your own with probe light, five with `LOBES`, and 17 programs and 3.4 MB for the starter. [How much a pipeline saves without them](progress.md#ray-traced-shadows-cost-only-the-games-that-have-them).

## Limits

- **Hardware support.** Use DXR on Windows or Vulkan 1.2 with ray queries and acceleration structures. Vulkan uses the centre filter on shadow pages. Try the [paired checks](../raysynapse/device/tests/pictures/ray-shadow-tests.cpp) for cutout casters, material, grid and baked lighting cameras. `rayShadows().reason` explains a whole-view fallback. It stays empty when rays and maps share the view.
- **The maps still draw.** Hair, light through thin leaves and what comes in during a load read them. Set `movingShadows` to keep them cheap.
- **A scene comes in over some frames.** The card builds half a million triangles a frame, and the maps draw until all of it is there. A new object below that size has its shadow in its first frame.
- **Some objects keep their maps.** Rays see neither how a host shader bends grass or cuts holes, nor the finest pieces of a [model that streams](virtual-geometry.md#read-the-detail-while-you-play). While such an object casts, the maps count as well, so no shadow is missing.
- **Glass, thin lines, mirrors and shaders that [look behind their surface](shaders.md#look-behind-the-surface)** show the shadow maps, because rays only look from what wrote the depth. One that lies on a solid surface, like a puddle, takes the shade that rays found on that surface. [How close that is](engineering/how-it-works.md#ray-traced-shadows).
- **Tested up to 32 km from the origin.** The ground was right in [all tests](progress.md#ground-that-turned-dark-with-ray-traced-shadows) up to 32 km at eye height, and up to 8 km from high up, for level views and for lamps. The [starter](../examples/starter/README.md) turns these shadows on at High. Far out, their edges move a little from frame to frame. In a larger world, keep the player near the origin and move the world.
- **No contact shadows beside rays.** Lamps past `lamps` and objects that keep their maps go without them.
- **Memory.** New trees take at most half of the graphics memory that is free, or half of the card when a Vulkan driver does not say what is free. A scene that needs more keeps its maps. Trees that are there stay, also while `enabled` is off, so that rays return at once.
- **Stock cutouts.** Rays test the colour texture at mip zero with the material and vertex alpha against `Material::cutoff`. Animated vertices that store motion in their colour use a vertex alpha of one. Vulkan needs `runtimeDescriptorArray` and `shaderSampledImageArrayNonUniformIndexing` for these casters. The compute passes need five storage buffers and room for depth plus one sampled image per material. If these features or limits are missing, cutouts keep mapped shadows and eligible opaque casters can still use rays.
- **A few pixels can change between two runs on Vulkan.** Most likely they lie at the edges of these shadows. In [our tests](progress.md#a-few-different-pixels-between-two-runs-on-vulkan) it was at most 30 in a picture, most of them by 1 of 255, which is too little to see. Allow for such pixels when you compare pictures, or draw the shadow maps for the comparison with `effects.rayShadows.enabled = false;`.
- **Bodies without simpler versions** keep every triangle in their tree. Import a model again if an older version of RaySynapse made its file.
- **Raster pipelines only,** with shadow pages. Layer inspection and `jointFiltering` draw the maps.

## When it fails

- **`Quality::rayShadows requires Quality::photometric`, or `requires raster`.** Set `q.photometric = true` and leave `Quality::tracing` at raster.
- **`Effects::rayShadows requires Quality::rayShadows`.** Reserve them when you make the pipeline.
- **`RayShadows::lamps` or `rays` must be in a range.** Correct the field and draw again. The last good frame stays.
- **`Quality::rayShadows needs rays-….dxil`, or another shader is missing.** Call `raysynapse_stage_ray_shadows` for the target and build again. If you copy shader files yourself, take those that start with `rays-` and `bare-rays-` too. Vulkan also needs `ray-first-cut.spv` and `ray-edge-cut.spv` when a stock cutout first casts a traced shadow.
- **`drawn` is false.** Read `reason`. A loading scene needs some frames. A view that neither the sun nor a lamp with a shadow map reaches has nothing to trace, and neither has a scene without an object that rays can hit. When the card runs out of memory, the maps draw and rays try again after 300 frames or a scene edit.

[How it works](engineering/how-it-works.md#ray-traced-shadows) · [The plan and its sources](engineering/shadows.md)
