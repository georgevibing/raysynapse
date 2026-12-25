# Sun shadows over a whole level

The sun casts soft shadows as far as you choose, not only in a box around the player. Up to four shadow maps, called cascades, follow the camera: fine near it and coarser further out. The same code runs on Direct3D 12 and WebGPU.

## Turn it on

A [new game](../examples/starter/README.md) already has them: three cascades on Medium and four on High. Low keeps one shadow map around the player.

In your own loop, include `<engine/device/pipeline.hpp>`. Reserve one page per cascade for each view you draw, then choose the cascades once.

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 3, .pageSize = 1024};
engine::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80); // Three cascades out to 80 m. setSunCascades(0, 0) turns them off.
// Every frame, as before. The sun is light.direction.
pipeline.draw(view, light, effects);
```

Stage the photometric and page shaders as for [shadow pages](../engine/device/README.md#local-lights-and-shadow-pages). Each view's camera places its own cascades, so a monitor drawn with `renderTo` gets its own from the same pool. `setSunCascades` keeps the shadowed lights you chose with `setShadowPages`. Surface shaders that cut out or dissolve, skinning, Stage edits and render targets all work with it. [District](../examples/district/README.md) uses three cascades out to 90 m over its streets.

| Setting | Meaning | Default |
|---|---|---|
| `Options::sunDistance` | Metres of view depth that get sun shadows. The last tenth fades to lit. Zero keeps the nested cascades around `Effects::center` | 0 |
| `Options::cascades` | 1 to 4 with a distance. Each one is a page | 2 |
| `Options::sunSplit` | 0 spaces the cascades evenly, 1 spaces them by ratio. Between blends the two | 0.75 |
| `Quality::pageSize` | Texels along a page side: 128, 256, 512 or 1024 | 256 |
| `Quality::shadowPages` | Pages in the pool. `cascades` for each view that keeps its cascades between frames, plus any for local lights | 0 |
| `shadows::Options::bias` | Least depth offset of every shadow page, in metres | 0.0005 |
| `Effects::bias` | Depth offset of the single sun map, which Low uses and the bounce light reads | 0.002 |

The first cascade covers the ground around the player and gets the finest texels. Doubling `pageSize` halves the size of a texel. Halving the distance sharpens the far cascades most.

### Let bodies move without drawing the place again

A body that moves redraws every page it shows in, with the whole place in it. Keep the place apart instead:

```cpp
quality.movingShadows = true; // Before you create the Pipeline. Default false.
```

Skinned characters count as moving by themselves, and so do surfaces whose shader moves them. Say it for anything else that moves, such as a door or a car, in the draw policy:

```cpp
void configure(unsigned id, const engine::render::Material&, engine::render::DrawStyle& style) const {
    style.moves = isMoving[id]; // Your own list. Leave it set while the draw rests.
}
```

It works for the pages of the sun and of [shadowed lamps](display.md#cast-spotlight-shadows-in-every-view). The picture is the same.

### Change the edge filter

**The starter uses soft pages.** Hard edges and remaining receiver specks make the other filters a choice for your scene. In `raster.hpp` add `q.pageFilter = engine::gpu::PageFilter::compact;` in `prepared` before returning q. Add `engine_stage_page_filters(game)`. In your loop reserve pages with `q.shadowPages = 4;` before creating the Pipeline. There is no Effects selector. Use `engine::gpu::PageFilter::soft` to restore the default. Keep the compact filter separate from lobes, occlusion, reflections, atmosphere and directional refinement.

## Cost

| Tier | Suggestion | Page memory | Sun depth passes per view per frame |
|---|---|---|---|
| Low | Off. One sun map | 0 | 0 |
| Medium | 3 cascades of 1024, D = 40 m | 12 MiB | 0 still, 1 to 3 with an animated caster, up to 3 moving |
| High | 4 cascades of 1024, D = 80 to 160 m | 16 MiB | 0 still, 1 to 4 with an animated caster, up to 4 moving |

A page holds `pageSize² × 4` bytes of depth: 1 MiB at 512 and 4 MiB at 1024. The starter reserves four pages on both tiers, so Medium holds 16 MiB too. The pipeline also keeps its single sun map, `shadowResolution² × 20` bytes. With cascades fitted, only the [supplied bounce panels](indirect-light.md#keep-a-supplied-panel-list) read it, so it is not drawn without them. The starter keeps the 512² map that Low uses.

A cascade is drawn again only when its position, its size or its casters change:

- **Still camera, still casters.** None.
- **An animated caster.** The cascades that show its shadow. A character beside the player redraws the nearest one or two each frame. One 100 m away redraws only the last.
- **Turning or walking.** Usually all of them.
- **Several views.** With `cascades` pages for each view, a still view keeps its cascades while another moves. With fewer, the views take turns and redraw every frame.

A cascade that is redrawn often [leaves out casters](engineering/how-it-works.md#casters-nobody-needs) whose shadow you cannot see: those with their shadow outside the view, and those a finer cascade already covers. The picture stays the same and there is nothing to set. A cascade that has rested draws every caster once. So does every cascade of a view that shows a [planar mirror](reflections.md). With fog fewer casters are left out, because fog shows shadows in the air.

With `Quality::movingShadows` a page keeps the depth of what stands still in a second layer. When only bodies move, the page is copied from there and takes their triangles alone, however large the place is. This needs as much memory again as the pages, at most 64 MiB, and one copy for each such page. `rasterStorage().pages` holds both layers and `shadowStats().kept` counts the pages. [Measured in a large scene](progress.md#keep-the-shadows-of-a-place-while-bodies-move).

`shadowStats()` counts the updates. The depth passes are cheap. Most of the time goes to the soft edge while the scene is shaded: [on a MacBook Air](progress.md#what-the-shadows-cost-before-the-next-stage) a quarter to half of the frame. The [compact filter](#change-the-edge-filter) saves most of that in the starter. Measure your own scene on your devices.

## Limits

- **Raster pipelines only.** DXR traces the sun itself.
- **A camera that moves still draws the pages of the sun in full.** `movingShadows` helps them while the camera rests, and the pages of lamps always. Something that moves without `style.moves` draws its pages in full too. Without shadow pages the setting does nothing.
- **Low draws one sun map** in a box around `Effects::center`, `Effects::extent` metres wide. So does a pipeline without pages. Shadows end at the edge of that box.
- **A surface almost along the sun's rays** can shade itself a little, up to about 1° off them. A roof closer above it than 32 shadow texels, 3 m where a texel is 10 cm, can let some sun through. Use more cascades or a shorter `sunDistance`.
- **A slight leak and a few specks remain**, mostly on curved terrain under a low sun, which can also leave a dashed pattern on a kerb. Give thin blockers a thickness and check contact in a grazing view.
- **Edges show steps** of one texel where a caster touches the surface it shades, such as a post on the ground. Bodies with a skeleton, [skin](skin.md) and [cloth with sheen](surfaces.md) get a soft edge there. [Contact shadows](contact-shadows.md) draw a sharp one. Steps also show faintly under a low sun or on a page that is coarse for its distance.
- **The sun's width follows the single map.** Soft edges use `Effects::penumbra` divided by the pipeline's `shadowResolution`, even when only the pages are read. If you make that map smaller, scale `penumbra` by the same factor or far shadows get softer. The starter does this in `raster::frame`.
- **The cascades fit the camera, not the content.** A camera whose far plane is closer than `sunDistance` uses the far plane.
- **An orthographic view gets one cascade** whatever `cascades` says, because it is as wide at every depth. The other pages stay free.
- **A sun that crosses straight overhead** makes every cascade redraw once, with a visible jump in the edge steps, within about 2.6° of the zenith. Keep a time-of-day sun off the zenith or accept one redraw there.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. `directionalDivisions` still splits a cascade into finer pages but was not tested with fitted cascades. `Effects::extendSunReceivers` rejects directional pages.
- A pipeline with `Quality::alternateRaster` shares its page pool between profiles. Fit it at setup with `Quality::sunCascades` and `Quality::sunDistance`, and switch between frames with `pipeline.selectRaster(profile, 3, 40, 512)`. A smaller page size replaces the pool, so memory follows the size in use.

## When it fails

- **A setting is rejected.** `setShadowPages` and `setSunCascades` throw `std::invalid_argument` and name the setting: zero or more than four cascades, a negative, infinite or NaN distance, or a split outside 0 to 1. The last good options and lights stay in use.
- **The pool is too small.** `setShadowPages`, `setSunCascades` or `setLights` rejects it as soon as it is known: `Quality::shadowPages (3) is smaller than the 4 pages shadows::Options needs: 3 sun cascades, 1 for light 0`. Reserve more pages or ask for fewer cascades.
- **The frame throws.** A distance at or under the camera's near plane is only known when the frame is drawn: `shadows::Options::sunDistance (X m) and the camera far plane must exceed the camera near plane (Y m)`.
- **A moving character loses its shadow far away,** or beside a lamp with `movingShadows`. Its draw bounds did not follow the deformed mesh. Update them from `Skinning::bounds` after posing, as the [skinning guide](skinning.md#behavior-and-compatibility) says. Stage does this for you. Where bounds cannot follow, pad them with `DrawStyle::padding` by the furthest a vertex can move.
- **Far shadows look blocky.** Shorten the distance or raise `pageSize`.
- **Turn it off.** Call `setSunCascades(0, 0)` or `setShadowPages({})`, or make the pipeline without `shadowPages`. A default `gpu::Quality{}` and `gpu::Effects{}` draw exactly what they drew before this feature.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#sun-shadows-75) · [How it works](engineering/how-it-works.md#sun-shadows)
