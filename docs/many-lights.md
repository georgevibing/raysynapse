# Many lights in one frame

**L03 · Experimental in 0.1.0-alpha.2.** A lamp behind a wall or far beyond a surface can still overlap the same screen tile. Clustered selection also tests depth to reduce the number of lights the shader evaluates. A light on the list is a candidate. The shader still evaluates its contribution.

## Try it in a minute

Run `make lights` or use the [CMake commands](../examples/light-selection/README.md). For one pixel, tiled selection keeps lights 7, 23 and 42. The depth test removes 23. When the example forces an overflow, the renderer returns to checking all 64 in their original order.

This is a CPU check of the selection masks. It doesn't measure lighting quality or GPU time.

## Use it in your renderer

1. Build the [device](../engine/device/README.md) and its shaders from the same revision. Rebuild consumers that use the light list layout.
2. Start with `lights::Method::exhaustive` as a reference. Keep camera, exposure, geometry and light order fixed. Compare `tiled` and `clustered`, then lower the tile capacity to exercise fallback. Check `lightStats()` after drawing.
3. For moving spotlights and layered transparency, follow the [four-sample example](../engine/device/README.md#experimental-coverage-and-selection). Try `separateCoverage`, `reconstructSpots`, `spotBounds` and `farBounds` individually. The additional far grid requires spot bounds.
4. To return to defaults, rebuild the pipeline with its original quality settings and call `setLights` again with default options. The model viewer and the three browser flights don't activate the new experimental options.

## What passed and what failed

In a development scene with opaque and transparent surfaces, the tested selection paths matched their exhaustive reference on each backend. A separate analytical check still found errors above 1% for some dim contributions, including values rounding to zero.

With 512 lights, the typical clustered path stayed under the 16.67 ms GPU target in this test. Exhaustive evaluation and forced overflow exceeded the target on both backends. Some CPU list builds also exceeded 0.5 ms.

| GPU time, p95 | D3D12 raster | Chromium WebGPU |
| --- | ---: | ---: |
| Clustered | 11.58 ms | 15.89 ms |
| Exhaustive | 29.95 ms | 45.41 ms |
| Clustered with forced overflow | 29.42 ms | 41.96 ms |

Measured on an RTX 4090 at 1672 × 941 with four samples. Each number is the median of three trial p95s, with 60 warmup frames and 360 measured frames per trial. Browser GPU times exclude queue writes. These results describe one development workload outside the release. They aren't measurements of the viewer, the CPU example or the browser flights.

Independent inspection of a new camera route, broader device testing and worst-case frame pacing remain open. Budget for the fallback in your scene before relying on this path.

## Cost

Budget light selection for every active view.

## Limits

Use finite ranges. Remove distant lamps before increasing the list capacity.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md)
