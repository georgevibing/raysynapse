# Sun shadows over a whole level

**19 December 2026 · rendering S1 · Opt-in.** Without this the sun casts one shadow map in a box around `Effects::center`, `Effects::extent` metres wide. A street or a field ends in light a few dozen metres from the player. Sun cascades fit 1 to 4 shadow pages to the camera, out to a distance you choose. They work on D3D12 and WebGPU with the same code.

## Turn it on

Include `<engine/device/pipeline.hpp>`. Reserve one page per cascade when you make the pipeline, then choose the cascades once.

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 3, .pageSize = 1024};
engine::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setShadowPages({.directional = true, .divisions = 1, .cascades = 3, .sunDistance = 80});
// Every frame, as before. The sun is light.direction.
pipeline.draw(view, light, effects);
```

Stage the photometric and page shaders as for [shadow pages](../engine/device/README.md#local-lights-and-shadow-pages). Nothing else changes. Each view's camera decides where the cascades go, so `Effects::center` and `extent` keep placing only the sun map that feeds the bounce light.

Try it in [District](../examples/district/README.md), which uses three cascades out to 90 m over its streets, or in a [new game](../examples/starter/README.md), whose Medium and High presets use three and four. Low keeps one map.

## Choose the number and the distance

| Setting | Meaning | Default |
|---|---|---|
| `Options::sunDistance` | Metres of view depth that get sun shadows. The last tenth fades to lit. Zero keeps the nested cascades around `Effects::center`. | 0 |
| `Options::cascades` | 1 to 4 with a distance. Each one is a page | 2 |
| `Options::sunSplit` | 0 spaces the cascades evenly, 1 spaces them by ratio. Between blends the two | 0.75 |
| `Quality::pageSize` | Texels along a page side: 128, 256, 512 or 1024 | 256 |
| `Quality::shadowPages` | Pages in the pool. At least `cascades`, plus any for local lights | 0 |

The first cascade ends near `near × (D / near)^(1/N)` blended with `D / N`. With N = 3, D = 80, near = 0.1 and the default split it covers the first 7 m, so the ground around the player gets the finest texels. A texel of cascade *i* is about `2 × radius / pageSize` metres, where the radius bounds that slice of the view. Doubling `pageSize` halves it. Halving D shrinks the far cascades most.

| Tier | Suggestion | Memory | Sun depth passes when the camera moves |
|---|---|---|---|
| Low | Off. One sun map | 0 | 0 |
| Medium | 3 cascades of 512, D = 40 m | 3 MiB | up to 3 per view |
| High | 4 cascades of 1024, D = 80 to 160 m | 16 MiB | up to 4 per view |

Each page holds `pageSize² × 4` bytes of depth: 1 MiB at 512 and 4 MiB at 1024. A cascade is drawn again only when its snapped position, size or casters change. A still camera with still casters draws none. Turning or walking usually redraws all of them, one depth pass each over the casters in its box. Check `shadowStats()` for updates.

## What it does

- **Fits the view.** Each cascade is a sphere around its slice of the camera's view, for perspective and orthographic cameras. Its size does not change when the camera turns.
- **Holds still.** The box moves in whole texels of its own page, so edges do not crawl as the camera turns or walks.
- **Reaches behind.** A tower behind the camera or above the view still casts into it. The box extends toward the sun over every caster in its column.
- **Blends.** Near the edge of a cascade a receiver mixes it with the next. Past `sunDistance` the shadow fades out over the last tenth.
- **Biases by texel.** Each cascade adds half its own texel size to the depth bias, so far cascades do not stripe lit ground.
- **Every view fits its own.** A monitor drawn with `renderTo` and the main view each get cascades for their own camera from the same pool. Two views that differ redraw the cascades twice a frame. Draw the monitor less often, or use fewer cascades in it, if that costs too much.

Surface shaders that cut out or dissolve change the shadow in every cascade. GPU and CPU skinning, `Pipeline::edit`, Stage spawns and removes, render targets, four samples and spot and point pages in the same pool all work with it. [Kit check](../examples/kit-check/README.md) and [Stage check](../examples/stage-check/README.md) test each on both backends.

## Limits

- A pipeline with `Quality::alternateRaster` cannot have shadow pages, so it cannot have cascades. The constructor names both settings. Choose one raster profile.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. `directionalDivisions` still splits a cascade into finer pages but was not tested with fitted cascades. `Effects::extendSunReceivers` rejects directional pages as before.
- Only raster pipelines. DXR traces the sun itself.
- The cascades fit the camera, not the content. A camera with a far plane closer than `sunDistance` uses the far plane.
- An orthographic view is as wide at every depth, so each cascade is as wide as the view and the first one shades nearly everything. Use one cascade with an orthographic camera.
- Edges in far cascades show steps of one texel when a page is coarse for its distance. Shorten the distance or raise `pageSize`.
- Cost is shown above in passes, not milliseconds. Measure your own scene on your devices.

**Invalid input.** `setShadowPages` throws `std::invalid_argument` and names the setting for zero or more than four cascades, a negative, infinite or NaN distance, a distance at or under the near plane and a split outside 0 to 1. A pool with fewer pages than cascades is an error when the frame is drawn. The last good options stay in use after a rejected call.

**Turn it off.** Call `setShadowPages({})`, or make the pipeline without `shadowPages`. Frames drawn with the default `gpu::Quality{}` and `gpu::Effects{}` are byte for byte what they were before this feature.

## Why this technique

Cascaded shadow maps split the view by depth and give each piece its own map. Zhang, Sun, Xu and Lun's [parallel-split shadow maps](https://doi.org/10.1145/1128923.1128975) (VRCIA 2006) introduced the practical split, a blend of even and ratio spacing. Engel's "Cascaded Shadow Maps" (ShaderX5, 2006) described choosing the cascade per pixel. Valient's "Stable Rendering of Cascaded Shadow Maps" (ShaderX6, 2008) showed that a bounding sphere of the slice and a texel-snapped origin stop edges from crawling.

[three.js CSM](https://github.com/mrdoob/three.js/blob/dev/examples/jsm/csm/CSM.js) is an open implementation that ships. It uses the practical split with a fixed blend of 0.5, a square box from the slice's diagonal, snaps only across the light and pushes the box a fixed 200 m toward the sun to catch casters. RaySynapse snaps in all three axes and sizes the push from the casters actually in the column, so depth precision does not depend on a guess about the scene.

The simplest alternative is one large map around the player, which is what the stock path does. To match the first cascade's detail out to 80 m it would need a map roughly ten times wider. Virtual shadow maps give more detail per texel but need GPU feedback and page allocation every frame. Cascades reuse the page pool, the filter and the bias the renderer already had.
