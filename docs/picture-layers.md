# See the layers of a picture

Look at one part of the picture alone when something looks wrong: colour without light, roughness, light without colour, shadow maps, texture levels or pixels with broken numbers. One setting picks the layer. The game keeps running, and everything moves as before.

## Turn it on

**The finished picture is the default** because players see nothing else. Nothing changes in `raster.hpp`. In `main.cpp`, add the member `raysynapse::gpu::PictureLayer layer{};` to the game. In `update` add `if (input.pressed(host::Key::c)) layer = pipeline->layerAfter(layer);`. In `draw`, after the line that starts with `auto effects =`, add `effects.finish.layer = layer;`. Each press shows the next layer, and the finished picture comes after the last.

[Physics Yard](../examples/physics-yard/README.md) does this on key **6**.

### Find the layer you need

| Something looks | Layer | What you see |
|---|---|---|
| Flat, dirty or too dark | `baseColor` | Colour without light |
| | `light` | The light alone, on matte grey |
| | `occlusion` | Occlusion from the material's map |
| Too shiny or too dull | `roughness` | Black is smooth, white is rough |
| | `metalness` | White is metal. Grey is rarely right |
| Lit from the wrong side | `normals` | The way a surface faces, with its normal map. Up is green |
| | `triangles` | The same for each triangle, without normal map and smoothing |
| | `facing` | Front sides are blue, back sides red |
| Blurry or stretched | `textureDetail` | Texture levels. Cyan is the sharpest, red and magenta are coarse |
| | `textureSpace` | A checkerboard, eight fields for one repeat. Fields should be square and even in size |
| Wrong in its shadow | `sunMaps` | A colour for each shadow map of the sun. Grey reads none |
| Too bright or washed out | `brightness` | Blue is dark, green is middle, red is bright |
| | `headroom` | Yellow, orange and magenta are above the screen's white |
| | `emission` | Light that surfaces send out |
| Smeared behind movement | `motion` | How far each pixel moved. Something that moves must stand out |
| | `history` | Green reuses earlier frames, red has none |
| Black, flashing or full of sparks | `faults` | Magenta where the light is no number, endless or below zero |
| Slow | `objects` | A colour for each part that is drawn |
| | `clusters` | A colour for each cluster of [virtual geometry](virtual-geometry.md). Triangles and detail levels are grey |
| | `overdraw` | Surfaces behind each other. Orange and red are many |
| | `depth` | Near is white, far is black |

### Choose a layer by its name

A console, a command line or a tool can use text. The names are the ones in the table and stay the same:

```cpp
if (const auto layer = raysynapse::gpu::pictureLayerNamed("roughness"))
    effects.finish.layer = *layer;
for (const auto& entry : raysynapse::gpu::pictureLayers())
    menu.add(entry.name, entry.shows); // "roughness", "Roughness. Black is smooth"
```

`pipeline->layerShown()` says which layer is on the screen. In a browser the finished picture stays for a moment when a layer is shown for the first time, because the browser first compiles it.

In [TypeScript](typescript.md) write `renderer.effects.finish.layer = 'roughness'`.

### Count overdraw

`overdraw` needs programs of its own. Set `q.layerInspection = true;` in `raster.hpp` while you look for it. `layerAfter` leaves it out without the setting.

## Cost

Nothing while the finished picture shows. The programs of a layer are made when you first look at it. Layers of the surfaces are faster than the finished picture, because they work out no light. So do not measure speed while one shows.

## Limits

- **Layers of the surfaces have no sky, fog or smoke.** Behind the surfaces the picture is black. The HUD and [debug shapes](debug-draw.md) are drawn on top.
- **One frame at a time.** Edges shimmer in these layers, because averages over several frames would mix values.
- **Your own shaders count.** The layers show what a [surface shader](shaders.md) returns. What its `color` part adds afterwards shows in `faults` only.
- **Effects on top of the picture are left out**: bloom, sharpening, focus and motion blur.
- **`sunMaps` is grey** where a level of quality has one shadow map, or none.
- **With ray tracing only the layers of the light work.** `shows(layer)` tells which ones a pipeline has, and `layerAfter` skips the others.

## When it fails

| Message | What to do |
|---|---|
| `Enable Quality::layerInspection when creating the raster pipeline` | Set it in `raster.hpp`, or go through the layers with `layerAfter` |
| `A layer of the surfaces requires raster without Effects::measurement` | Turn off the measurement or ray tracing first |
| `Use a perspective camera without surface inspection for custom shading` | Turn off your own resolve or field while you look at a layer |
| `Finish::debug is ..., and no PictureLayer has this number` | Set `layer` instead of `debug` |
