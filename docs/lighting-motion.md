# Keep small lights steady in motion

The starter leaves `inline constexpr bool switchQuality = false;` in `raster.hpp`. Set it to `true` and press Enter to compare 1× at 512 with 4× at 2048. In a separate loop set `q.alternateRaster = engine::gpu::RasterProfile{4, 2048};` at creation and call `pipeline.selectRaster({4, 2048});`. There is no Effects field. Four samples consume more memory and can flash at a temporal edge. Key 4 separately toggles the older local bloom comparison with `fx.finish.coverageBloom = true; fx.guardHistory = true;`. It does not repair thin-line flashes. For a dedicated four-sample build set `q.sceneSamples = 4;` before creating a photometric Pipeline.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Use temporal sampling for the walking camera and keep the view ID stable. Tiny lights can fade between samples.

## Moving lights: use the bloom pyramid

Use [the bloom pyramid](finish.md#bloom-pyramid) for moving lights. It keeps a stable halo when a light covers a pixel. Smaller lights can still pulse.

## Keep thin detail in motion

Set `view.sampling = engine::render::Sampling::temporal;` on each frame of the same view. A moving sun-map centre keeps history. Thin wires and specular highlights can still flash when their coverage changes. Four scene samples increase storage and can introduce an edge flash with temporal sampling. Keep the starter at one.

## Try it in a game

Create a [starter](../examples/starter/README.md), move past the robot's silhouette and press **4**. A label confirms the filter setting. Use Medium or High to see bloom. The Low preset sets bloom strength to zero. Key 4 switches from the pyramid to the local filter with coverage bloom and guarded history ([raster.hpp](../examples/starter/template/raster.hpp)). Press **4** again to restore the normal image. Each switch resets history. For a controlled test, change one flag at a time in [main.cpp](../examples/starter/template/main.cpp). Set the switches on the existing `engine::gpu::Effects` before the view is drawn. Keep exposure, motion and bloom strength fixed across comparisons.

```cpp
effects.finish.bloom = .14f;
effects.finish.coverageBloom = true;
effects.guardHistory = true;
```

1. Move a small bright source against clear space, then across an opaque wall. Try `coverageBloom` alone. It leaves the scene RGB and bloom radius intact. The difference should be easiest to see on partially covered pixels. Set bloom to zero to disable the whole effect.
2. With bloom, shutter and defocus off, pan a **photometric raster** view using `render::Sampling::temporal` across thin railings. Toggle `guardHistory` and let history warm after each change. Set `effects.finish.debug = 4` to inspect reuse, then return it to zero. A single-sampled history-free view gains no temporal benefit.
3. Set both switches to `false` for the original behaviour. Disable them before switching to tracing. `coverageBloom` belongs to the local filter: combining it with `BloomFilter::pyramid` throws. Non-photometric raster accepts coverage bloom alone. Unsupported active combinations raise `std::invalid_argument`.

## Cost

The starter uses one jittered sample and history per view. Four samples add storage and draw work.

## Limits

Thin detail still flashes. The 46 unmet temporal results include loss of contrast. There is no holdDetail option. A four-sample temporal edge can flash by 78 codes. No supplied game uses that combination.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#lighting-motion-3)

### What information survives the draw?

[Technical notes](engineering/measurements.md#lighting-motion-51)

### Reproduce the filter check

[Technical notes](engineering/measurements.md#lighting-motion-51)

### Design references

[Technical notes](engineering/measurements.md#lighting-motion-51)
