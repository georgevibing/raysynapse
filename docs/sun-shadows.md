# Sun shadows over a whole level

**The starter uses soft pages.** Hard edges and remaining receiver specks make the other filters a choice for your scene. In `raster.hpp` add `q.pageFilter = engine::gpu::PageFilter::compact;` in `prepared` before returning q. Add `engine_stage_page_filters(game)`. In your loop reserve pages with `q.shadowPages = 4;` before creating the Pipeline. There is no Effects selector. Use `engine::gpu::PageFilter::soft` to restore the default. Keep the compact filter separate from lobes, occlusion, reflections, atmosphere and directional refinement.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Without this the sun casts one shadow map in a box around `Effects::center`, `Effects::extent` metres wide. A street or a field ends in light a few dozen metres from the player. Sun cascades fit 1 to 4 shadow pages to the camera, out to a distance you choose. They work on D3D12 and WebGPU with the same code.

## Turn it on

Include `<engine/device/pipeline.hpp>`. Reserve one page per cascade for each view you draw when you make the pipeline, then choose the cascades once.

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 3, .pageSize = 1024};
engine::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80); // Three cascades out to 80 m. setSunCascades(0, 0) turns them off.
// Every frame, as before. The sun is light.direction.
pipeline.draw(view, light, effects);
```

`setSunCascades` keeps the rest of the current `shadows::Options`, so shadowed lights chosen with `setShadowPages` stay. It is the same as `setShadowPages(shadows::Options::sun(3, 80))` when there are none. A fitted cascade is one whole page unless you set `directionalDivisions`.

Stage the photometric and page shaders as for [shadow pages](../engine/device/README.md#local-lights-and-shadow-pages). Nothing else changes. Each view's camera decides where the cascades go, so `Effects::center` and `extent` keep placing only the sun map that feeds the bounce light.

Try it in [District](../examples/district/README.md), which uses three cascades out to 90 m over its streets, or in a [new game](../examples/starter/README.md), whose Medium and High presets use three and four. Low keeps one map.

## Choose the number and the distance

| Setting | Meaning | Default |
|---|---|---|
| `Options::sunDistance` | Metres of view depth that get sun shadows. The last tenth fades to lit. Zero keeps the nested cascades around `Effects::center`. | 0 |
| `Options::cascades` | 1 to 4 with a distance. Each one is a page | 2 |
| `Options::sunSplit` | 0 spaces the cascades evenly, 1 spaces them by ratio. Between blends the two | 0.75 |
| `Quality::pageSize` | Texels along a page side: 128, 256, 512 or 1024 | 256 |
| `Quality::shadowPages` | Pages in the pool. `cascades` for each view that keeps its cascades between frames, plus any for local lights | 0 |

The first cascade ends near `near × (D / near)^(1/N)` blended with `D / N`. With N = 3, D = 80, near = 0.1 and the default split it covers the first 7 m, so the ground around the player gets the finest texels. A texel of cascade *i* is about `2 × radius / pageSize` metres, where the radius bounds that slice of the view. Doubling `pageSize` halves it. Halving D shrinks the far cascades most.

| Tier | Suggestion | Page memory | Sun depth passes per view per frame |
|---|---|---|---|
| Low | Off. One sun map | 0 | 0 |
| Medium | 3 cascades of 512, D = 40 m | 3 MiB | 0 still, 1 to 3 with an animated caster, up to 3 moving |
| High | 4 cascades of 1024, D = 80 to 160 m | 16 MiB | 0 still, 1 to 4 with an animated caster, up to 4 moving |

Each page holds `pageSize² × 4` bytes of depth: 1 MiB at 512 and 4 MiB at 1024. The pipeline also keeps its sun map, `Quality::shadowResolution²` × 4 bytes, for the bounce light: 4 MiB at 1024 and 16 MiB at 2048. The starter's Medium and High keep it.

A cascade is drawn again only when its snapped position, size or casters change:

- **A still camera with still casters** draws none.
- **An animated caster** (skinned, or marked dynamic) redraws every cascade its bounds reach, padded by its own size. Each coarser cascade also covers the ground near the camera, so a character beside the player redraws all of them every frame and one 100 m away redraws only the last. Each redraw is one depth pass over the casters in that cascade's box. This relies on the draw bounds following the deformed mesh: update them from `Skinning::bounds` after posing, as the [skinning bounds contract](skinning.md#behavior-and-compatibility) says (Stage does this for you). A host that moves vertices without updating the bounds loses the shadow in cascades the stale box does not reach. Where bounds cannot follow, pad them with `DrawStyle::padding` (or `shadows::State::padding`) by the furthest a vertex can move.
- **Turning or walking** usually redraws all of them.
- **Each view keeps its own.** With `cascades` pages per view, a still second view keeps its cascades while another view moves. With fewer, the views take turns and redraw every frame.

Check `shadowStats()` for updates.

## What it does

- **Fits the view.** Each cascade is a sphere around its slice of the camera's view, for perspective and orthographic cameras. Its size does not change when the camera turns.
- **Holds still.** The box moves in whole texels of its own page, so edges do not crawl as the camera turns or walks.
- **Reaches behind.** A tower behind the camera or above the view still casts into it. The box extends toward the sun over every caster in its column.
- **Covers its depth.** The depth range spans the receivers in the column away from the sun as well as the casters toward it, with a quarter to spare on each side, so ground seen from eye height in any direction stays inside its cascade.
- **Blends.** Near the edge of a cascade, sideways or in depth, a receiver mixes it with the next. Past `sunDistance` the shadow fades out over the last tenth.
- **Biases by texel.** Each cascade's depth bias is at least half its own texel size, so far cascades do not stripe flat lit ground. Its filter is at least one texel wide, so near edges do not show stairs.
- **Trusts the receiver's plane only toward the light.** Each filter sample is compared with the plane of the receiver's own triangle, extended to the sample. Where that plane falls away from the light, the sample is compared with the receiver's own depth instead, so a lit slope that rises out of a concave crease next to the pixel no longer shadows it. Where the plane comes toward the light, the sample allows twice that rise. This applies to every page filter, for cascades and nested sun pages, and costs one `abs` and one multiply-add per sample. The comparison at the pixel itself is unchanged, so contact shadows stay attached. The price is at the edge of very low casters. A blocker beside the pixel and less than about a texel above the receiver's plane is ignored on the side facing the sun, so the penumbra of such a caster narrows by less than a texel.
- **Two bias settings, one for each path.** `shadows::Options::bias`, in metres (default 0.0005), is the least depth offset of every shadow page: sun cascades, nested sun pages and local lights. Fitted cascades add half their own texel on top of it. `Effects::bias` (default 0.002) moves only the single sun map, which Low uses and which the bounce light reads. Neither one changes the other path.
- **Every view fits its own.** A monitor drawn with `renderTo` and the main view each get cascades for their own camera from the same pool. With pages for both, each keeps its own while still. Draw the monitor less often if its camera moves and that costs too much.

Surface shaders that cut out or dissolve change the shadow in every cascade. GPU and CPU skinning, `Pipeline::edit`, Stage spawns and removes, render targets, four samples and spot and point pages in the same pool all work with it. [Kit check](../examples/kit-check/README.md) and [Stage check](../examples/stage-check/README.md) test each on both backends.

## Cost

The starter reserves three 512² pages for Medium and four 1024² pages for High when used separately.

## Limits

A slight leak and 11 specks remain against zero. Low sun can leave a dashed pattern on a kerb. Inspect a grazing view before approving contact.

- A pipeline with `Quality::alternateRaster` shares its page pool between profiles. Fit it at setup with `Quality::sunCascades` and `Quality::sunDistance`. Use `pipeline.selectRaster(profile, 3, 40, 512)` to switch between frames and fit three 512² pages within a larger reservation.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. Setting `directionalDivisions` still splits a cascade into finer pages but was not tested with fitted cascades. `Effects::extendSunReceivers` rejects directional pages as before.
- Only raster pipelines. DXR traces the sun itself.
- The cascades fit the camera, not the content. A camera with a far plane closer than `sunDistance` uses the far plane.
- An orthographic view is as wide at every depth, so it gets one cascade whatever `cascades` says. The pages for the others stay free.
- The light's axes come from the sun direction. When the sun passes within about 2.6° of straight up the axes turn by 90° and every cascade is drawn again once, with a visible jump in its stairs. Any continuous choice of axes has such a point somewhere. Keep a time-of-day sun off the zenith or accept one redraw there.
- Edges in far cascades show steps of one texel when a page is coarse for its distance. Shorten the distance or raise `pageSize`.
- Curved terrain under low sunlight still shows isolated specks. Give thin blockers a finite thickness and check their contact in motion.

- Cost is shown above in passes, not milliseconds. Measure your own scene on your devices.

**Invalid input.** `setShadowPages` and `setSunCascades` throw `std::invalid_argument` and name the setting for zero or more than four cascades, a negative, infinite or NaN distance and a split outside 0 to 1. A pool too small for the cascades and the shadowed lights is rejected as soon as it is known, by `setShadowPages`, `setSunCascades` or `setLights`: `Quality::shadowPages (3) is smaller than the 4 pages shadows::Options needs: 3 sun cascades, 1 for light 0`. The last good options and lights stay in use after a rejected call. A distance at or under the camera's near plane can only be known when the frame is drawn, which then throws `shadows::Options::sunDistance (X m) and the camera far plane must exceed the camera near plane (Y m)`.

**Turn it off.** Call `setSunCascades(0, 0)` or `setShadowPages({})`, or make the pipeline without `shadowPages`. Frames drawn with the default `gpu::Quality{}` and `gpu::Effects{}` are byte for byte what they were before this feature.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#sun-shadows-75)

### Why this technique

[Technical notes](engineering/measurements.md#sun-shadows-95)
