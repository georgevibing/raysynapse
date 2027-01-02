# Sun shadows over a whole level

Up to four shadow maps, called cascades, follow the camera. They give soft shadows with fine detail nearby. Two wide maps can shade distant streets. On High a stationary sun can reuse small patches of shadow, called tiles, as you walk. The same game keeps its cascades on a smaller card or in the browser.

## Turn it on

A [new game](../examples/starter/README.md) uses three cascades on Medium and four on High. Both have [far shadows](#shade-the-distance) out to 320 m. High asks for tiles automatically. Low keeps one shadow map around the player.

In your own loop, include `<raysynapse/device/pipeline.hpp>`. Reserve one page per cascade for each view you draw, then choose the cascades once.

```cpp
raysynapse::gpu::Quality quality{.photometric = true, .shadowPages = 3, .pageSize = 1024};
raysynapse::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80); // Three cascades out to 80 m. setSunCascades(0, 0) turns them off.
// Every frame, as before. The sun is light.direction.
pipeline.draw(view, light, effects);
```

Stage the [page shaders](../raysynapse/device/README.md#local-lights-and-shadow-pages). Each view, including `renderTo`, draws from the same pool. `setSunCascades` keeps lights selected with `setShadowPages`. [District](../examples/district/README.md) uses three cascades to 90 m.

| Setting | Meaning | Default |
|---|---|---|
| `Options::sunDistance` | Metres of view depth that get sun shadows. The last tenth fades to lit. Zero keeps the nested cascades around `Effects::center` | 0 |
| `Options::cascades` | 1 to 4 with a distance. Each one is a page | 2 |
| `Options::sunSplit` | 0 spaces the cascades evenly, 1 spaces them by ratio. Between blends the two | 0.75 |
| `Options::sunReach` | Metres around the camera with [far shadows](#shade-the-distance). More than `sunDistance`, or zero for none | 0 |
| `Quality::pageSize` | Texels along a page side: 128, 256, 512 or 1024 | 256 |
| `Quality::shadowPages` | Pages in the pool. `cascades` for each view that keeps its cascades between frames, two more with `sunReach`, plus any for local lights | 0 |
| `shadows::Options::bias` | Least depth offset of every shadow page, in metres | 0.0005 |
| `Effects::bias` | Depth offset of the single sun map, which Low uses and the bounce light reads | 0.002 |

Shorten the distance or increase `pageSize` to sharpen the shadows.

### Reuse shadows while the camera moves

To match High in your own loop, set these fields **before** construction. Zero `shadowPages` lets the renderer count the ordinary pages. Reserve any extra views and lamps yourself.

```cpp
raysynapse::gpu::Quality q{.photometric = true, .pageSize = 1024};
q.sunCascades = 4;
q.sunDistance = 80;
q.sunReach = 320;
q.sunPoolMiB = raysynapse::render::shadows::SUN_POOL_MIB;
raysynapse::gpu::Pipeline pipeline(scene, config, q);
```

Between frames, call `pipeline.selectRaster(pipeline.rasterProfile(), 4, 80, 1024, 320, q.sunPoolMiB)` to return to High. Leaving out the last argument restores the ordinary pool. `Quality::sunCache` defaults to true. Set it to false to force cascades.

Tiles track streamed casters during warmup, even offscreen. In `pipeline.shadowStats()`, `sunCascades` and `sunTiles` overlap until `sunBlend` reaches one. `sunFallback` explains cascade use. `pipeline.rasterStorage().pages` reports depth bytes.

### Shade the distance

Add two wide maps to shade streets beyond the last cascade.

```cpp
raysynapse::gpu::Quality quality{.photometric = true, .shadowPages = 5, .pageSize = 1024}; // Two pages more.
raysynapse::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80, 320); // Cascades out to 80 m, far shadows out to 320 m.
```

In the starter set `sunReach` in the level row in `raster.hpp`. Zero turns it off. Say `style.moves` for doors, cars and lifts, as below.

### Let bodies move without drawing the place again

Save the depth of still objects to avoid redrawing them with every moving body.

```cpp
quality.movingShadows = true; // Before you create the Pipeline. Default false.
```

Skinned characters and surfaces whose shader moves them count as moving by themselves. Say it for anything else, such as a door or a car, in the draw policy:

```cpp
void configure(unsigned id, const raysynapse::render::Material&, raysynapse::render::DrawStyle& style) const {
    style.moves = isMoving[id]; // Your own list. Leave it set while the draw rests.
}
```

It works for the pages of the sun and of [shadowed lamps](display.md#cast-spotlight-shadows-in-every-view). The picture is the same.

### Change the edge filter

**The starter uses soft pages.** Hard edges and remaining receiver specks make the other filters a choice for your scene. In `raster.hpp` add `q.pageFilter = raysynapse::gpu::PageFilter::compact;` in `prepared` before returning q. Add `raysynapse_stage_page_filters(game)`. In your loop reserve pages with `q.shadowPages = 4;` before creating the Pipeline. There is no Effects selector. Use `raysynapse::gpu::PageFilter::soft` to restore the default. Keep the compact filter separate from lobes, occlusion, reflections, atmosphere and directional refinement.

### Trim static casters

[Compare CPU and GPU cost](../examples/sponza-gi/README.md#check-transparent-lighting-and-shadow-work). Disable if coverage changes. Fades redraw shadows. Geometry edits also invalidate bounds.

```cpp
auto options = render::shadows::Options::sun(4, 48);
options.trimSunCasters = true;
pipeline.setShadowPages(options);
```

### Group fitted updates

Try four sun pages between batches without local shadows.

```cpp
auto options = render::shadows::Options::sun(4, 48);
options.groupSunTexels = true;
pipeline.setShadowPages(options);
```

With local lights, change your existing selection. Fitted 512 and 1024 pages move in steps of 9 and 17 texels. Smaller pages, wide maps, active tiles and local lights keep their placement. If the blend steps visibly while panning, apply the selection with the flag off. Changing the selection resets history. Rebuild callers after updating the header.

## Cost

| Tier | Suggestion | Page memory | Sun depth passes per view per frame |
|---|---|---|---|
| Low | One sun map | 384 KiB in the switchable starter | No page draws |
| Medium | 3 cascades to 40 m and far maps to 320 m | 24 MiB | Up to 3 near and 2 far |
| High with room | Tiles, 4 cascades to 80 m while filling, far shadows to 320 m | 192 MiB | Only changed tiles once filled |
| High on smaller cards and WebGPU | 4 cascades to 80 m and far maps to 320 m | 24 MiB | Up to 4 near and 2 far |

A depth page uses `pageSize² × 4` bytes. The starter shares six 1024² layers across views. High can replace them with 192 layers of 512². A change of pool waits for the GPU on Direct3D 12 and restarts history. Both pools must fit briefly. It keeps Low's 512² sun map for [bounce panels](indirect-light.md#keep-a-supplied-panel-list), at `shadowResolution² × 20` bytes.

Walking usually redraws all near cascades. Still views reuse them until a caster moves or the sun turns.

A cascade that is redrawn often [leaves out casters](engineering/how-it-works.md#casters-nobody-needs) whose shadow you cannot see.

`Quality::movingShadows` doubles page memory to [save the depth of static casters](progress.md#keep-the-shadows-of-a-place-while-bodies-move). With that setting, allow 384 MiB in `sunPoolMiB` to keep tiles. Zero, the default in a bare pipeline, keeps the original allocation.

`shadowStats()` counts updates. The [compact filter](#change-the-edge-filter) reduces the cost of soft edges. See [filter timings](progress.md#what-the-shadows-cost-before-the-next-stage) and [far shadow timings](progress.md#sun-shadows-into-the-distance).

## Limits

- **Raster pipelines only.** DXR traces the sun itself.
- **Beyond `sunDistance` only what stands still has a shadow.** A character or a car has none there. Something that moves without `style.moves` draws both far maps again every frame.
- **Far shadows are coarse.** At a reach of 320 m a texel is 0.4 m wide, and 0.8 m beyond 160 m. A post or a narrow step in a wall is lost there.
- **Fitted cascades cover a moving sun, a cold cache, large cuts, distant coordinates and crowded motion.** They also cover orthographic cameras, pools of 16 pages or fewer and any pool too small for the grid and lamp roots. Filling tiles can cost more than drawing just the cascades. The 512² layers can soften lamp shadows and fitted edges far from the origin. A rock edge can still flicker as you pass it. See the [moving camera test](progress.md#sun-tiles-on-high).
- **Low draws one sun map** in a box around `Effects::center`, `Effects::extent` metres wide. So does a pipeline without pages. Shadows end at the edge of that box.
- **A surface almost along the sun's rays** can shade itself a little, up to about 1° off them. A roof closer above it than 32 shadow texels, 3 m where a texel is 10 cm, can let some sun through. Use more cascades or a shorter `sunDistance`.
- **A slight leak and a few specks remain**, mostly on curved terrain under a low sun, which can also leave a dashed pattern on a kerb. Give thin blockers a thickness.
- **Edges show steps** of one texel where a caster touches the surface it shades, such as a post on the ground. Bodies with a skeleton, [skin](skin.md) and [cloth with sheen](surfaces.md) get a soft edge there. [Contact shadows](contact-shadows.md) draw a sharp one.
- **The sun's width follows the single map.** Soft edges use `Effects::penumbra` divided by the pipeline's `shadowResolution`, even when only the pages are read. If you make that map smaller, scale `penumbra` with it, as `raster::frame` in the starter does.
- **Without `sunDistance` shadow pages cover the whole scene.** On wide land a texel is then metres wide.
- **Very large or high land in one model** leaves a gap between a foot and its shadow. Cut it into models up to 6 km wide. Stay near the origin and move the world: shadows start up to 3 cm later at 32 km and up to 10 cm at 100 km.
- **The cascades fit the camera.** A far plane closer than `sunDistance` ends them.
- **An orthographic view gets one cascade** whatever `cascades` says.
- **A sun that crosses straight overhead** makes the edge steps jump once. Keep a time-of-day sun 3° off the zenith.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. `Effects::extendSunReceivers` rejects directional pages.
- Both profiles of `Quality::alternateRaster` share the active pool.

## When it fails

- **High stays on cascades.** `SunFallback::memory` means the game budget was too small, the device could not report enough space or the allocation failed. The original pages keep drawing. This is expected on WebGPU. Select High again after freeing memory. To keep the original projection and cost, set `sunCache = false` before construction.
- **A setting is rejected.** `setShadowPages` and `setSunCascades` throw `std::invalid_argument` and name the setting: zero or more than four cascades, a negative, infinite or NaN distance, a split outside 0 to 1, or a reach that is no farther than the distance. The last good options and lights stay in use.
- **The pool is too small.** `setShadowPages`, `setSunCascades` and `setLights` check that the original pages hold every root map. Reserve more pages, reduce cascades or set reach to zero.
- **The frame throws.** Set both `sunDistance` and the far plane beyond the camera's near plane.
- **A moving character loses its shadow far away,** or beside a lamp with `movingShadows`. Its draw bounds did not follow the deformed mesh. Update them from `Skinning::bounds` after posing, as the [skinning guide](skinning.md#behavior-and-compatibility) says. Stage does this for you. Where bounds cannot follow, pad them with `DrawStyle::padding` by the furthest a vertex can move.
- **Far shadows look blocky.** Shorten the distance or raise `pageSize`.
- **Turn it off.** Call `setSunCascades(0, 0)` or `setShadowPages({})`, or make the pipeline without `shadowPages`.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#sun-shadows-75) · [How it works](engineering/how-it-works.md#sun-shadows)
