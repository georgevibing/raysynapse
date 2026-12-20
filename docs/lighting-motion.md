# Keep small lights steady in motion

**19 December 2026 · P1.1–P1.4 · Experimental.** A moving emitter can pulse when its light spreads across two pixels. A wire can flicker when history reuse changes abruptly at a depth edge. Try these controls independently on D3D12 raster and WebGPU.

## Moving lights: use the bloom pyramid

For bloom on moving lights, use [`BloomFilter::pyramid`](finish.md#bloom-pyramid). It conserves light, so a moving source keeps its halo. In `kit-check --bloom`, a one-pixel emitter panned in 1/8 pixel steps kept its halo energy within 0.06% (1×) and 0.65% (4×) of the mean, where the local filter varied by 29% at 4×. In a 120-frame scripted run of District at `bloom = 0.15`, the largest frame-to-frame change in total halo was 4.5% with the pyramid and 226% with the local filter, and round the crowd's small cyan emitters 26% and 173% (peak to peak 78% and 229%), matched on D3D12 and WebGPU. In the starter's first 60 frames at `bloom = 0.15` the total halo's largest step fell from 13.8% to 3.2% and the emitters' from 14.7% to 9.5%, but the emitters' peak to peak did not fall (52.5% against 48.3%): it follows the robot turning. At the shipped `bloom = 0.06` the halo is smaller and 8-bit rounding a larger share of it: District's largest step was 8.8% over the frame and 22.2% round the emitters, the starter's 7.8% and 15.2%, with a peak to peak round the starter's emitters of 78.9%. See the [test log](progress.md#bloom-that-holds-still-on-moving-lights). Sources smaller than a pixel still pulse because the raster misses them: draw them with the [filtered emitter](../engine/render/emitter.hpp). The starter uses the pyramid on Medium and High. The controls below compare the older approach.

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

## What information survives the draw?

The [resolve](../engine/device/shaders/resolve.slang) normally averages samples before the nonlinear highlight threshold. A radiance of 8 covering half a pixel looks just like an opaque 4 after that average. The correct halo differs. At 4× MSAA the option applies the knee to each lane before averaging. At either sample count, a zero opaque depth and fractional alpha indicate a blend over the transparent black attachment clear.

For one source with coverage `a`, the stored exposed colour is `C = a L`. Extract `C × gain(max(C) / a)` and add the uncovered fraction of the separately extracted clear colour. Zero area gives no source contribution. The existing atmospheric sky stays outside bloom. The [filtered emitter](../engine/device/shaders/transport.slang) supplies weighted alpha through straight-alpha blending. The estimate treats opacity as effective coverage.

An opaque or surviving cutout sample counts fully even with fractional material alpha. Geometry for the sky, scenery behind a blend, multiple transparent layers and texture detail within a sample can hide the original source radiance. Only the combined lane is available there. A triangle missing every sample stays absent. Try the geometry control below before attributing a flash to the filter.

The temporal guard uses the existing velocity and depth samples. It preserves full weight through half the allowed mismatch, then fades with a smooth cubic. At 4× MSAA the limits remain 1/128 pixel and 1/1024 relative depth. Previous depth tap confidence is weighted by its bilinear contribution. Cuts and failed footprints still reject history. Watch for extra shimmer from insufficient reuse.

Neither path adds a target or pass. The mirrored 5×5 filter can evaluate up to 100 source gains at 4× instead of 25, with depth checks for fractional alpha. Measure the GPU cost before enabling it.

## Reproduce the filter check

From a clean revision, follow the [native](../examples/model-viewer/finish-probe/native.md) and [browser](../examples/model-viewer/finish-probe/README.md) prerequisites. Use fresh output filenames.

```sh
node --test examples/model-viewer/finish-probe/probe.test.mjs examples/model-viewer/finish-oracle.test.mjs
node examples/model-viewer/finish-probe/native.mjs --coverage-bloom --out out/covered-win.json --eval
node examples/model-viewer/finish-probe/capture.mjs --coverage-bloom --out out/covered-web.json --eval
```

Compare these runs with the same RGB and the unchanged [independent oracle](finish-oracle.md).

| Option | Input and expected result |
|---|---|
| None | Opaque input and stock extraction. Baseline failed 28 of 32 moving positions on energy. |
| `--coverage-input` | Supply the unit square's analytic area in alpha with stock extraction. Expect the same failure. |
| `--coverage-bloom` | Same area and RGB, candidate extraction. Require every phase within 3% energy and 0.5 pixel centroid error. |
| `--geometry nominal` | Real rasterized squares, both extraction paths. Expect unresolved misses. Repeat with `--geometry dense` to isolate sampling loss. |

The area comes from the source footprint before shading. The fixture emulates the resulting attachment contents. It does not exercise blending, application motion or history. Keep failing files. An exit code of 2 means the measurement failed.

Based on `64e6172`, CPU checks cover eight fractional steps, empty and opaque cases, history confidence, reset behaviour and packed controls. The device test and offline DXIL/WGSL compilation passed. On the [RTX 4090](progress.md#play-through-a-changing-district), the known-area case passed both backends. Rasterized small geometry still failed 128 of 256 cases with per-sample extraction. This rules out a general fix from changing the bloom threshold alone. [Qualification](qualification.md) still requires full motion and cost checks on both hardware paths with independent review and two workloads. Reject new trails, missing lines, less than 30% temporal error reduction, less than 90% reference contrast or added grading and bloom GPU p95 above 0.6 ms. Keep both switches opt-in until the complete matrix passes. Stop after two failed variations per defect. Resume on missing coverage only with new source information.

## Design references

Reviewed 19 December 2026. These are engineering references. No implementation or assets were imported.

- [Image reconstruction](https://pbr-book.org/4ed/Sampling_and_Reconstruction/Image_Reconstruction) explains sample loss. [Spencer et al.](https://www.froyok.fr/blog/2021-12-ue4-custom-bloom/resources/papers/physically-based_glare_effects_for_digital_images.pdf) model spatial glare. The existing local kernel is an artistic approximation. [Unity URP](https://github.com/Unity-Technologies/Graphics/blob/master/Packages/com.unity.render-pipelines.universal/Shaders/PostProcessing/Bloom.shader) uses a soft knee and blur. [Filament](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomDownsample.mat) combines five weighted boxes during downsampling. A pyramid can widen the halo but cannot recover lost area.
- [Yang, Liu and Salvi](https://www.leiy.cc/publications/TAA/TemporalAA.pdf) distinguish history validation and accumulation. [Playdead](https://github.com/playdeadgames/temporal/blob/master/Assets/Shaders/TemporalReprojection.shader) varies feedback with luminance after neighbourhood clipping. [FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/master/src/ffx-fsr2-api/shaders/ffx_fsr2_accumulate.h) also tracks reactivity. The smaller guard here uses the existing geometric evidence and retains the original clipping policy.
