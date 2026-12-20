# Sun shadows over a whole level

**19 December 2026 · rendering S1 · Opt-in.** Without this the sun casts one shadow map in a box around `Effects::center`, `Effects::extent` metres wide. A street or a field ends in light a few dozen metres from the player. Sun cascades fit 1 to 4 shadow pages to the camera, out to a distance you choose. They work on D3D12 and WebGPU with the same code.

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
- **An animated caster** (skinned, or marked dynamic) redraws every cascade its bounds reach, padded by its own size. Each coarser cascade also covers the ground near the camera, so a character beside the player redraws all of them every frame and one 100 m away redraws only the last. Each redraw is one depth pass over the casters in that cascade's box.
- **Turning or walking** usually redraws all of them.
- **Each view keeps its own.** With `cascades` pages per view, a still second view keeps its cascades while another view moves. With fewer, the views take turns and redraw every frame.

Check `shadowStats()` for updates.

## What it does

- **Fits the view.** Each cascade is a sphere around its slice of the camera's view, for perspective and orthographic cameras. Its size does not change when the camera turns.
- **Holds still.** The box moves in whole texels of its own page, so edges do not crawl as the camera turns or walks.
- **Reaches behind.** A tower behind the camera or above the view still casts into it. The box extends toward the sun over every caster in its column.
- **Covers its depth.** The depth range spans the receivers in the column away from the sun as well as the casters toward it, with a quarter to spare on each side, so ground seen from eye height in any direction stays inside its cascade.
- **Blends.** Near the edge of a cascade, sideways or in depth, a receiver mixes it with the next. Past `sunDistance` the shadow fades out over the last tenth.
- **Biases by texel.** Each cascade's depth bias is at least half its own texel size, so far cascades do not stripe flat lit ground. Curved ground is different: see [Limits](#limits). Its filter is at least one texel wide, so near edges do not show stairs.
- **Every view fits its own.** A monitor drawn with `renderTo` and the main view each get cascades for their own camera from the same pool. With pages for both, each keeps its own while still. Draw the monitor less often if its camera moves and that costs too much.

Surface shaders that cut out or dissolve change the shadow in every cascade. GPU and CPU skinning, `Pipeline::edit`, Stage spawns and removes, render targets, four samples and spot and point pages in the same pool all work with it. [Kit check](../examples/kit-check/README.md) and [Stage check](../examples/stage-check/README.md) test each on both backends.

## Limits

- A pipeline with `Quality::alternateRaster` cannot have shadow pages, so it cannot have cascades. The constructor names both settings. Choose one raster profile.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. Setting `directionalDivisions` still splits a cascade into finer pages but was not tested with fitted cascades. `Effects::extendSunReceivers` rejects directional pages as before.
- Only raster pipelines. DXR traces the sun itself.
- The cascades fit the camera, not the content. A camera with a far plane closer than `sunDistance` uses the far plane.
- An orthographic view is as wide at every depth, so it gets one cascade whatever `cascades` says. The pages for the others stay free.
- The light's axes come from the sun direction. When the sun passes within about 2.6° of straight up the axes turn by 90° and every cascade is drawn again once, with a visible jump in its stairs. Any continuous choice of axes has such a point somewhere. Keep a time-of-day sun off the zenith or accept one redraw there.
- Edges in far cascades show steps of one texel when a page is coarse for its distance. Shorten the distance or raise `pageSize`.
- **Curved ground under a low sun shows dark specks.** Rolling ground lit at a grazing angle shows dark specks on its lit slopes. The specks crawl as the camera moves. This happens with cascades and with nested sun pages, with every page filter, at 1× and 4×. Nested pages also show the triangle edges as dark lines, even with the sun 60° up. Flat ground and the contact shadows of small objects are not affected. [Kit check](../examples/kit-check/README.md#shadows-on-curved-ground) counts the specks with `--receiver` and fails on today's shaders: 229 specks in one view of a corrugated sheet with the sun 11° up. The cause is in how the page read handles a receiver. Each sample is compared with the plane of the receiver's own triangle, extended across a few texels. In a concave crease the neighbouring triangle rises above that plane, and more so the lower the sun. No setting removes the specks: `shadows::Options::bias` is a fixed offset in metres, and `Effects::bias` moves only the single sun map. The single sun map stripes the same ground in other places. Four fixes were tried and rejected; the [test log](progress.md#specks-on-curved-ground-under-a-low-sun) records them.
- Cost is shown above in passes, not milliseconds. Measure your own scene on your devices.

**Invalid input.** `setShadowPages` and `setSunCascades` throw `std::invalid_argument` and name the setting for zero or more than four cascades, a negative, infinite or NaN distance and a split outside 0 to 1. A pool too small for the cascades and the shadowed lights is rejected as soon as it is known, by `setShadowPages`, `setSunCascades` or `setLights`: `Quality::shadowPages (3) is smaller than the 4 pages shadows::Options needs: 3 sun cascades, 1 for light 0`. The last good options and lights stay in use after a rejected call. A distance at or under the camera's near plane can only be known when the frame is drawn, which then throws `shadows::Options::sunDistance (X m) and the camera far plane must exceed the camera near plane (Y m)`.

**Turn it off.** Call `setSunCascades(0, 0)` or `setShadowPages({})`, or make the pipeline without `shadowPages`. Frames drawn with the default `gpu::Quality{}` and `gpu::Effects{}` are byte for byte what they were before this feature.

## Why this technique

Cascaded shadow maps split the view by depth and give each piece its own map. Zhang, Sun, Xu and Lun's [parallel-split shadow maps](https://doi.org/10.1145/1128923.1128975) (VRCIA 2006) introduced the practical split, a blend of even and ratio spacing. Engel's "Cascaded Shadow Maps" (ShaderX5, 2006) described choosing the cascade per pixel. Valient's "Stable Rendering of Cascaded Shadow Maps" (ShaderX6, 2008) showed that a bounding sphere of the slice and a texel-snapped origin stop edges from crawling.

[three.js CSM](https://github.com/mrdoob/three.js/blob/dev/examples/jsm/csm/CSM.js) is an open implementation that ships. It uses the practical split with a fixed blend of 0.5, a square box from the slice's diagonal, snaps only across the light and pushes the box a fixed 200 m toward the sun to catch casters. RaySynapse snaps in all three axes and sizes the push from the casters actually in the column, so depth precision does not depend on a guess about the scene.

The simplest alternative is one large map around the player, which is what the stock path does. To match the first cascade's detail out to 80 m it would need a map roughly ten times wider. Virtual shadow maps give more detail per texel but need GPU feedback and page allocation every frame. Cascades reuse the page pool, the filter and the bias the renderer already had.
