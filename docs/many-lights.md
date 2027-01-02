# Many lights in one frame

Each part of the screen gets a short list of the lamps that could reach it, and the shader evaluates only those. Clustered selection also tests depth, so a lamp far behind a surface drops off the list even when it overlaps the same screen tile.

## Use it

Run `make lights` or use the [CMake commands](../examples/light-selection/README.md). For one pixel, tiled selection keeps lights 7, 23 and 42. The depth test removes 23. When the example forces an overflow, the renderer returns to checking all 64 in their original order. This is a CPU check of the selection lists, not of lighting quality or GPU time.

In your renderer, pass the lamps and a `render::lights::Options` to `Pipeline::setLights`, then check `lightStats()` after drawing.

1. **Build together.** Build the [device](../raysynapse/device/README.md) and its shaders from the same revision. Rebuild consumers that use the light list layout.
2. **Keep a reference.** Start with `lights::Method::exhaustive`. Keep camera, exposure, geometry and light order fixed. Compare `tiled` and `clustered`, then lower `maxPerTile` to exercise the fallback.
3. **Moving spots and layered transparency.** Follow the [four-sample example](../raysynapse/device/README.md#experimental-coverage-and-selection). Try `separateCoverage`, `reconstructSpots`, `spotBounds` and `farBounds` one at a time.

| `lights::Options` | Meaning | Default |
|---|---|---|
| `method` | `exhaustive`, `tiled` or `clustered` | `clustered` |
| `tileSize` | Pixels along a tile side: a power of two from 16 to 256 | 32 |
| `maxPerTile` | Lights a tile may list, 1 to 4096. A tile with more checks every light | 4096 |
| `reconstructSpots` | Rebuild the eye ray for broad spots too. Can change lighting at cone edges | false |
| `spotBounds` | Skip tiles outside a finite spot cone | false |
| `farBounds` | Add a second grid past a shared depth. Needs `spotBounds` | false |

A `lights::Light` takes a position in metres, a `range` in metres (zero means no distance cut), an `intensity` in linear RGB candela and a `radius` that limits light near the source (default 0.01). `outer` of zero makes a point light. Spot half-angles `inner` and `outer` are radians from `direction`. One set holds up to 4096 lights.

### Light only chosen objects

A lamp can light a hero and leave the floor and the crowd alone, for example to give a face an edge in a dark room. Objects and lights are in layers, one bit for each of 16, and a light reaches an object when they share one. Every object starts in the first layer and every light reaches all of them, so nothing changes until you ask.

```cpp
lamp.layers = 2;             // Reaches the second layer alone.
stage.layers(hero, 1 | 2);   // The light of the world, and this lamp.
light.layers = ~2u;          // The sun, for everything but the second layer.
```

Without [Stage](stage.md), set `style.layers` in the `configure` of your draw policy. Zero on a light reaches nothing, and an object with zero takes no lamp and no sun.

`Quality::separateCoverage` keeps four samples and the transparency order, and draws transparent geometry a second time with disjoint sample masks.

## Cost

Budget light selection for every active view. Rebuild the list when the view or the lights change.

- **Clustered.** In a development scene with 512 lights on a fast desktop GPU, it stays under a 60 Hz frame on both backends and costs about a third of exhaustive evaluation.
- **Exhaustive or overflowing.** Evaluating every light, or a tile that overflows into a full scan, misses 60 Hz on both backends with 512 lights. Budget for the fallback in your scene before relying on the list.
- **CPU.** Some list builds take more than 0.5 ms.
- **Memory.** One list is at most 4 MiB. A grid that would not fit checks every light instead.
- **`separateCoverage`.** A second pass over transparent geometry.
- **Layers.** One comparison for each lamp on a pixel, only in frames where a lamp or the sun leaves a layer out. A lamp still takes its place in the list of every tile it touches.

## Limits

- **Experimental.** It matched its exhaustive reference on each backend in a development scene. Some dim contributions still differ by more than 1%, and some come out as zero. It has not yet been checked on a wide range of devices or for worst-case frame pacing.
- **Not on by default.** The model viewer and the three browser flights do not turn on the experimental options.
- **Candidates only.** A light on the list can still contribute nothing. The shader evaluates every candidate.
- **Use finite ranges.** A zero range has no distance cut.
- **Layers choose what a lamp lights, not what it shadows.** Every object casts a shadow for every lamp. Sky light, probes, baked light and [bounced light](indirect-light.md) reach every object. [Fog](fog.md), [live smoke](volumes.md) and supplied light panels are in the first layer.
- **The far grid** needs `spotBounds`. When it would not fit in the list budget, the first grid still works.

## When it fails

- **Many tiles overflow.** `lightStats().overflow` counts them, and those tiles check every light in source order. Remove distant lamps or reduce overlap before raising `maxPerTile`.
- **No photometric pipeline.** `setLights` throws `std::logic_error`: `Local light lists require the photometric pipeline`. Create the pipeline with `Quality::photometric`.
- **Options are rejected.** `setLights` throws `std::invalid_argument`. The message names the option and its range, such as `lights::Options::tileSize must be a power of two from 16 to 256, not 45`, or the number of lights: `The light set has 5000 lights. The limit is 4096`. The lights and options you set before stay in use.
- **A light is rejected.** `Invalid light, radius, range or intensity` names a non-finite position, a negative intensity or a range or radius out of bounds. `Invalid spotlight axis or unresolved cone angle` means `inner` is not below `outer`, `outer` is over 90° or the direction is zero.
- **A layer is refused.** `Light layers are the lowest 16 bits` names a light, and `DrawStyle::layers` or `Stage::layers` an object. Use `~2u` for every layer but the second.
- **Lighting changes at spot edges.** `reconstructSpots` changes cone boundaries. Use the same setting on the exhaustive reference.
- **Turn it off.** Rebuild the pipeline with its original quality settings and call `setLights` again with default options.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#many-lights)
